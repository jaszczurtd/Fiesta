// The bench side of the VP37 module: board services on the test stand's own
// hardware. The power stage is the twin of the ECU one, the stop valve output
// is a plain GPIO, and the Adjustometer transfer owns the I2C bus alone, so it
// needs no bus mutex.

#include "vp37_bench_adapter.h"

#include "hardwareConfig.h"

#include <hal/storage/hal_eeprom.h>
#include <hal/storage/hal_kv.h>
#include <utils/multicoreWatchdog.h>

static hal_pwm_freq_channel_t s_quantityChannel;
static hal_pwm_freq_channel_t s_timingChannel;

static hal_status_t vp37BenchOpenCalibrationStore(void) {
  hal_status_t status =
      hal_eeprom_init(HAL_EEPROM_FLASH, HAL_RP_FLASH_EEPROM_SIZE, 0);
  if (status == HAL_OK) {
    status = hal_kv_init_ex(0U, HAL_RP_FLASH_EEPROM_SIZE);
  }
  if (status == HAL_OK) {
    status = hal_kv_set_read_through(true);
  }
  return status;
}

static hal_status_t
vp37BenchSaveCalibration(const VP37CalibrationReference *reference) {
  const hal_status_t status = hal_kv_prepare_ex();
  return status == HAL_OK ? VP37_saveCalibrationToKv(reference) : status;
}

static bool vp37BenchCalibrationPermitted(void) {
  // This board operates the pump on a stationary fixture and follows its own
  // rules: the calibration does not depend on the stop valve.
  return true;
}

static hal_status_t vp37BenchLoadNothing(VP37CalibrationReference *reference) {
  (void)reference;
  return HAL_ENOENT;
}

/* Whether the last start was forced, and whether the demand still waits for
 * the pot to come back to rest. Core 1 writes both; the held flag is read by
 * core 0 for the display, one word through relaxed atomics. */
static bool s_calibrationForced = false;
static uint32_t s_demandHeldWord = 0U;

#ifdef UNIT_TEST
static VP37BenchInitFn s_initForTest = NULL;

void vp37BenchSetInitForTest(VP37BenchInitFn init) { s_initForTest = init; }
#endif

static VP37InitStatus vp37BenchInit(VP37Pump *pump,
                                    const VP37CalibrationStorage *storage) {
#ifdef UNIT_TEST
  if (s_initForTest != NULL) {
    return s_initForTest(pump, storage);
  }
#endif
  return VP37_initWithCalibration(pump, storage);
}

static int32_t vp37BenchPotRaw(void) {
  return hal_constrain(hal_adc_read(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN), 0,
                       VP37_BENCH_POT_RAW_MAX);
}

// The bench writes the plain pin, low at the end of the period. That conducts
// only through inverting drivers; the ECU inverts the pin for the others.
#if JH_HW_NODE_VP37_PROP_ACTIVE_LOW == 0
#error "the bench adapter drives only activeLow VP37 power stages"
#endif

/** @brief The command as the power stage takes it: at the end of each period,
 * like the ECU writes it, on the low pin of the inverting drivers. */
static void vp37BenchWrite(hal_pwm_freq_channel_t channel, int32_t command) {
  if (channel != NULL) {
    hal_pwm_freq_write(channel, (VP37_PWM_RESOLUTION - command));
  }
}

static void vp37BenchWriteQuantity(int32_t command) {
  vp37BenchWrite(s_quantityChannel, command);
}

static void vp37BenchWriteTiming(int32_t command) {
  vp37BenchWrite(s_timingChannel, command);
}

static void vp37BenchSetStopValveOpen(bool open) {
  hal_gpio_write(JH_HW_NODE_VP37_PIN_ENABLE, open);
}

static bool vp37BenchStopValveOpen(void) {
  return hal_gpio_read(JH_HW_NODE_VP37_PIN_ENABLE);
}

static hal_status_t vp37BenchAdjustometerTransfer(uint8_t reg, uint8_t *data,
                                                  size_t length) {
  return hal_i2c_write_read_bus_ex(JH_HW_BUS_I2C_INDEX, ADJUSTOMETER_I2C_ADDR,
                                   &reg, 1U, data, length);
}

static const VP37Callbacks k_vp37BenchCallbacks = {
    .writeQuantityPwm = vp37BenchWriteQuantity,
    .writeTimingPwm = vp37BenchWriteTiming,
    .setStopValveOpen = vp37BenchSetStopValveOpen,
    .stopValveOpen = vp37BenchStopValveOpen,
    .adjustometerTransfer = vp37BenchAdjustometerTransfer,
    .feedWatchdog = watchdog_feed,
};

const VP37Callbacks *vp37BenchCallbacks(void) { return &k_vp37BenchCallbacks; }

