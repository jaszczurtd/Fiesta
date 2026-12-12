
#include "sensors.h"
#include "../common/fiesta_sensor_helpers.h"
#include "../common/fiesta_unit_testing.h"
#include "can.h"
#include "engineFuel.h"
#include "rpm.h"

#include <utils/tools_common_defs.h>

#include <hal/analog/hal_adc_scan.h>
#include <math.h>

// Timing derived from the ADC scan; defined with the multiplexer helpers below.
TESTABLE_STATIC uint32_t sensors_muxSettleUs(void);
TESTABLE_STATIC uint16_t sensors_adcSampleDelayUs(void);

typedef struct {
  volatile float valueFields[F_LAST];
} sensors_persistent_state_t;

typedef struct {
  size_t collantTableIdx;
  size_t collantValuesSet;
  float collantTable[HAL_MATH_ROLLING_AVERAGE_DEFAULT_SIZE];
  size_t oilTableIdx;
  size_t oilValuesSet;
  float oilTable[HAL_MATH_ROLLING_AVERAGE_DEFAULT_SIZE];
  unsigned char pcf8574State; /* commanded outputs; only writes change it */
  bool pcf8574Unconfirmed;    /* the expander did not take the last push */
  hal_pwm_freq_channel_t pwmVp37;
  hal_pwm_freq_channel_t pwmTurbo;
  hal_pwm_freq_channel_t pwmAngle;
  unsigned char lowCurrentValue;
  float lastVoltage;
  int32_t lastEGTTemp;
  int32_t lastCoolantTemp;
  int32_t lastOilTemp;
  bool lastIsEngineRunning;
  float driverDemandPercent;
  float driverFilteredPercent;
  uint32_t driverDemandUpdatedMs;
  bool driverDemandReady;
  float supplyVolts;        /* filtered GP28 reading behind F_VOLTS */
  uint32_t supplyUpdatedMs; /* hal_millis() of that reading */
  bool supplyReady;         /* supplyVolts holds a reading */
} sensors_runtime_state_t;

NOINIT static sensors_persistent_state_t s_sensorsPersistent;
static sensors_runtime_state_t s_sensorsState = {.collantTableIdx = 0,
                                                 .collantValuesSet = 0,
                                                 .collantTable = {0.0f},
                                                 .oilTableIdx = 0,
                                                 .oilValuesSet = 0,
                                                 .oilTable = {0.0f},
                                                 .pcf8574State = 0,
                                                 .pcf8574Unconfirmed = false,
                                                 .pwmVp37 = NULL,
                                                 .pwmTurbo = NULL,
                                                 .pwmAngle = NULL,
                                                 .lowCurrentValue = 0,
                                                 .lastVoltage = 0.0f,
                                                 .lastEGTTemp = 0,
                                                 .lastCoolantTemp = 0,
                                                 .lastOilTemp = 0,
                                                 .lastIsEngineRunning = false};

m_mutex_def(analog4051Mutex);
m_mutex_def(valueFieldsMutex);
// Orders the read-modify-write of pcf8574State with its transfer. The
// Adjustometer bus never takes it, so a slow expander cannot delay feedback.
TESTABLE_STATIC hal_mutex_t sensors_expanderMutex = NULL;

/**
 * @brief Validate a global value index before accessing the value table.
 * @param idx Global value index to validate.
 * @param caller Name of the caller used in diagnostics.
 * @return True when the index is valid, otherwise false.
 */
static bool sensors_isGlobalValueIndexValid(int idx, const char *caller) {
  if ((idx < 0) || (idx >= F_LAST)) {
    derr_limited("sensors", "%s invalid value index: %d (valid: 0..%d)", caller,
                 idx, (F_LAST - 1));
    return false;
  }
  return true;
}

/**
 * @brief Read one analog sensor routed through the HC4051 mux with averaging.
 * @param muxChannel HC4051 channel to select.
 * @param tableIdx Pointer to the averaging ring-buffer write index.
 * @param tableValuesSet Pointer to the averaging "samples seen" counter.
 * @param table Averaging ring buffer storage.
 * @return Latest averaged NTC temperature in degrees Celsius.
 */
static float sensors_readNtcViaMux(uint8_t muxChannel, size_t *tableIdx,
                                   size_t *tableValuesSet, float *table) {
  float temperature = 0.0f;
  float average = 0.0f;
  m_mutex_enter_blocking(analog4051Mutex);
  set4051ActivePin(muxChannel);
  const hal_status_t temperature_status = fiesta_ntc_read_temperature_spaced_ex(
      JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, sensors_adcSampleDelayUs(), R_TEMP_A,
      R_TEMP_B, &temperature);
  const hal_status_t average_status =
      temperature_status == HAL_OK
          ? hal_math_rolling_average_f32_ex(
                tableIdx, tableValuesSet, temperature, table,
                HAL_MATH_ROLLING_AVERAGE_DEFAULT_SIZE, &average)
          : temperature_status;
  m_mutex_exit(analog4051Mutex);
  return average_status == HAL_OK ? average : 0.0f;
}

/**
 * @brief Release one I2C bus and start its controller.
 * @param bus I2C controller index.
 * @param sda SDA pin.
 * @param scl SCL pin.
 * @param clockHz Bus clock in Hz.
 */
