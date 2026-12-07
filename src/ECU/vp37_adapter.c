// The ECU side of the VP37 module: board services, start-up and the global
// values taken from the published status. The pump itself knows nothing of the
// PCF8574, the DTC store or the ECU's global values.

#include "vp37_adapter.h"

#include "config.h"
#include "dtcManager.h"
#include "hardwareConfig.h"
#include "sensors.h"
#include "tests.h"

#include <string.h>
#include <utils/multicoreWatchdog.h>

#include "ecuPersistence.h"
#include "rpm.h"

static hal_status_t vp37AdapterWriteCalibration(const void *user) {
  return RPM_calibrationAllowed()
             ? VP37_saveCalibrationToKv((const VP37CalibrationReference *)user)
             : HAL_ESTATE;
}

static hal_status_t
vp37AdapterSaveCalibration(const VP37CalibrationReference *ref) {
  return ecuPersistenceExecute(vp37AdapterWriteCalibration, ref);
}

bool vp37AdapterCanServiceCore1(const VP37Pump *pump, uint32_t nowUs) {
  return (pump != NULL) &&
         (!VP37_isReady(pump) ||
          !VP37_controlDueWithin(pump, nowUs, CORE1_VP37_GUARD_US) ||
          (pump->controlStarted && VP37_controlDueWithin(pump, nowUs, 0U)));
}

static void vp37AdapterWriteQuantity(int32_t command) {
  (void)pwmWrite(JH_HW_NODE_VP37_PIN_QUANTITY_PWM, command);
}

static void vp37AdapterWriteTiming(int32_t command) {
  (void)pwmWrite(JH_HW_NODE_VP37_PIN_TIMING_PWM, command);
}

static void vp37AdapterSetEnabled(bool enabled) {
  pcf8574_write(JH_HW_NODE_VP37_PIN_ENABLE_INDEX, enabled);
}

static bool vp37AdapterEnabled(void) {
  return pcf8574_read(JH_HW_NODE_VP37_PIN_ENABLE_INDEX);
}

static hal_status_t vp37AdapterAdjustometerTransfer(uint8_t reg, uint8_t *data,
                                                    size_t len) {
  return i2cReadRegisters(ADJUSTOMETER_I2C_ADDR, reg, data, len);
}

static bool vp37AdapterDriveAllowed(void) {
  return (int32_t)getGlobalValue(F_RPM) <= RPM_MAX_EVER;
}

static const VP37Callbacks k_vp37AdapterCallbacks = {
    .writeQuantityPwm = vp37AdapterWriteQuantity,
    .writeTimingPwm = vp37AdapterWriteTiming,
    .setDriveEnabled = vp37AdapterSetEnabled,
    .driveEnabled = vp37AdapterEnabled,
    .adjustometerTransfer = vp37AdapterAdjustometerTransfer,
    .driveAllowed = vp37AdapterDriveAllowed,
    .feedWatchdog = watchdog_feed,
    .activeTestName = testsActiveName,
    .cyclicDelayMs = testsCyclicDelayMs,
};

/* One reported fault on its way to a DTC. */
typedef struct {
  uint32_t sinceMs; /* first sample of the current fault run */
  bool run;         /* every sample since sinceMs had the fault */
  bool confirmed;   /* the DTC is reported active */
} VP37AdapterFault;

/* The DTC of each supply fault bit VP37 publishes. */
typedef struct {
  uint8_t fault; /* VP37_SUPPLY_FAULT_* */
  uint16_t code;
} VP37AdapterSupplyDtc;

static const VP37AdapterSupplyDtc k_vp37AdapterSupplyDtcs[] = {
    {VP37_SUPPLY_FAULT_LOCAL, DTC_SYSTEM_VOLTAGE_MALFUNCTION},
    {VP37_SUPPLY_FAULT_OVERVOLTAGE, DTC_SYSTEM_VOLTAGE_HIGH},
    {VP37_SUPPLY_FAULT_ADJUSTOMETER, DTC_ADJ_VOLTAGE_BAD},
};

/* What core 0 took from the published status; no other core touches it. */
typedef struct {
  uint32_t reads;            /* good Adjustometer frames already copied */
  bool fuelTempValid;        /* F_FUEL_TEMP holds a measurement */
  VP37AdapterFault fuelTemp; /* DTC_ADJ_FUEL_TEMP_BROKEN, per good frame */
  VP37AdapterFault supply[COUNTOF(k_vp37AdapterSupplyDtcs)]; /* per status */
} VP37AdapterPublished;

static VP37AdapterPublished s_vp37Published;

