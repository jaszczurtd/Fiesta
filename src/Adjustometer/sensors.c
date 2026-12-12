#include "sensors.h"
#include "../common/fiesta_sensor_helpers.h"
#include "../common/fiesta_unit_testing.h"
#include "hal/core/hal_compiler.h"
#include <hal/analog/hal_adc_scan.h>
#include <hal/gpio/hal_pwm_freq.h>
#include <hal/i2c/hal_i2c_slave.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The scan carries the two coil nodes only, so every conversion serves the
 * position. A running scan owns the converter; the slow inputs are read in a
 * short pause between two scans. */
#define SCAN_PINS 2U
#define SCAN_FRAME_NS (ADJUSTOMETER_SCAN_CONVERSION_NS * SCAN_PINS)
#define SCAN_BLOCK_FRAMES                                                      \
  ((ADJUSTOMETER_PWM_FILTER_US * 1000U) /                                      \
   (ADJUSTOMETER_WINDOW_BLOCKS * SCAN_FRAME_NS))
#define WINDOW_FRAMES (SCAN_BLOCK_FRAMES * ADJUSTOMETER_WINDOW_BLOCKS)
#define SCAN_BLOCK_US ((SCAN_BLOCK_FRAMES * SCAN_FRAME_NS) / 1000U)
/* The raw value takes the newer half of the window. */
#define RAW_BLOCKS (ADJUSTOMETER_WINDOW_BLOCKS / 2U)
#define MEASUREMENT_RETRY_US 100000U
/* Averaged ADC codes cross the cores as fixed point in sixteenths of a code;
 * the last value marks a failed read. */
#define AUXILIARY_UNITS 16U
#define AUXILIARY_SCALE 16.0f
#define AUXILIARY_INVALID UINT32_MAX

JB_STATIC_ASSERT(SCAN_BLOCK_FRAMES <= ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES,
                 "scan block longer than the ratio estimator takes");
JB_STATIC_ASSERT(WINDOW_FRAMES <= 4096U,
                 "averaging window exceeds the ratio estimator range");
JB_STATIC_ASSERT((ADJUSTOMETER_WINDOW_BLOCKS >= 2U) &&
                     ((ADJUSTOMETER_WINDOW_BLOCKS % 2U) == 0U),
                 "the window needs an even number of blocks");
JB_STATIC_ASSERT((ADJUSTOMETER_EXCITATION_PERIODS > 0U) &&
                     ((ADJUSTOMETER_EXCITATION_PERIODS %
                       ADJUSTOMETER_WINDOW_BLOCKS) == 0U) &&
                     ((2U * ADJUSTOMETER_EXCITATION_PERIODS) < WINDOW_FRAMES),
                 "every scan block must hold whole excitation periods longer "
                 "than two frames");

#if defined(_MSC_VER)
#define SCAN_BUFFER_ALIGN __declspec(align(4))
#else
#define SCAN_BUFFER_ALIGN __attribute__((aligned(4)))
#endif

TESTABLE_STATIC hal_pwm_freq_channel_t excitationA;
TESTABLE_STATIC hal_pwm_freq_channel_t excitationB;
static bool measurementStarted;
static uint32_t measurementRetryUs;
/* Set by startExcitation(), used by prepareRatio(): the frames after which
 * the sampling instants return to the same place of the excitation period,
 * and the excitation periods in that many frames. */
static uint16_t referenceCycleFrames;
static uint16_t referencePeriodsPerCycle;
static adjustometer_ratio_t ratio;
/* Window state belongs to Core0. */
static uint8_t windowIndex;
static uint8_t windowFilled;
static uint32_t windowSequence;
static uint32_t auxiliaryReadMs;
/* When the running scan was started, and how much later than one block after
 * that its first block arrived the last time. */
static uint32_t scanStartUs;
static uint32_t scanStartLatencyUs;
/* Cross-core: written by Core0 inside the sequence lock, read on both. */
static int32_t adjustometerAcross;
static uint32_t adjustometerExcitation;
static uint32_t adjustometerRawSignal;
static uint32_t adjustometerSignal;
static uint32_t adjustometerMeasuredUs;
static uint32_t adjustometerSampleSequence;
static bool measurementValid;
static bool adjustometerReady;
static uint32_t auxiliaryTelemetry;
/* Cross-core: averaged codes of the slow inputs, read by Core0 between two
 * scans and converted by Core1. The count tells Core1 about a new pair. */