static void sensors_startI2cBus(uint8_t bus, uint8_t sda, uint8_t scl,
                                uint32_t clockHz) {
  // A transfer cut by a reset can leave a target in the middle of a byte; up
  // to nine SCL pulses, a START and a STOP release it before the controller
  // starts.
  hal_status_t status = hal_i2c_bus_clear_bus(bus, sda, scl);
  if (!hal_status_is_error(status)) {
    status = hal_i2c_init_bus(bus, sda, scl, clockHz);
  }
  if (hal_status_is_error(status)) {
    derr("I2C%u start failed: %s", (unsigned)bus, hal_status_to_string(status));
  }
}

/**
 * @brief Start the Adjustometer and expander buses and the expander mutex.
 */
void initI2C(void) {
  static bool i2cMutexInited = false;
  if (!i2cMutexInited) {
    m_mutex_init(sensors_expanderMutex);
    i2cMutexInited = true;
  }
  sensors_startI2cBus(JH_HW_BUS_I2C_INDEX, JH_HW_BUS_I2C_PIN_SDA,
                      JH_HW_BUS_I2C_PIN_SCL, JH_HW_BUS_I2C_FREQUENCY_HZ);
  sensors_startI2cBus(
      JH_HW_BUS_I2C_EXPANDER_INDEX, JH_HW_BUS_I2C_EXPANDER_PIN_SDA,
      JH_HW_BUS_I2C_EXPANDER_PIN_SCL, JH_HW_BUS_I2C_EXPANDER_FREQUENCY_HZ);
}

void initSPI(void) {
  hal_spi_init(JH_HW_BUS_SPI_INDEX, JH_HW_BUS_SPI_PIN_MISO,
               JH_HW_BUS_SPI_PIN_MOSI, JH_HW_BUS_SPI_PIN_SCK);

  // Deassert all SPI chip-selects immediately so that no MCP2515
  // floats its /CS low during another chip's SPI transactions.
  const uint8_t spiCsPins[] = {JH_HW_NODE_CAN_MAIN_PIN_CS,
                               JH_HW_NODE_CAN_OBD_PIN_CS};
  for (uint32_t i = 0; i < COUNTOF(spiCsPins); i++) {
    hal_gpio_set_mode(spiCsPins[i], HAL_GPIO_OUTPUT);
    hal_gpio_write(spiCsPins[i], true);
  }
}

void setGlobalValue(int idx, float val) {
  if (!sensors_isGlobalValueIndexValid(idx, "setGlobalValue")) {
    return;
  }
  m_mutex_enter_blocking(valueFieldsMutex);
  s_sensorsPersistent.valueFields[idx] = val;
  m_mutex_exit(valueFieldsMutex);
}

float getGlobalValue(int idx) {
  if (!sensors_isGlobalValueIndexValid(idx, "getGlobalValue")) {
    return 0.0f;
  }
  m_mutex_enter_blocking(valueFieldsMutex);
  float v = s_sensorsPersistent.valueFields[idx];
  m_mutex_exit(valueFieldsMutex);
  return v;
}

void initSensors(void) {
  // Firmware lifetime is process-long; in host tests setUp() may call this
  // repeatedly, so keep mutex init idempotent to avoid re-allocation churn.
  if (valueFieldsMutex == NULL) {
    m_mutex_init(valueFieldsMutex);
  }
  hal_adc_set_resolution(HAL_ADC_UTIL_DEFAULT_BITS);
  pwm_init();

  init4051();

  m_mutex_enter_blocking(valueFieldsMutex);
  for (size_t a = 0; a < F_LAST; a++) {
    s_sensorsPersistent.valueFields[a] = 0.0;
  }
  s_sensorsState.driverDemandPercent = 0.0f;
  s_sensorsState.driverFilteredPercent = 0.0f;
  s_sensorsState.driverDemandUpdatedMs = 0U;
  s_sensorsState.driverDemandReady = false;
  m_mutex_exit(valueFieldsMutex);
  s_sensorsState.supplyVolts = 0.0f;
  s_sensorsState.supplyUpdatedMs = 0U;
  s_sensorsState.supplyReady = false;

  s_sensorsState.collantTableIdx = s_sensorsState.collantValuesSet = 0;
  s_sensorsState.oilTableIdx = s_sensorsState.oilValuesSet = 0;
  s_sensorsState.lowCurrentValue = 0;
  s_sensorsState.lastVoltage = 0.0f;
  s_sensorsState.lastEGTTemp = 0;
  s_sensorsState.lastCoolantTemp = 0;
  s_sensorsState.lastOilTemp = 0;
  s_sensorsState.lastIsEngineRunning = false;
}

void initBasicPIO(void) {
  hal_gpio_set_mode(JH_HW_NODE_BOARD_STATUS_LED_PIN_OUT, HAL_GPIO_OUTPUT);
  hal_gpio_set_mode(JH_HW_NODE_DPF_LAMP_PIN_OUT, HAL_GPIO_OUTPUT);
}

//-------------------------------------------------------------------------------------------------
// Read coolant temperature
//-------------------------------------------------------------------------------------------------
float readCoolantTemp(void) {
  return sensors_readNtcViaMux(
      HC4051_I_COOLANT_TEMP, &s_sensorsState.collantTableIdx,
      &s_sensorsState.collantValuesSet, s_sensorsState.collantTable);
}

//-------------------------------------------------------------------------------------------------
// Read oil temperature
//-------------------------------------------------------------------------------------------------