/**
 * @brief Raise or clear one DTC from one new sample of its fault.
 * @param fault Run of the fault so far; updated.
 * @param code DTC the fault raises.
 * @param present The sample reported the fault.
 * @param nowMs Current time [ms].
 * @param confirmMs How long every sample must report the fault [ms].
 * @note Samples that never arrive neither confirm nor clear the fault. A
 * confirmed fault is asserted again with every faulty sample, so it returns
 * after a diagnostic clear while the fault lasts.
 */
static void vp37AdapterTrackFault(VP37AdapterFault *fault, uint16_t code,
                                  bool present, uint32_t nowMs,
                                  uint32_t confirmMs) {
  if (present && !fault->run) {
    fault->sinceMs = nowMs;
  }
  fault->run = present;
  const bool confirmed =
      present && hal_elapsed_u32(nowMs, fault->sinceMs, confirmMs);
  if (confirmed || fault->confirmed) {
    dtcManagerSetActive(code, confirmed);
  }
  fault->confirmed = confirmed;
}

void vp37AdapterPublish(const VP37Pump *pump) {
  VP37Status status;
  if (VP37_readStatus(pump, &status) != HAL_OK) {
    return;
  }
  const uint32_t nowMs = hal_millis();
  /* A lost link invalidates the fuel temperature at once, without a frame. */
  bool fuelTempChanged = status.fuelTempValid != s_vp37Published.fuelTempValid;
  if (status.readCount != s_vp37Published.reads) {
    s_vp37Published.reads = status.readCount;
    vp37AdapterTrackFault(&s_vp37Published.fuelTemp, DTC_ADJ_FUEL_TEMP_BROKEN,
                          status.fuelTempFault, nowMs,
                          ECU_FUEL_TEMP_FAULT_CONFIRM_MS);
    setGlobalValue(F_VOLTS, status.supplyVolts);
    fuelTempChanged = true;
  }
  /* A stopped pump compares nothing: its last supply faults stay published
   * but neither confirm nor clear a code. */
  if (status.initialized) {
    for (size_t i = 0U; i < COUNTOF(k_vp37AdapterSupplyDtcs); i++) {
      const VP37AdapterSupplyDtc *const dtc = &k_vp37AdapterSupplyDtcs[i];
      vp37AdapterTrackFault(&s_vp37Published.supply[i], dtc->code,
                            (status.supplyFaults & dtc->fault) != 0U, nowMs,
                            ECU_SUPPLY_FAULT_CONFIRM_MS);
    }
  }
  if (fuelTempChanged) {
    s_vp37Published.fuelTempValid = status.fuelTempValid;
    setGlobalValue(F_FUEL_TEMP, status.fuelTempValid ? status.fuelTempC : 0.0f);
  }
}

bool isFuelTempValid(void) { return s_vp37Published.fuelTempValid; }

const VP37Callbacks *vp37AdapterCallbacks(void) {
  return &k_vp37AdapterCallbacks;
}

/* ── Start-up calibration and the owner of the pump ───────────────────── */

/* Core 0 runs every calibration attempt, because the reference is stored from
 * there; core 1 controls the pump between them. Core 0 hands the pump over by
 * writing CORE1; core 1 hands it back by writing CORE0, and only when core 0
 * asked for it. */
#define VP37_ADAPTER_OWNER_CORE0 0U
#define VP37_ADAPTER_OWNER_CORE1 1U
static uint32_t s_vp37Owner = VP37_ADAPTER_OWNER_CORE0;
/* Core 0 asks core 1 to stop the pump and hand it back. */
static bool s_vp37ReleaseRequested;

/* Core 0 only. */
typedef struct {
  VP37AdapterCalInfo info;
  uint32_t lastAttemptMs;
  uint8_t retriesUsed; /* counted repeats of the current run */
  bool retryPending;   /* core 0 holds the pump and repeats the attempt */
  bool releasing;      /* waiting for core 1 to hand the pump back */
  bool cancelPending;  /* a stop arrived while waiting for it */
  bool forced;         /* the current run ignores the stored reference */
} VP37AdapterStartup;

static VP37AdapterStartup s_vp37Startup;

#ifdef UNIT_TEST
static VP37AdapterInitFn s_vp37InitForTest;

void vp37AdapterSetInitForTest(VP37AdapterInitFn init) {
  s_vp37InitForTest = init;
}
#endif

static VP37InitStatus vp37AdapterInit(VP37Pump *pump,
                                      const VP37CalibrationStorage *storage) {
#ifdef UNIT_TEST
  if (s_vp37InitForTest != NULL) {
    return s_vp37InitForTest(pump, storage);
  }
#endif
  return VP37_initWithCalibration(pump, storage);
}