static uint32_t auxiliaryFuelCode;
static uint32_t auxiliarySupplyCode;
static uint32_t auxiliaryReadCount;

// ADC EMA filter state for fuel-temp and supply-voltage readings.
// Used by Core1 only - no atomics needed.
static float filteredFuelTemp = 0.0f;
static bool fuelTempFilterReady = false;
static float filteredVoltage = -1.0f;
static uint32_t auxiliaryConvertedCount;

static void resetSensorsState(void);
static bool isSignalLost(void);

/**
 * @brief Initialize the I2C slave interface and unavailable diagnostics.
 */
void initI2C(void) {
  hal_i2c_slave_init(JH_HW_BUS_ECU_PIN_SDA, JH_HW_BUS_ECU_PIN_SCL,
                     ADJUSTOMETER_I2C_ADDR);
  hal_i2c_slave_reg_write8(ADJUSTOMETER_REG_EXT_VERSION,
                           ADJUSTOMETER_EXT_VERSION);
  hal_i2c_slave_reg_write8(ADJUSTOMETER_REG_EXT_SEQ_BEGIN, 0U);
  hal_i2c_slave_reg_write8(ADJUSTOMETER_REG_EXT_FLAGS, 0U);
  hal_i2c_slave_reg_write8(ADJUSTOMETER_REG_EXT_SEQ_END, 0U);
}

/** @brief Greatest common divisor of two non-zero counts. */
static uint32_t commonDivisor(uint32_t a, uint32_t b) {
  uint32_t x = a;
  uint32_t y = b;
  while (y != 0U) {
    const uint32_t rest = x % y;
    x = y;
    y = rest;
  }
  return x;
}

/**
 * @brief Drive the two coil ends in antiphase from one PWM slice.
 *
 * The averaging window holds ADJUSTOMETER_EXCITATION_PERIODS whole periods,
 * so a period is not a whole number of scan frames: the sampling instants
 * step through the period and return to the same place after
 * referenceCycleFrames frames. Every scan block must hold whole such cycles.
 * @return HAL_OK, HAL_EHW without a timer clock or channel, HAL_EUNSUPPORTED
 * when the timer clock cannot give such a period, or the polarity error.
 */
static hal_status_t startExcitation(void) {
  const uint32_t clockHz =
      hal_pwm_freq_source_clock_hz(JH_HW_NODE_EXCITATION_A_PIN_OUT);
  const uint64_t frameScaled = (uint64_t)clockHz * SCAN_FRAME_NS;
  if ((clockHz == 0U) || ((frameScaled % 1000000000ULL) != 0U)) {
    return (clockHz == 0U) ? HAL_EHW : HAL_EUNSUPPORTED;
  }
  const uint32_t frameCounts = (uint32_t)(frameScaled / 1000000000ULL);
  const uint32_t windowCounts = frameCounts * WINDOW_FRAMES;
  const uint32_t counts = windowCounts / ADJUSTOMETER_EXCITATION_PERIODS;
  /* Whole periods in the window, and two equal halves of each. */
  if (((windowCounts % ADJUSTOMETER_EXCITATION_PERIODS) != 0U) ||
      ((counts & 1U) != 0U) || (counts < (2U * frameCounts))) {
    return HAL_EUNSUPPORTED;
  }
  const uint32_t divisor = commonDivisor(counts, frameCounts);
  const uint32_t cycleFrames = counts / divisor;
  if ((cycleFrames > ADJUSTOMETER_RATIO_MAX_CYCLE) ||
      ((SCAN_BLOCK_FRAMES % cycleFrames) != 0U)) {
    return HAL_EUNSUPPORTED;
  }
  referenceCycleFrames = (uint16_t)cycleFrames;
  referencePeriodsPerCycle = (uint16_t)(frameCounts / divisor);
  /* Rounded down, so the timer divider stays at one and the period is
   * exactly `counts` timer clocks. */
  const uint32_t frequencyHz = clockHz / counts;

  if (excitationA == NULL) {
    excitationA = hal_pwm_freq_create(JH_HW_NODE_EXCITATION_A_PIN_OUT,
                                      frequencyHz, counts);
  }
  if (excitationB == NULL) {
    excitationB = hal_pwm_freq_create(JH_HW_NODE_EXCITATION_B_PIN_OUT,
                                      frequencyHz, counts);
  }
  if ((excitationA == NULL) || (excitationB == NULL)) {
    return HAL_EHW;
  }
  const hal_status_t status = hal_pwm_freq_set_inverted(excitationB, true);
  if (status != HAL_OK) {
    return status;
  }
  /* The reference assumes exactly `counts` timer clocks per period: the
   * reported period may differ by less than half a clock. */
  const uint64_t periodNs = ((uint64_t)counts * 1000000000ULL) / clockHz;
  const uint32_t actualNs = hal_pwm_freq_get_period_ns(excitationA);
  const uint64_t errorNs = (actualNs > periodNs)
                               ? ((uint64_t)actualNs - periodNs)
                               : (periodNs - actualNs);
  if (errorNs > (500000000ULL / clockHz)) {
    return HAL_EUNSUPPORTED;
  }
  const uint32_t halfCounts = counts / 2U;
  hal_pwm_freq_write(excitationA, (int)halfCounts);
  hal_pwm_freq_write(excitationB, (int)halfCounts);
  return HAL_OK;
}