float readOilTemp(void) {
  return sensors_readNtcViaMux(HC4051_I_OIL_TEMP, &s_sensorsState.oilTableIdx,
                               &s_sensorsState.oilValuesSet,
                               s_sensorsState.oilTable);
}

//-------------------------------------------------------------------------------------------------
// Read throttle
//-------------------------------------------------------------------------------------------------

/**
 * @brief Map a raw legacy throttle ADC reading into the internal driver-demand
 * scale.
 * @param rawVal Raw ADC value measured on the throttle input.
 * @return Driver-demand signal in the internal PWM-scale range.
 * @note The input is currently named "throttle" in code, but architecturally it
 * is the G79/G185-like driver-demand path.
 */
TESTABLE_STATIC int32_t sensors_computeThrottlePositionFromRaw(int32_t rawVal) {
  if (rawVal <= THROTTLE_MIN) {
    return PWM_RESOLUTION;
  }
  if (rawVal >= THROTTLE_MAX) {
    return 0;
  }

  int32_t range = (THROTTLE_MAX - THROTTLE_MIN);
  int32_t shifted = rawVal - THROTTLE_MIN;

  // Round to the nearest step in PWM domain, then invert the axis
  // so the historical "higher ADC -> lower demand" behavior is preserved.
  int32_t scaled = (shifted * PWM_RESOLUTION + (range / 2)) / range;
  int32_t inverted = PWM_RESOLUTION - scaled;

  if (inverted < 0) {
    return 0;
  }
  if (inverted > PWM_RESOLUTION) {
    return PWM_RESOLUTION;
  }
  return inverted;
}

#if SENSORS_THROTTLE_DIAG
/** @brief One second of demand reads: where the zero end sits and how much it
 * wanders. */
static struct {
  uint32_t windowStartMs;
  uint32_t count;
  int32_t minRaw;
  int32_t maxRaw;
  int32_t sumRaw;
  uint32_t eventsThisSecond;
} s_throttleDiag = {0U, 0U, INT32_MAX, INT32_MIN, 0, 0U};

static struct {
  uint32_t reads;
  uint32_t hits;
  uint32_t lastSurveyMs;
} s_throttleStress = {0U, 0U, 0U};

/** @brief Survey every mux input once, so a stray value can be named. */
static void sensors_throttleDiagSurvey(void) {
  int values[8];
  m_mutex_enter_blocking(analog4051Mutex);
  for (unsigned char channel = 0U; channel < 8U; channel++) {
    set4051ActivePin(channel);
    (void)hal_adc_read(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN);
    hal_delay_us(10U);
    values[channel] = hal_adc_read(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN);
  }
  set4051ActivePin(HC4051_I_THROTTLE_POS);
  m_mutex_exit(analog4051Mutex);
  deb("THRMUX ch0:%d ch1:%d ch2:%d ch3:%d ch4:%d ch5:%d ch6:%d ch7:%d",
      values[0], values[1], values[2], values[3], values[4], values[5],
      values[6], values[7]);
}

/**
 * @brief Demand read with every sample and its frame-mates recorded.
 * @return Driver demand in the PWM domain, as the production read gives it.
 * @note Mirrors sensors_readMuxAverage() step for step: one discarded read,
 * four kept one sample spacing apart, fiesta_adc_compensate() on each,
 * so the demand is the one the production path would have produced. The
 * shunt and supply samples come from the same scan frame right after each
 * sensors sample, so a rotated frame shows as the neighbours carrying each
 * other's values, while a stale frame shows all four samples agreeing on a
 * value that belongs to another channel.
 */