/* A forced calibration learns the axis again: the record is not offered. */
static hal_status_t
vp37AdapterLoadNothing(VP37CalibrationReference *reference) {
  (void)reference;
  return HAL_ENOENT;
}

static VP37InitStatus vp37AdapterStart(VP37Pump *pump, bool forced) {
  static const VP37CalibrationStorage storage = {
      .load = VP37_loadCalibrationFromKv,
      .save = vp37AdapterSaveCalibration,
      .allowed = RPM_calibrationAllowed,
  };
  static const VP37CalibrationStorage forcedStorage = {
      .load = vp37AdapterLoadNothing,
      .save = vp37AdapterSaveCalibration,
      .allowed = RPM_calibrationAllowed,
  };
  VP37InitStatus status = VP37_INIT_OUTPUT_UNAVAILABLE;
  const bool outputs = pwmChannelReady(JH_HW_NODE_VP37_PIN_QUANTITY_PWM) &&
                       pwmChannelReady(JH_HW_NODE_VP37_PIN_TIMING_PWM);
  dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, !outputs);
  if (!outputs) {
    derr("VP37 drive outputs are not initialized");
  } else {
    /* A pump started before keeps its services; the init reports the rest. */
    (void)VP37_setCallbacks(pump, &k_vp37AdapterCallbacks);
    status = vp37AdapterInit(pump, forced ? &forcedStorage : &storage);
    vp37AdapterPublish(pump);
  }
  return status;
}

/** @brief Keep what the configurator reports and give the pump to core 1. */
static void vp37AdapterHandOver(const VP37Pump *pump) {
  VP37AdapterCalInfo *const info = &s_vp37Startup.info;
  const VP37Feedback *const feedback = &pump->feedback;
  info->source =
      VP37_isReady(pump) ? feedback->calibrationSource : VP37_CAL_SOURCE_NONE;
  info->min = feedback->adjustMin;
  info->middle = feedback->adjustMiddle;
  info->max = feedback->adjustMax;
  info->restHz = feedback->referenceRestHz;
  info->topHz = feedback->referenceTopHz;
  info->ftDeciC = feedback->referenceFtDeciC;
  s_vp37Startup.retryPending = false;
  s_vp37Startup.forced = false;
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE1, HAL_ATOMIC_RELEASE);
}

/** @brief Whether an attempt that ended with @p status is repeated. */
static bool vp37AdapterRepeat(VP37InitStatus status) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  bool repeat = false;
  if ((status == VP37_INIT_CALIBRATION_INTERRUPTED) &&
      !RPM_calibrationAllowed()) {
    /* The engine-speed interlock stopped it: free, the engine is turning. */
    deb("VP37 calibration interrupted by engine speed; it repeats once the "
        "engine is still");
    repeat = true;
  } else if (((status == VP37_INIT_CALIBRATION_INTERRUPTED) ||
              (status == VP37_INIT_CALIBRATION_FAILED)) &&
             (startup->retriesUsed < ECU_VP37_START_RETRIES)) {
    startup->retriesUsed++;
    derr("VP37 calibration %s: repeat %u of %u", VP37_initStatusName(status),
         (unsigned)startup->retriesUsed, (unsigned)ECU_VP37_START_RETRIES);
    repeat = true;
  } else {
    /* Run over: started, or stopped for good. */
  }
  return repeat;
}

/** @brief One calibration attempt on core 0 and what follows it. */
static VP37InitStatus vp37AdapterAttempt(VP37Pump *pump) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  const VP37InitStatus status = vp37AdapterStart(pump, startup->forced);
  startup->lastAttemptMs = hal_millis();
  /* An attempt may have saved a reference, even one that failed after it. */
  startup->info.stored = VP37_hasCalibrationInKv();
  startup->info.attempted = true;
  startup->info.result = status;
  if (startup->info.attempts < UINT8_MAX) {
    startup->info.attempts++;
  }
  startup->retryPending = vp37AdapterRepeat(status);
  if (!startup->retryPending) {
    if ((status != VP37_INIT_OK) && (status != VP37_INIT_ALREADY_INITIALIZED)) {
      derr("VP37 start %s: the pump stays stopped until a forced calibration "
           "or the next start",
           VP37_initStatusName(status));
    }
    vp37AdapterHandOver(pump);
  }
  return status;
}

static void vp37AdapterBeginRun(bool forced) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  startup->forced = forced;
  startup->retriesUsed = 0U;
  startup->cancelPending = false;
  startup->info.attempts = 0U;
}