/**
 * @brief Start the hardware-paced scan of the two coil nodes.
 * @param gapBlocks Blocks of the window that pass unmeasured before the first
 * block of this scan; they are bridged like missed ones.
 * @return HAL_OK, the scan start error, or HAL_EUNSUPPORTED when the converter
 * runs at another frame period than the excitation was derived from.
 */
static hal_status_t startScan(uint32_t gapBlocks) {
  /* Both halves of the scan block; the scan owns them while it runs. */
  SCAN_BUFFER_ALIGN static uint16_t
      scanBuffer[2U * SCAN_BLOCK_FRAMES * SCAN_PINS];
  hal_adc_scan_config_t config;
  (void)memset(&config, 0, sizeof(config));
  config.pins[0] = JH_HW_NODE_EXCITATION_MONITOR_PIN_IN;
  config.pins[1] = JH_HW_NODE_COIL_COMMON_PIN_IN;
  config.pin_count = SCAN_PINS;
  config.conversion_period_ns = ADJUSTOMETER_SCAN_CONVERSION_NS;
  config.buffer = scanBuffer;
  config.block_frames = SCAN_BLOCK_FRAMES;
  scanStartUs = hal_micros();
  hal_status_t status = hal_adc_scan_start(&config);
  if ((status == HAL_OK) && (hal_adc_scan_frame_period_ns() != SCAN_FRAME_NS)) {
    status = HAL_EUNSUPPORTED;
    (void)hal_adc_scan_stop();
  }
  /* Block numbers begin again at one with every scan. */
  windowSequence = 0U - gapBlocks;
  return status;
}

/**
 * @brief Build the detection reference for the running scan.
 * @return HAL_OK or HAL_EUNSUPPORTED for a layout the estimator rejects.
 */
static hal_status_t prepareRatio(void) {
  adjustometer_ratio_config_t ratioConfig;
  (void)memset(&ratioConfig, 0, sizeof(ratioConfig));
  ratioConfig.pinCount = SCAN_PINS;
  ratioConfig.excitationPos =
      hal_adc_scan_pin_position(JH_HW_NODE_EXCITATION_MONITOR_PIN_IN);
  ratioConfig.sensePos =
      hal_adc_scan_pin_position(JH_HW_NODE_COIL_COMMON_PIN_IN);
  ratioConfig.cycleFrames = referenceCycleFrames;
  ratioConfig.periodsPerCycle = referencePeriodsPerCycle;
  ratioConfig.gainNum = EXCITATION_DIVIDER_NUM;
  ratioConfig.gainDen = EXCITATION_DIVIDER_DEN;
  ratioConfig.axisDegrees = ADJUSTOMETER_DETECTION_AXIS_DEG;
  ratioConfig.countsPerUnit = ADJUSTOMETER_COUNTS_PER_UNIT;
  ratioConfig.shapeOrigin = ADJUSTOMETER_AXIS_ORIGIN_PERMILLE;
  ratioConfig.shapeSpan = ADJUSTOMETER_AXIS_SPAN_PERMILLE;
  ratioConfig.shapePermille = ADJUSTOMETER_AXIS_BEND_PERMILLE;
  ratioConfig.minExcitation = ADJUSTOMETER_EXCITATION_MIN;
  ratioConfig.maxExcitation = ADJUSTOMETER_EXCITATION_MAX;
  ratioConfig.maxMeanMismatch = ADJUSTOMETER_MEAN_MISMATCH_MAX;
  return (adjustometer_ratio_prepare(&ratio, &ratioConfig) == HAL_OK)
             ? HAL_OK
             : HAL_EUNSUPPORTED;
}