static int32_t sensors_readThrottleDiag(void) {
  int sample[5];
  uint16_t shunt[5];
  uint16_t supply[5];
  m_mutex_enter_blocking(analog4051Mutex);
  const uint32_t switchedUs = hal_micros();
  set4051ActivePin(HC4051_I_THROTTLE_POS);
  const uint32_t settledUs = hal_micros();
  for (size_t i = 0U; i < 5U; i++) {
    sample[i] = hal_adc_read(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN);
    shunt[i] = 0U;
    supply[i] = 0U;
    (void)hal_adc_scan_latest(JH_HW_NODE_VP37_PIN_SHUNT_ADC, &shunt[i]);
    (void)hal_adc_scan_latest(JH_HW_NODE_VP37_PIN_SUPPLY_ADC, &supply[i]);
    if (i > 0U) {
      hal_delay_us(sensors_adcSampleDelayUs());
    }
  }
  // Stress the newest-sample path while the mux is fresh on this channel.
  const int reference = sample[4];
  uint32_t hits = 0U;
  uint32_t firstHit = 0U;
  int firstValue = 0;
  for (uint32_t i = 0U; i < SENSORS_THROTTLE_DIAG_STRESS_READS; i++) {
    const int value = hal_adc_read(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN);
    const int delta = value - reference;
    if ((delta > SENSORS_THROTTLE_DIAG_STRESS_BAND) ||
        (delta < -SENSORS_THROTTLE_DIAG_STRESS_BAND)) {
      if (hits == 0U) {
        firstHit = i;
        firstValue = value;
      }
      hits++;
    }
  }
  const uint32_t stressEndUs = hal_micros();
  const bool muxA = hal_gpio_read(JH_HW_NODE_MUX_A_PIN_OUT);
  const bool muxB = hal_gpio_read(JH_HW_NODE_MUX_B_PIN_OUT);
  const bool muxC = hal_gpio_read(JH_HW_NODE_MUX_C_PIN_OUT);
  m_mutex_exit(analog4051Mutex);
  s_throttleStress.reads += SENSORS_THROTTLE_DIAG_STRESS_READS;
  s_throttleStress.hits += hits;
  if ((hits > 0U) &&
      (s_throttleDiag.eventsThisSecond < SENSORS_THROTTLE_DIAG_EVENTS_PER_S)) {
    s_throttleDiag.eventsThisSecond++;
    deb("THRSTRESS us:%lu hits:%lu first:%lu value:%d ref:%d span:%luus "
        "mux:%u%u%u",
        (unsigned long)stressEndUs, (unsigned long)hits,
        (unsigned long)firstHit, firstValue, reference,
        (unsigned long)(stressEndUs - settledUs), muxC ? 1U : 0U,
        muxB ? 1U : 0U, muxA ? 1U : 0U);
  }

  float sum = 0.0f;
  for (size_t i = 1U; i < 5U; i++) {
    sum += (float)fiesta_adc_compensate(sample[i]);
  }
  const int32_t rawVal = (int32_t)(sum / 4.0f);
  const int32_t demand = sensors_computeThrottlePositionFromRaw(rawVal);

  const uint32_t nowMs = hal_millis();
  if (s_throttleDiag.count == 0U) {
    s_throttleDiag.windowStartMs = nowMs;
  }
  s_throttleDiag.count++;
  s_throttleDiag.sumRaw += rawVal;
  if (rawVal < s_throttleDiag.minRaw) {
    s_throttleDiag.minRaw = rawVal;
  }
  if (rawVal > s_throttleDiag.maxRaw) {
    s_throttleDiag.maxRaw = rawVal;
  }

  if (((demand > 0) ||
       (rawVal < (THROTTLE_MAX + SENSORS_THROTTLE_DIAG_EDGE))) &&
      (s_throttleDiag.eventsThisSecond < SENSORS_THROTTLE_DIAG_EVENTS_PER_S)) {
    s_throttleDiag.eventsThisSecond++;
    deb("THRDIAG us:%lu raw:%ld dem:%ld s:%d/%d/%d/%d/%d sh:%u/%u/%u/%u/%u "
        "vs:%u/%u/%u/%u/%u settle:%lu",
        (unsigned long)settledUs, (long)rawVal, (long)demand, sample[0],
        sample[1], sample[2], sample[3], sample[4], (unsigned)shunt[0],
        (unsigned)shunt[1], (unsigned)shunt[2], (unsigned)shunt[3],
        (unsigned)shunt[4], (unsigned)supply[0], (unsigned)supply[1],
        (unsigned)supply[2], (unsigned)supply[3], (unsigned)supply[4],
        (unsigned long)(settledUs - switchedUs));
  }
  if (hal_millis_deadline_expired(s_throttleDiag.windowStartMs, 1000U)) {
    deb("THRSTAT n:%lu min:%ld max:%ld mean:%ld edge:%d fr:%lu stress:%lu "
        "hits:%lu",
        (unsigned long)s_throttleDiag.count, (long)s_throttleDiag.minRaw,
        (long)s_throttleDiag.maxRaw,
        (long)(s_throttleDiag.sumRaw / (int32_t)s_throttleDiag.count),
        THROTTLE_MAX, (unsigned long)hal_adc_scan_frame_period_ns(),
        (unsigned long)s_throttleStress.reads,
        (unsigned long)s_throttleStress.hits);
    if (hal_millis_deadline_expired(s_throttleStress.lastSurveyMs,
                                    SENSORS_THROTTLE_DIAG_SURVEY_MS)) {
      s_throttleStress.lastSurveyMs = nowMs;
      sensors_throttleDiagSurvey();
    }
    s_throttleDiag.count = 0U;
    s_throttleDiag.sumRaw = 0;
    s_throttleDiag.minRaw = INT32_MAX;
    s_throttleDiag.maxRaw = INT32_MIN;
    s_throttleDiag.eventsThisSecond = 0U;
  }
  return demand;
}
#endif /* SENSORS_THROTTLE_DIAG */

/** Settling wait after a multiplexer channel change, in microseconds:
 * SENSORS_MUX_ANALOG_SETTLE_US plus two scan frames while the scan runs, the
 * analog part alone when reads convert live. */
TESTABLE_STATIC uint32_t sensors_muxSettleUs(void) {
  uint32_t settle = SENSORS_MUX_ANALOG_SETTLE_US;
  if (hal_adc_scan_is_running()) {
    const uint32_t frameUs = (hal_adc_scan_frame_period_ns() + 999U) / 1000U;
    settle += 2U * frameUs;
  }
  return settle;
}

bool sensors_scanCoversInputs(void) {
  static const uint8_t scannedInputs[] = {JH_HW_NODE_VP37_SCAN_AUX_PIN_IN,
                                          JH_HW_NODE_VP37_PIN_SUPPLY_ADC};
  bool covered = true;
  if (hal_adc_scan_is_running()) {
    for (size_t i = 0U; i < (sizeof(scannedInputs) / sizeof(scannedInputs[0]));
         i++) {
      if (hal_adc_scan_pin_position(scannedInputs[i]) == UINT8_MAX) {
        covered = false;
      }
    }
  }
  return covered;
}

/** Spacing between averaged ADC samples, in microseconds: one scan frame
 * while the scan runs, so four samples come from four frames; ten
 * microseconds for a polled converter. */