VP37InitStatus vp37AdapterStartupBegin(VP37Pump *pump) {
  vp37AdapterBeginRun(false);
  return vp37AdapterAttempt(pump);
}

void vp37AdapterService(VP37Pump *pump) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  if (startup->releasing) {
    if (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) !=
        VP37_ADAPTER_OWNER_CORE0) {
      return;
    }
    startup->releasing = false;
    if (startup->cancelPending) {
      startup->cancelPending = false;
      vp37AdapterHandOver(pump);
      return;
    }
    /* The first attempt of a forced run is due at once. */
    startup->retryPending = true;
    startup->lastAttemptMs = hal_millis() - ECU_VP37_START_RETRY_MS;
  }
  if (startup->retryPending && RPM_calibrationAllowed() &&
      hal_elapsed_u32(hal_millis(), startup->lastAttemptMs,
                      ECU_VP37_START_RETRY_MS)) {
    (void)vp37AdapterAttempt(pump);
  }
}

bool vp37AdapterControlOwnsPump(VP37Pump *pump) {
  if (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) !=
      VP37_ADAPTER_OWNER_CORE1) {
    return false;
  }
  if (!HAL_ATOMIC_LOAD(&s_vp37ReleaseRequested, HAL_ATOMIC_ACQUIRE)) {
    return true;
  }
  /* A test keeps no demand on a pump core 0 recalibrates. */
  (void)stopTests();
  VP37_stop(pump);
  /* Publish the stop and complete a running trace before letting go. */
  VP37_process(pump);
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE0, HAL_ATOMIC_RELEASE);
  return false;
}

bool vp37AdapterControllerReady(void) {
  return (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) ==
          VP37_ADAPTER_OWNER_CORE1) &&
         !HAL_ATOMIC_LOAD(&s_vp37ReleaseRequested, HAL_ATOMIC_ACQUIRE);
}

hal_status_t vp37AdapterCancelStartup(VP37Pump *pump) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  hal_status_t status = HAL_ESTATE;
  if (startup->releasing) {
    startup->cancelPending = true;
    status = HAL_OK;
  } else if (startup->retryPending) {
    vp37AdapterHandOver(pump);
    status = HAL_OK;
  } else {
    /* Core 1 controls the pump and stops it itself. */
  }
  if (status == HAL_OK) {
    deb("VP37 calibration cancelled: the pump stays stopped");
  }
  return status;
}

hal_status_t vp37AdapterRequestCalibration(void) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  if (!RPM_calibrationAllowed()) {
    return HAL_EPERM;
  }
  if (startup->releasing || startup->retryPending ||
      (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) !=
       VP37_ADAPTER_OWNER_CORE1) ||
      testsRunning()) {
    return HAL_EBUSY;
  }
  vp37AdapterBeginRun(true);
  startup->releasing = true;
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, true, HAL_ATOMIC_RELEASE);
  deb("VP37 forced calibration requested");
  return HAL_OK;
}

static hal_status_t vp37AdapterDeleteCalibration(const void *user) {
  (void)user;
  return VP37_clearCalibrationFromKv();
}

hal_status_t vp37AdapterClearCalibration(void) {
  if (!RPM_calibrationAllowed()) {
    return HAL_EPERM;
  }
  const hal_status_t status =
      ecuPersistenceExecute(vp37AdapterDeleteCalibration, NULL);
  s_vp37Startup.info.stored = VP37_hasCalibrationInKv();
  return status;
}

void vp37AdapterReadCalibration(const VP37Pump *pump, VP37AdapterCalInfo *out) {
  *out = s_vp37Startup.info;
  VP37Status status;
  if (s_vp37Startup.releasing || s_vp37Startup.retryPending ||
      (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) !=
       VP37_ADAPTER_OWNER_CORE1)) {
    out->state = VP37_ADAPTER_CAL_CALIBRATING;
  } else if ((VP37_readStatus(pump, &status) == HAL_OK) && status.initialized) {
    out->state = VP37_ADAPTER_CAL_READY;
  } else {
    out->state = VP37_ADAPTER_CAL_STOPPED;
  }
}

#ifdef UNIT_TEST
void vp37AdapterResetForTest(void) {
  (void)memset(&s_vp37Published, 0, sizeof(s_vp37Published));
  (void)memset(&s_vp37Startup, 0, sizeof(s_vp37Startup));
  s_vp37InitForTest = NULL;
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE0, HAL_ATOMIC_RELEASE);
}

void vp37AdapterGiveToControlForTest(void) {
  (void)memset(&s_vp37Startup, 0, sizeof(s_vp37Startup));
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE1, HAL_ATOMIC_RELEASE);
}
#endif