static bool startMeasurement(void) {
  bool started = (startExcitation() == HAL_OK) && (startScan(0U) == HAL_OK);
  if (started && (prepareRatio() != HAL_OK)) {
    (void)hal_adc_scan_stop();
    started = false;
  }
  return started;
}

/** @brief Pack an averaged ADC code for the other core. */
static uint32_t auxiliaryCode(hal_status_t status, float average) {
  uint32_t code = AUXILIARY_INVALID;
  if ((status == HAL_OK) && (average >= 0.0f)) {
    const float scaled = average * AUXILIARY_SCALE;
    code = (uint32_t)lroundf(scaled);
  }
  return code;
}

/**
 * @brief Read the fuel temperature and supply inputs; Core0, no scan running.
 */
TESTABLE_STATIC void readAuxiliaryInputs(void) {
  float fuel = 0.0f;
  float supply = 0.0f;
  const hal_status_t fuelStatus =
      fiesta_adc_read_average_ex(JH_HW_NODE_FUEL_TEMPERATURE_PIN_IN, &fuel);
  const hal_status_t supplyStatus =
      fiesta_adc_read_average_ex(JH_HW_NODE_SUPPLY_VOLTAGE_PIN_IN, &supply);
  HAL_ATOMIC_STORE(&auxiliaryFuelCode, auxiliaryCode(fuelStatus, fuel),
                   HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&auxiliarySupplyCode, auxiliaryCode(supplyStatus, supply),
                   HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_FETCH_ADD(&auxiliaryReadCount, 1U, HAL_ATOMIC_RELEASE);
  auxiliaryReadMs = hal_millis();
}

void initSensors(void) {
  resetSensorsState();
  hal_adc_set_resolution(HAL_ADC_UTIL_DEFAULT_BITS);

  (void)hal_adc_scan_stop();
  readAuxiliaryInputs();
  measurementStarted = startMeasurement();
  measurementRetryUs = hal_micros();
}

/** @brief Publish one coherent measurement; Core0 only. */
static void publishMeasurement(uint32_t rawSignal, uint32_t signal,
                               const adjustometer_ratio_detail_t *detail,
                               uint32_t measuredUs) {
  HAL_ATOMIC_FETCH_ADD(&adjustometerSampleSequence, 1U, HAL_ATOMIC_ACQ_REL);
  HAL_ATOMIC_STORE(&adjustometerRawSignal, rawSignal, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&adjustometerSignal, signal, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&adjustometerAcross, detail->across, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&adjustometerExcitation, (uint32_t)detail->excitation,
                   HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&adjustometerMeasuredUs, measuredUs, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&measurementValid, true, HAL_ATOMIC_RELEASE);
  HAL_ATOMIC_STORE(&adjustometerReady, true, HAL_ATOMIC_RELEASE);
  HAL_ATOMIC_FETCH_ADD(&adjustometerSampleSequence, 1U, HAL_ATOMIC_RELEASE);
}

/** @brief Forget the window after a gap or a rejected block. */
static void discardWindow(void) {
  windowIndex = 0U;
  windowFilled = 0U;
}

/** @brief Drop the window and report the measurement invalid. */
static void rejectWindow(void) {
  discardWindow();
  HAL_ATOMIC_STORE(&measurementValid, false, HAL_ATOMIC_RELEASE);
}

static adjustometer_ratio_sums_t windowBlocks[ADJUSTOMETER_WINDOW_BLOCKS];

/**
 * @brief Keep the window whole over scan blocks the firmware did not take.
 *
 * The window is one actuator drive period long, so the block a missed one
 * would replace was taken at the same place of that period. It stays in the
 * window: the drive ripple keeps cancelling and the next result follows
 * without a pause. A gap as long as the raw value, or one before the window
 * is full, restarts the window.
 * @param missed Blocks lost before the one that arrived.
 */
static void bridgeMissedBlocks(uint32_t missed) {
  if ((missed >= RAW_BLOCKS) || (windowFilled < COUNTOF(windowBlocks))) {
    discardWindow();
    return;
  }
  windowIndex = (uint8_t)((windowIndex + missed) % COUNTOF(windowBlocks));
}

/** @brief Fold one scan block into the window and publish a full window. */
static void processBlock(const hal_adc_scan_block_t *block) {
  if (windowFilled != 0U) {
    const uint32_t missed = block->sequence - windowSequence - 1U;
    if (missed != 0U) {
      bridgeMissedBlocks(missed);
    }
  }
  windowSequence = block->sequence;

  adjustometer_ratio_sums_t *const newest = &windowBlocks[windowIndex];
  /* Whole cycles in every block: each starts at the same place of the
   * reference, and the alignment removes the phase of this scan. */
  if ((block->pin_count != SCAN_PINS) || (block->frames != SCAN_BLOCK_FRAMES) ||
      (adjustometer_ratio_accumulate(&ratio, block->samples, block->frames, 0U,
                                     newest) != HAL_OK) ||
      (adjustometer_ratio_align(&ratio, newest) != HAL_OK)) {
    rejectWindow();
    return;
  }
  const uint8_t newestIndex = windowIndex;
  windowIndex = (uint8_t)((windowIndex + 1U) % COUNTOF(windowBlocks));
  if (windowFilled < COUNTOF(windowBlocks)) {
    ++windowFilled;
  }
  if (windowFilled < COUNTOF(windowBlocks)) {
    return;
  }
  adjustometer_ratio_sums_t window;
  adjustometer_ratio_sums_t recent;
  (void)memset(&window, 0, sizeof(window));
  (void)memset(&recent, 0, sizeof(recent));
  for (uint8_t i = 0U; i < COUNTOF(windowBlocks); ++i) {
    /* Newest first, so the raw value takes the first RAW_BLOCKS of them. */
    const uint8_t index =
        (uint8_t)(((uint8_t)(newestIndex + COUNTOF(windowBlocks)) - i) %
                  COUNTOF(windowBlocks));
    adjustometer_ratio_add(&window, &windowBlocks[index]);
    if (i < RAW_BLOCKS) {
      adjustometer_ratio_add(&recent, &windowBlocks[index]);
    }
  }
  uint32_t signal = 0U;
  uint32_t rawSignal = 0U;
  adjustometer_ratio_detail_t detail = {0, 0U};
  if ((adjustometer_ratio_signal(&ratio, &window, &signal, &detail) !=
       HAL_OK) ||
      (adjustometer_ratio_signal(&ratio, &recent, &rawSignal, NULL) !=
       HAL_OK)) {
    rejectWindow();
    return;
  }
  publishMeasurement(rawSignal, signal, &detail, block->completed_us);
}

/** @brief Stop measuring until the retry time has passed. */
static void suspendMeasurement(void) {
  rejectWindow();
  (void)hal_adc_scan_stop();
  measurementStarted = false;
  measurementRetryUs = hal_micros();
}

/**
 * @brief Read the slow inputs between two scans.
 *
 * The new scan has its own phase against the excitation; the aligned blocks
 * of both scans share the window. Its blocks end a whole number of block
 * times after the last block of the old scan, so the window keeps the length
 * of the actuator drive period and the drive ripple still cancels.
 * @param completedUs Completion time of the last block of the old scan.
 */
static void refreshAuxiliaryInputs(uint32_t completedUs) {
  if (hal_adc_scan_stop() != HAL_OK) {
    /* The scan goes on; the next block tries again. */
    return;
  }
  readAuxiliaryInputs();
  /* The start itself takes scanStartLatencyUs: begin that much early. */
  const uint32_t elapsedUs = (hal_micros() - completedUs) + scanStartLatencyUs;
  const uint32_t gapBlocks = (elapsedUs + SCAN_BLOCK_US - 1U) / SCAN_BLOCK_US;
  hal_delay_us((gapBlocks * SCAN_BLOCK_US) - elapsedUs);
  if (startScan(gapBlocks) != HAL_OK) {
    suspendMeasurement();
  }
}

/**
 * @brief Note how long the scan took to start; Core0, on its first block.
 * @param completedUs Completion time of the first block of the scan.
 */
static void measureScanStart(uint32_t completedUs) {
  const uint32_t sinceStartUs = completedUs - scanStartUs;
  uint32_t latencyUs =
      (sinceStartUs > SCAN_BLOCK_US) ? (sinceStartUs - SCAN_BLOCK_US) : 0U;
  if (latencyUs > (SCAN_BLOCK_US / 2U)) {
    latencyUs = SCAN_BLOCK_US / 2U;
  }
  scanStartLatencyUs = latencyUs;
}

void updateAdjustometerMeasurement(void) {
  if (!measurementStarted) {
    const uint32_t nowUs = hal_micros();
    if (!hal_elapsed_u32(nowUs, measurementRetryUs, MEASUREMENT_RETRY_US)) {
      return;
    }
    measurementRetryUs = nowUs;
    (void)hal_adc_scan_stop();
    readAuxiliaryInputs();
    measurementStarted = startMeasurement();
    return;
  }
  hal_adc_scan_block_t block;
  const hal_status_t status = hal_adc_scan_take(&block);
  if (status == HAL_EAGAIN) {
    return;
  }
  if (status != HAL_OK) {
    suspendMeasurement();
    return;
  }
  if (block.sequence == 1U) {
    measureScanStart(block.completed_us);
  }
  processBlock(&block);
  if (hal_elapsed_u32(hal_millis(), auxiliaryReadMs,
                      ADJUSTOMETER_AUX_PERIOD_MS)) {
    refreshAuxiliaryInputs(block.completed_us);
  }
}

/**
 * @brief Check whether the ratio measurement is missing or stale.
 * @return True without a valid window inside the signal-loss time.
 */
static bool isSignalLost(void) {
  if (!HAL_ATOMIC_LOAD(&measurementValid, HAL_ATOMIC_ACQUIRE)) {
    return true;
  }
  const uint32_t measuredUs =
      HAL_ATOMIC_LOAD(&adjustometerMeasuredUs, HAL_ATOMIC_ACQUIRE);
  return (hal_micros() - measuredUs) > ADJUSTOMETER_SIGNAL_LOSS_US;
}

/** @brief Signed distance of the published signal from the reference. */
static int32_t signedDelta(void) {
  const uint32_t signal =
      HAL_ATOMIC_LOAD(&adjustometerSignal, HAL_ATOMIC_ACQUIRE);
  return (int32_t)signal - (int32_t)ADJUSTOMETER_RATIO_BASELINE;
}

int32_t getAdjustometerAcross(void) {
  return HAL_ATOMIC_LOAD(&adjustometerAcross, HAL_ATOMIC_ACQUIRE);
}

uint32_t getAdjustometerExcitation(void) {
  return HAL_ATOMIC_LOAD(&adjustometerExcitation, HAL_ATOMIC_ACQUIRE);
}

int32_t getAdjustometerPulses(void) {
  if (isSignalLost()) {
    return 0;
  }
  return abs(signedDelta());
}

/**
 * @brief Build the module status bitmask from current signal and ADC state.
 * @return Packed Adjustometer status flags.
 */
uint8_t getAdjustometerStatus(void) {
  uint8_t status = ADJ_STATUS_OK;

  if (isSignalLost()) {
    status |= ADJ_STATUS_SIGNAL_LOST;
  }
  if (!HAL_ATOMIC_LOAD(&adjustometerReady, HAL_ATOMIC_ACQUIRE)) {
    status |= ADJ_STATUS_BASELINE_PENDING;
  }
  status |=
      (uint8_t)(HAL_ATOMIC_LOAD(&auxiliaryTelemetry, HAL_ATOMIC_ACQUIRE) >> 24);

  return status;
}

bool isAdjustometerReady(void) {
  return HAL_ATOMIC_LOAD(&adjustometerReady, HAL_ATOMIC_ACQUIRE);
}

/**
 * @brief Reset all runtime sensor and filter state.
 */
static void resetSensorsState(void) {
  discardWindow();
  windowSequence = 0U;
  scanStartUs = 0U;
  scanStartLatencyUs = 0U;
  auxiliaryReadMs = 0U;
  auxiliaryFuelCode = AUXILIARY_INVALID;
  auxiliarySupplyCode = AUXILIARY_INVALID;
  auxiliaryReadCount = 0U;
  auxiliaryConvertedCount = 0U;
  adjustometerAcross = 0;
  adjustometerExcitation = 0U;
  adjustometerRawSignal = 0U;
  adjustometerSignal = 0U;
  adjustometerMeasuredUs = 0U;
  adjustometerSampleSequence = 0U;
  const uint32_t brokenStatus =
      (uint32_t)ADJ_STATUS_FUEL_TEMP_BROKEN | (uint32_t)ADJ_STATUS_VOLTAGE_BAD;
  auxiliaryTelemetry = brokenStatus << 24;
  HAL_ATOMIC_STORE(&measurementValid, false, HAL_ATOMIC_RELEASE);
  HAL_ATOMIC_STORE(&adjustometerReady, false, HAL_ATOMIC_RELEASE);
  filteredFuelTemp = 0.0f;
  fuelTempFilterReady = false;
  filteredVoltage = -1.0f;
}

/**
 * @brief Apply the ADC-side floating-point EMA filter.
 * @param raw Latest ADC-derived value.
 * @param prev Previous filtered value.
 * @return Updated filtered value.
 */
static float adcEma(float raw, float prev) {
  const uint32_t weight = 1UL << ADC_EMA_SHIFT;
  return prev + ((raw - prev) / (float)weight);
}

/**
 * @brief Read and filter the module supply voltage.
 * @return Tenths-of-volt value clamped to an 8-bit register.
 */
TESTABLE_STATIC uint8_t getSupplyVoltageRaw(void) {
  const uint32_t code =
      HAL_ATOMIC_LOAD(&auxiliarySupplyCode, HAL_ATOMIC_RELAXED);
  float volts = 0.0f;
  const uint32_t rounded =
      (code == AUXILIARY_INVALID)
          ? 0U
          : ((code + (AUXILIARY_UNITS / 2U)) / AUXILIARY_UNITS);
  if ((code == AUXILIARY_INVALID) ||
      (fiesta_adc_to_voltage_ex((int)rounded, (float)VDIV_R1_KOHM,
                                (float)VDIV_R2_KOHM, &volts) != HAL_OK)) {
    volts = 0.0f;
  }
  filteredVoltage =
      (filteredVoltage < 0.0f) ? volts : adcEma(volts, filteredVoltage);
  if (isnan(filteredVoltage) || (filteredVoltage < 0.0f)) {
    filteredVoltage = 0.0f;
  }
  // Return tenths-of-volt clamped to uint8_t (0 = 0.0 V, 255 = 25.5 V).
  float tv = (filteredVoltage * 10.0f) + 0.5f;
  if (tv > 255.0f) {
    tv = 255.0f;
  }
  return (uint8_t)tv;
}

/**
 * @brief Read and filter the fuel temperature sensor.
 * @param out Non-NULL destination in Celsius, unchanged on error.
 * @return HAL_OK, conversion error, or HAL_EIO outside the sensor range.
 * @note This is the module's G81-like fuel-temperature input.
 */
TESTABLE_STATIC hal_status_t getFuelTemperatureRaw(int16_t *out) {
  if (out == NULL) {
    return HAL_EINVAL;
  }
  const uint32_t code = HAL_ATOMIC_LOAD(&auxiliaryFuelCode, HAL_ATOMIC_RELAXED);
  float tempC = 0.0f;
  hal_status_t status = HAL_EIO;
  if (code != AUXILIARY_INVALID) {
    const float average = (float)code / AUXILIARY_SCALE;
    status = fiesta_ntc_temperature_from_average_ex(average, R_VP37_FUEL_A,
                                                    R_VP37_FUEL_B, &tempC);
  }
  if ((status == HAL_OK) &&
      (!isfinite(tempC) || (tempC < (float)ADJUSTOMETER_FUEL_TEMP_MIN_C) ||
       (tempC > (float)ADJUSTOMETER_FUEL_TEMP_MAX_C))) {
    status = HAL_EIO;
  }
  if (status != HAL_OK) {
    fuelTempFilterReady = false;
    return status;
  }
  filteredFuelTemp =
      fuelTempFilterReady ? adcEma(tempC, filteredFuelTemp) : tempC;
  fuelTempFilterReady = true;
  *out = (int16_t)roundf(filteredFuelTemp);
  return HAL_OK;
}

void updateAuxiliarySensors(void) {
  /* One filter step for every pair Core0 has read. */
  const uint32_t readCount =
      HAL_ATOMIC_LOAD(&auxiliaryReadCount, HAL_ATOMIC_ACQUIRE);
  if (readCount == auxiliaryConvertedCount) {
    return;
  }
  auxiliaryConvertedCount = readCount;
  const uint8_t voltage = getSupplyVoltageRaw();
  const uint32_t previous =
      HAL_ATOMIC_LOAD(&auxiliaryTelemetry, HAL_ATOMIC_ACQUIRE);
  int16_t fuelTemp = (int16_t)(uint16_t)(previous >> 8);
  uint8_t status = 0U;
  if (getFuelTemperatureRaw(&fuelTemp) != HAL_OK) {
    status |= ADJ_STATUS_FUEL_TEMP_BROKEN;
  }
  if ((voltage < ADJ_VOLTAGE_MIN_TV) || (voltage > ADJ_VOLTAGE_MAX_TV)) {
    status |= ADJ_STATUS_VOLTAGE_BAD;
  }
  const uint32_t packed =
      voltage | ((uint32_t)(uint16_t)fuelTemp << 8) | ((uint32_t)status << 24);
  HAL_ATOMIC_STORE(&auxiliaryTelemetry, packed, HAL_ATOMIC_RELEASE);
}

hal_status_t getAdjustometerFeedback(adjustometer_feedback_t *out) {
  if (out == NULL) {
    return HAL_EINVAL;
  }
  for (unsigned int attempt = 0U; attempt < 3U; attempt++) {
    const uint32_t before =
        HAL_ATOMIC_LOAD(&adjustometerSampleSequence, HAL_ATOMIC_ACQUIRE);
    if ((before & 1U) != 0U) {
      continue;
    }
    adjustometer_feedback_t sample;
    sample.rawHz = HAL_ATOMIC_LOAD(&adjustometerRawSignal, HAL_ATOMIC_RELAXED);
    sample.filteredHz =
        HAL_ATOMIC_LOAD(&adjustometerSignal, HAL_ATOMIC_RELAXED);
    sample.baselineHz = ADJUSTOMETER_RATIO_BASELINE;
    sample.measuredUs =
        HAL_ATOMIC_LOAD(&adjustometerMeasuredUs, HAL_ATOMIC_RELAXED);
    sample.number = before >> 1;
    sample.pulseHz =
        (int16_t)hal_constrain(getAdjustometerPulses(), 0, INT16_MAX);
    sample.status = getAdjustometerStatus() &
                    (ADJ_STATUS_SIGNAL_LOST | ADJ_STATUS_BASELINE_PENDING);
    const uint32_t auxiliary =
        HAL_ATOMIC_LOAD(&auxiliaryTelemetry, HAL_ATOMIC_ACQUIRE);
    sample.status |= (uint8_t)(auxiliary >> 24);
    sample.voltage = (uint8_t)auxiliary;
    sample.fuelTemp = (int16_t)(uint16_t)(auxiliary >> 8);
    HAL_ATOMIC_THREAD_FENCE(HAL_ATOMIC_SEQ_CST);
    if (before !=
        HAL_ATOMIC_LOAD(&adjustometerSampleSequence, HAL_ATOMIC_ACQUIRE)) {
      continue;
    }
    const uint32_t ageUs = hal_micros() - sample.measuredUs;
    sample.ageUs = (uint16_t)((ageUs > UINT16_MAX) ? UINT16_MAX : ageUs);
    *out = sample;
    return HAL_OK;
  }
  return HAL_EAGAIN;
}