TESTABLE_STATIC uint16_t sensors_adcSampleDelayUs(void) {
  return fiesta_adc_sample_spacing_us();
}

hal_status_t sensors_readMuxAverage(unsigned char channel, float *outAverage) {
  hal_status_t status = HAL_EINVAL;
  if (outAverage != NULL) {
    m_mutex_enter_blocking(analog4051Mutex);
    set4051ActivePin(channel);
    status = fiesta_adc_read_average_spaced_ex(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN,
                                               sensors_adcSampleDelayUs(),
                                               outAverage);
    m_mutex_exit(analog4051Mutex);
    if (status != HAL_OK) {
      derr_limited("mux read", "Analog input %u unreadable: %s",
                   (unsigned)channel, hal_status_to_string(status));
    }
  }
  return status;
}

int32_t readThrottle(void) {
#if SENSORS_THROTTLE_DIAG
  return sensors_readThrottleDiag();
#else
  // A demand that cannot be read is no demand: the inverted mapping would
  // otherwise turn a missing reading into full throttle.
  float average = 0.0f;
  int32_t demand = 0;
  if (sensors_readMuxAverage(HC4051_I_THROTTLE_POS, &average) == HAL_OK) {
    demand = sensors_computeThrottlePositionFromRaw((int32_t)average);
  }
  return demand;
#endif
}

/**
 * @brief Convert the stored legacy throttle value into a 0..100 driver-demand
 * percentage.
 * @return Driver-demand percentage derived from the G79/G185-like input path.
 */
int32_t getThrottlePercentage(void) {
  int32_t currentVal = (int32_t)(getGlobalValue(F_THROTTLE_POS));
  float percent = (float)((currentVal * 100) / PWM_RESOLUTION);
  return hal_math_percent_to_value(percent, 100);
}

float getDriverDemandPercent(void) {
  m_mutex_enter_blocking(valueFieldsMutex);
  const float demand = s_sensorsState.driverDemandPercent;
  m_mutex_exit(valueFieldsMutex);
  return demand;
}

//-------------------------------------------------------------------------------------------------
// Read air temperature
//-------------------------------------------------------------------------------------------------

/**
 * @brief Read intake air temperature from the G72-like sensor path.
 * @return Intake air temperature in degrees Celsius.
 */
float readAirTemperature(void) {
  float a = 0.0;
  m_mutex_enter_blocking(analog4051Mutex);

  set4051ActivePin(HC4051_I_AIR_TEMP);
  if (fiesta_ntc_read_temperature_spaced_ex(
          JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, sensors_adcSampleDelayUs(),
          R_TEMP_AIR_A, R_TEMP_AIR_B, &a) != HAL_OK) {
    a = 0.0f;
  }
  m_mutex_exit(analog4051Mutex);
  return a;
}

//-------------------------------------------------------------------------------------------------
// Read bar pressure amount
//-------------------------------------------------------------------------------------------------

/**
 * @brief Read boost / manifold pressure from the G71-like sensor path.
 * @return Pressure in bar relative to atmosphere.
 */
float readBarPressure(void) {
  float average = 0.0f;
  (void)sensors_readMuxAverage(HC4051_I_BAR_PRESSURE, &average);
  float val = (average / DIVIDER_PRESSURE_BAR) - 1.0f; // atmospheric pressure

  if (val < 0.0) {
    val = 0.0;
  }
  return val;
}

/**
 * @brief Push the shadow latch to the expander.
 * @return HAL_OK, or the bus error of hal_i2c_write_byte_bus_ex().
 * @note The caller holds sensors_expanderMutex.
 */
static hal_status_t sensors_expanderPushLatch(void) {
  const hal_status_t status = hal_i2c_write_byte_bus_ex(
      JH_HW_NODE_EXPANDER_BUS_INDEX, JH_HW_NODE_EXPANDER_ADDRESS,
      s_sensorsState.pcf8574State, NULL);
  // pcf8574_retry() sends a byte the expander did not take again, so a
  // switch-off that failed once still reaches the output.
  s_sensorsState.pcf8574Unconfirmed = hal_status_is_error(status);
  return status;
}

/**
 * @brief Log a failed expander transfer and update its DTC.
 * @param operation Name of the calling operation.
 * @param status Result of the transfer.
 */
static void sensors_expanderReport(const char *operation, hal_status_t status) {
  const bool failed = hal_status_is_error(status);
  if (failed) {
    derr("%s: I2C%u 0x%02x: %s", operation,
         (unsigned)JH_HW_NODE_EXPANDER_BUS_INDEX,
         (unsigned)JH_HW_NODE_EXPANDER_ADDRESS, hal_status_to_string(status));
  }
  dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, failed);
}

bool pcf8574_init(void) {
  m_mutex_enter_blocking(sensors_expanderMutex);
  s_sensorsState.pcf8574State = 0;
  const hal_status_t status = sensors_expanderPushLatch();
  m_mutex_exit(sensors_expanderMutex);

  sensors_expanderReport("pcf8574_init", status);
  return !hal_status_is_error(status);
}

void pcf8574_write(unsigned char pin, bool value) {
  if (pin > 7) {
    derr("pcf8574_write invalid pin: %u", (unsigned)pin);
    return;
  }

  // Mutate the shadow latch under the expander mutex so concurrent
  // pcf8574_write() calls on two different pins cannot race on the
  // read-modify-write sequence (lost bit update). Also keeps the
  // I2C byte we push in sync with what we just stored locally.
  m_mutex_enter_blocking(sensors_expanderMutex);
  if (value) {
    bitSet(s_sensorsState.pcf8574State, pin);
  } else {
    bitClear(s_sensorsState.pcf8574State, pin);
  }
  const hal_status_t status = sensors_expanderPushLatch();
  m_mutex_exit(sensors_expanderMutex);

  sensors_expanderReport("pcf8574_write", status);
}