VP37InitStatus vp37BenchAdapterStart(VP37Pump *pump) {
  static const VP37CalibrationStorage storage = {
      .load = VP37_loadCalibrationFromKv,
      .save = vp37BenchSaveCalibration,
      .calibrationPermitted = vp37BenchCalibrationPermitted,
  };
  /* A forced start measures the stroke again: it reads no reference, so the
   * full sweeps run, and saves the new one as soon as two of them agree. A
   * run that fails before that leaves the old reference in flash. */
  static const VP37CalibrationStorage forcedStorage = {
      .load = vp37BenchLoadNothing,
      .save = vp37BenchSaveCalibration,
      .calibrationPermitted = vp37BenchCalibrationPermitted,
  };
  VP37InitStatus status = VP37_INIT_OUTPUT_UNAVAILABLE;

  if (VP37_isReady(pump)) {
    /* VP37_init() would refuse this start anyway; refuse it before the
     * drive outputs are torn down, so a running pump keeps running. */
    return VP37_INIT_ALREADY_INITIALIZED;
  }

  hal_gpio_set_mode(JH_HW_NODE_VP37_PIN_ENABLE, HAL_GPIO_OUTPUT);
  hal_gpio_write(JH_HW_NODE_VP37_PIN_ENABLE, false);

  // Reinitialization replaces channels; do not abandon their pool slots.
  if (s_quantityChannel != NULL) {
    hal_pwm_freq_destroy(s_quantityChannel);
  }
  if (s_timingChannel != NULL) {
    hal_pwm_freq_destroy(s_timingChannel);
  }
  s_quantityChannel =
      hal_pwm_freq_create(JH_HW_NODE_VP37_PIN_QUANTITY_PWM,
                          VP37_PWM_FREQUENCY_HZ, VP37_PWM_RESOLUTION);
  s_timingChannel =
      hal_pwm_freq_create(JH_HW_NODE_VP37_PIN_TIMING_PWM,
                          VP37_TIMING_PWM_FREQUENCY_HZ, VP37_PWM_RESOLUTION);

  if ((s_quantityChannel != NULL) && (s_timingChannel != NULL)) {
    vp37BenchWriteQuantity(0);
    vp37BenchWriteTiming(0);
    const hal_status_t storageStatus = vp37BenchOpenCalibrationStore();
    if (storageStatus != HAL_OK) {
      derr("VP37 bench calibration storage: %s",
           hal_status_to_string(storageStatus));
    }
    // The scan belongs to this core, like on the ECU: its completion
    // interrupt must run where the blocks are consumed.
    const hal_status_t scanStatus = VP37_currentScanStart();
    if (scanStatus != HAL_OK) {
      derr("VP37 bench scan start failed: %s",
           hal_status_to_string(scanStatus));
    }
    (void)VP37_setCallbacks(pump, &k_vp37BenchCallbacks);
    s_calibrationForced = vp37BenchPotRaw() >= VP37_BENCH_POT_FORCE_CAL_RAW;
    if (s_calibrationForced) {
      deb("VP37 bench: pot at the top, the stored reference is ignored and "
          "the stroke measured again");
    }
    HAL_ATOMIC_STORE(&s_demandHeldWord, s_calibrationForced ? 1U : 0U,
                     HAL_ATOMIC_RELAXED);
    // The storage leaves closesStopValve false: the bench calibrates whatever
    // the stop valve does and never waits for its readback.
    status =
        vp37BenchInit(pump, s_calibrationForced ? &forcedStorage : &storage);
    if (status == VP37_INIT_OK) {
      // A running pump gets the valve open, as before the calibration rule.
      VP37_setStopValveOpen(pump, true);
    }
  } else {
    derr("VP37 bench drive outputs are not initialized");
  }
  return status;
}

#ifdef UNIT_TEST
hal_pwm_freq_channel_t vp37BenchQuantityChannel(void) {
  return s_quantityChannel;
}
hal_pwm_freq_channel_t vp37BenchTimingChannel(void) { return s_timingChannel; }
#endif

uint16_t vp37BenchDemandNormalized(uint16_t limit) {
  const uint32_t pot = (uint32_t)vp37BenchPotRaw();
  const uint32_t span = (uint32_t)VP37_BENCH_POT_RAW_MAX;
  return (uint16_t)(((pot * (uint32_t)limit) + (span / 2U)) / span);
}

bool vp37BenchCalibrationForced(void) { return s_calibrationForced; }

bool vp37BenchDemandHeld(void) {
  return HAL_ATOMIC_LOAD(&s_demandHeldWord, HAL_ATOMIC_RELAXED) != 0U;
}

uint16_t vp37BenchDemandCommand(uint16_t limit) {
  bool held = vp37BenchDemandHeld();
  if (held && (vp37BenchPotRaw() <= VP37_BENCH_POT_REST_RAW)) {
    HAL_ATOMIC_STORE(&s_demandHeldWord, 0U, HAL_ATOMIC_RELAXED);
    held = false;
  }
  uint16_t command = 0U;
  if (!held) {
    command = vp37BenchDemandNormalized(limit);
  }
  return command;
}