hal_status_t pcf8574_readLevel(unsigned char pin, bool *level) {
  if (pin > 7) {
    derr("pcf8574_read invalid pin: %u", (unsigned)pin);
    return HAL_EINVAL;
  }
  if (level == NULL) {
    return HAL_EINVAL;
  }

  // The pins only report: copying them into the commanded latch would keep
  // an output that a failed write left on, and drop a pending switch-off.
  uint8_t raw = 0U;
  m_mutex_enter_blocking(sensors_expanderMutex);
  const hal_status_t status = hal_i2c_read_byte_bus_ex(
      JH_HW_NODE_EXPANDER_BUS_INDEX, JH_HW_NODE_EXPANDER_ADDRESS, &raw);
  m_mutex_exit(sensors_expanderMutex);

  sensors_expanderReport("pcf8574_read", status);
  if (hal_status_is_error(status)) {
    return status;
  }
  *level = (raw & (uint8_t)(1u << pin)) != 0U;
  return HAL_OK;
}

bool pcf8574_read(unsigned char pin) {
  bool level = false;
  return (pcf8574_readLevel(pin, &level) == HAL_OK) && level;
}

void pcf8574_retry(void) {
  m_mutex_enter_blocking(sensors_expanderMutex);
  const bool pending = s_sensorsState.pcf8574Unconfirmed;
  hal_status_t status = HAL_OK;
  if (pending) {
    status = sensors_expanderPushLatch();
  }
  m_mutex_exit(sensors_expanderMutex);
  if (pending) {
    // The failure was logged when it happened; a repeat only keeps the code.
    dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, hal_status_is_error(status));
  }
}

/**
 * @brief Read the legacy throttle-named value as stored in the global value
 * table.
 * @return Current raw driver-demand value.
 * @note This is still the G79/G185-like pedal-demand signal, despite the legacy
 * name.
 */
int32_t getRAWThrottle(void) {
  return (int32_t)(getGlobalValue(F_THROTTLE_POS));
}

/**
 * @brief Refresh F_VOLTS from the ECU's own supply divider on GP28.
 * @note The first reading stands as it is. Later readings pass a first-order
 * filter of SENSORS_SUPPLY_FILTER_S over the time actually elapsed, so a late
 * tick weighs its reading accordingly.
 */
static void sensors_updateSupplyVoltage(void) {
  const float measured = getSystemSupplyVoltage();
  const uint32_t nowMs = hal_millis();
  float volts = measured;
  if (s_sensorsState.supplyReady) {
    const float dt =
        (float)(uint32_t)(nowMs - s_sensorsState.supplyUpdatedMs) * 0.001f;
    volts =
        s_sensorsState.supplyVolts + ((measured - s_sensorsState.supplyVolts) *
                                      dt / (SENSORS_SUPPLY_FILTER_S + dt));
  }
  s_sensorsState.supplyVolts = volts;
  s_sensorsState.supplyUpdatedMs = nowMs;
  s_sensorsState.supplyReady = true;
  setGlobalValue(F_VOLTS, volts);
}

void readMediumValues(void) {
  // The supply is read on every tick; the other values take turns.
  sensors_updateSupplyVoltage();
  pcf8574_retry();
  switch (s_sensorsState.lowCurrentValue) {
  case F_COOLANT_TEMP:
    setGlobalValue(F_COOLANT_TEMP, readCoolantTemp());
    break;
  case F_OIL_TEMP:
    setGlobalValue(F_OIL_TEMP, readOilTemp());
    break;
  case F_INTAKE_TEMP:
    setGlobalValue(F_INTAKE_TEMP, readAirTemperature());
    break;
  case F_FUEL:
    setGlobalValue(F_FUEL, readFuel());
    break;
  default:
    // Not read on this path, or read on every tick above.
    break;
  }
  if (s_sensorsState.lowCurrentValue++ >= F_LAST) {
    s_sensorsState.lowCurrentValue = 0;
  }
}

/**
 * @brief Calculate normalized engine load from pressure and RPM inputs.
 * @param pressureBar Pressure input in bar.
 * @param rpm Engine speed in RPM.
 * @return Engine load percentage clamped to the 0..100 range.
 * @note This helper produces a project-local supervisory load estimate, not an
 * OEM EDC15 quantity or air-mass model.
 */
TESTABLE_STATIC int32_t sensors_calculateEngineLoadFromValues(float pressureBar,
                                                              float rpm) {
  float map = (pressureBar * 255.0f / 2.55f);
  float load = (map / 255.0f) * (rpm / (float)(RPM_MAX_EVER)) * 100.0f;
  int32_t roundedLoad = (int32_t)(load + 0.5f);

  if (roundedLoad < 0) {
    roundedLoad = 0;
  } else if (roundedLoad > 100) {
    roundedLoad = 100;
  }
  return roundedLoad;
}

int32_t getPercentageEngineLoad(void) {
  return sensors_calculateEngineLoadFromValues(getGlobalValue(F_PRESSURE),
                                               getGlobalValue(F_RPM));
}

void readThrottleValues(void) {
  const float raw = (float)readThrottle();
  const float demand = (hal_constrain(raw, 0.0f, (float)PWM_RESOLUTION) /
                        (float)PWM_RESOLUTION) *
                       100.0f;
  const uint32_t nowMs = hal_millis();
  m_mutex_enter_blocking(valueFieldsMutex);
  s_sensorsPersistent.valueFields[F_THROTTLE_POS] = raw;
  if (!s_sensorsState.driverDemandReady || (demand == 0.0f)) {
    s_sensorsState.driverDemandPercent = demand;
    s_sensorsState.driverFilteredPercent = demand;
    s_sensorsState.driverDemandReady = true;
  } else {
    const uint32_t elapsedMs = nowMs - s_sensorsState.driverDemandUpdatedMs;
    const float dt = (float)elapsedMs * 0.001f;
    const float alpha = dt / (SENSORS_DRIVER_FILTER_S + dt);
    s_sensorsState.driverFilteredPercent =
        hal_math_low_pass(alpha, demand, s_sensorsState.driverFilteredPercent);
    if ((demand == 100.0f) &&
        ((demand - s_sensorsState.driverFilteredPercent) <=
         SENSORS_DRIVER_DEADBAND_PERCENT)) {
      s_sensorsState.driverFilteredPercent = demand;
    }
    if ((fabsf(s_sensorsState.driverFilteredPercent -
               s_sensorsState.driverDemandPercent) >=
         SENSORS_DRIVER_DEADBAND_PERCENT) ||
        (s_sensorsState.driverFilteredPercent == 100.0f)) {
      s_sensorsState.driverDemandPercent = s_sensorsState.driverFilteredPercent;
    }
  }
  s_sensorsState.driverDemandUpdatedMs = nowMs;
  m_mutex_exit(valueFieldsMutex);
}

void readHighValues(void) {
  setGlobalValue(F_RPM, (float)RPM_getCurrentRPM(getRPMInstance()));
  setGlobalValue(F_PRESSURE, readBarPressure());
  setGlobalValue(F_CALCULATED_ENGINE_LOAD, (float)getPercentageEngineLoad());

  // Transmit throttle/turbo each high-rate tick to avoid stale cluster values
  // after an occasional dropped frame on the bus.
  CAN_sendThrottleUpdate();
  CAN_sendTurboUpdate();
}

void init4051(void) {
  deb("4051 init");

  if (analog4051Mutex == NULL) {
    m_mutex_init(analog4051Mutex);
  }

  hal_gpio_set_mode(JH_HW_NODE_MUX_C_PIN_OUT, HAL_GPIO_OUTPUT);
  hal_gpio_set_mode(JH_HW_NODE_MUX_B_PIN_OUT, HAL_GPIO_OUTPUT);
  hal_gpio_set_mode(JH_HW_NODE_MUX_A_PIN_OUT, HAL_GPIO_OUTPUT);

  set4051ActivePin(0);
}

void set4051ActivePin(unsigned char pin) {
  hal_gpio_write(JH_HW_NODE_MUX_A_PIN_OUT, (pin & 0x01) > 0);
  hal_gpio_write(JH_HW_NODE_MUX_B_PIN_OUT, (pin & 0x02) > 0);
  hal_gpio_write(JH_HW_NODE_MUX_C_PIN_OUT, (pin & 0x04) > 0);
  // Under the hardware-paced scan the readers see the newest scanned sample,
  // which must already belong to the new channel; polled reads convert live.
  if (hal_adc_scan_is_running()) {
    hal_delay_us(sensors_muxSettleUs());
  }
}

bool isDPFRegenerating(void) { return getGlobalValue(F_DPF_REGEN) > 0; }

void updateValsForDebug(void) {

  float volts = hal_math_round_tenth(getGlobalValue(F_VOLTS));
  if (s_sensorsState.lastVoltage != volts) {
    s_sensorsState.lastVoltage = volts;
    deb("Voltage update: %.1fV", volts);
  }

  int32_t egt = (int32_t)getGlobalValue(F_EGT);
  if (s_sensorsState.lastEGTTemp != egt) {
    s_sensorsState.lastEGTTemp = egt;
    deb("EGT update: %dC", egt);
  }

  int32_t coolant = (int32_t)getGlobalValue(F_COOLANT_TEMP);
  if (s_sensorsState.lastCoolantTemp != coolant) {
    s_sensorsState.lastCoolantTemp = coolant;
    deb("Coolant temp. update: %dC", coolant);
  }

  int32_t oil = (int32_t)getGlobalValue(F_OIL_TEMP);
  if (s_sensorsState.lastOilTemp != oil) {
    s_sensorsState.lastOilTemp = oil;
    deb("Oil temp. update: %dC", oil);
  }

  bool running = RPM_isEngineRunning(getRPMInstance());
  if (s_sensorsState.lastIsEngineRunning != running) {
    s_sensorsState.lastIsEngineRunning = running;
    deb("Engine is running: %s", running ? "yes" : "no");
  }
}

/**
 * @brief Create a PWM channel with the pin polarity of its driver.
 * @param pin GPIO of the channel.
 * @param frequencyHz PWM frequency.
 * @param activeLow True when the driver conducts on a low pin.
 * @return The channel, or NULL when it cannot be created or inverted.
 * @note pwmWrite() puts the command at the end of each period, where the VP37
 * current scan expects conduction to stop at the wrap that applies the next
 * compare. The plain pin is low there, which suits an inverting driver; a
 * driver that conducts on a high pin gets the inverted output.
 */
static hal_pwm_freq_channel_t sensors_createDriverPwm(unsigned char pin,
                                                      uint32_t frequencyHz,
                                                      bool activeLow) {
  hal_pwm_freq_channel_t channel =
      hal_pwm_freq_create(pin, frequencyHz, PWM_RESOLUTION);
  if (channel != NULL) {
    const hal_status_t status = hal_pwm_freq_set_inverted(channel, !activeLow);
    if (hal_status_is_error(status)) {
      // The wrong polarity would drive the load fully at rest; leave the
      // channel unused, so writes report DTC_PWM_CHANNEL_NOT_INIT.
      derr("PWM GP%u polarity: %s", (unsigned)pin,
           hal_status_to_string(status));
      hal_pwm_freq_destroy(channel);
      channel = NULL;
    }
  }
  return channel;
}

_Static_assert(HAL_PWM_FREQ_MAX_CHANNELS >= 3u,
               "the HAL PWM pool must hold the three channels of pwm_init()");

void pwm_init(void) {
  // Reinitialization replaces channels; do not abandon their pool slots.
  if (s_sensorsState.pwmVp37 != NULL) {
    hal_pwm_freq_destroy(s_sensorsState.pwmVp37);
  }
  if (s_sensorsState.pwmTurbo != NULL) {
    hal_pwm_freq_destroy(s_sensorsState.pwmTurbo);
  }
  if (s_sensorsState.pwmAngle != NULL) {
    hal_pwm_freq_destroy(s_sensorsState.pwmAngle);
  }
  s_sensorsState.pwmVp37 = sensors_createDriverPwm(
      JH_HW_NODE_VP37_PIN_QUANTITY_PWM, VP37_PWM_FREQUENCY_HZ,
      JH_HW_NODE_VP37_PROP_ACTIVE_LOW != 0);
  s_sensorsState.pwmTurbo =
      sensors_createDriverPwm(JH_HW_NODE_TURBO_PIN_OUT, TURBO_PWM_FREQUENCY_HZ,
                              JH_HW_NODE_TURBO_PROP_ACTIVE_LOW != 0);
  s_sensorsState.pwmAngle = sensors_createDriverPwm(
      JH_HW_NODE_VP37_PIN_TIMING_PWM, ANGLE_PWM_FREQUENCY_HZ,
      JH_HW_NODE_VP37_PROP_ACTIVE_LOW != 0);
}

TESTABLE_STATIC hal_pwm_freq_channel_t sensors_pwmChannel(unsigned char pin) {
  hal_pwm_freq_channel_t ch = NULL;
  switch (pin) {
  case JH_HW_NODE_TURBO_PIN_OUT:
    ch = s_sensorsState.pwmTurbo;
    break;
  case JH_HW_NODE_VP37_PIN_QUANTITY_PWM:
    ch = s_sensorsState.pwmVp37;
    break;
  case JH_HW_NODE_VP37_PIN_TIMING_PWM:
    ch = s_sensorsState.pwmAngle;
    break;
  default:
    break;
  }
  return ch;
}

bool pwmChannelReady(unsigned char pin) {
  return sensors_pwmChannel(pin) != NULL;
}

#ifdef UNIT_TEST
void pwmReleaseForTest(void) {
  hal_pwm_freq_channel_t *const channels[] = {&s_sensorsState.pwmVp37,
                                              &s_sensorsState.pwmTurbo,
                                              &s_sensorsState.pwmAngle};
  for (size_t i = 0U; i < COUNTOF(channels); i++) {
    if (*channels[i] != NULL) {
      hal_pwm_freq_destroy(*channels[i]);
      *channels[i] = NULL;
    }
  }
}
#endif

bool pwmWrite(unsigned char pin, int32_t val) {
  const hal_pwm_freq_channel_t ch = sensors_pwmChannel(pin);
  if (ch != NULL) {
    // The command takes the end of the period; pwm_init() matched the pin
    // polarity to the driver.
    hal_pwm_freq_write(ch, (PWM_RESOLUTION - val));
  }
  return ch != NULL;
}

void valToPWM(unsigned char pin, int32_t val) {
  if (pwmWrite(pin, val)) {
    dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, false);
  } else {
    derr("config for this pwm is not initialized!");
    dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, true);
  }
}

// ── Adjustometer bus transfer ───────────────────────────────────────────────

hal_status_t i2cReadRegisters(uint8_t address, uint8_t reg, uint8_t *data,
                              size_t len) {
  // The HAL bus lock orders the transfers of both cores; expander traffic
  // runs on its own controller and lock.
  return hal_i2c_write_read_bus_ex(JH_HW_BUS_I2C_INDEX, address, &reg, 1U, data,
                                   len);
}

/**
 * @brief Read ECU supply voltage from the local ADC divider path.
 * @return Supply voltage in volts, clamped to 0 on invalid conversion.
 */
float getSystemSupplyVoltage(void) {
  return fiesta_adc_read_divided_volts(
      JH_HW_NODE_VP37_PIN_SUPPLY_ADC,
      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_HIGH_OHMS,
      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS);
}

bool supplyAllowsHeating(bool running) {
  const float threshold =
      running ? (float)HEATING_VOLTS_OFF : (float)HEATING_VOLTS_ON;
  return getGlobalValue(F_VOLTS) >= threshold;
}
