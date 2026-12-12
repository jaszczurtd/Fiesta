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

#include "ecuContext.h"
#include "ecuPersistence.h"
#include "rpm.h"

static hal_status_t vp37AdapterWriteCalibration(const void *user) {
  return VP37_saveCalibrationToKv((const VP37CalibrationReference *)user);
}

bool vp37AdapterCanServiceCore1(const VP37Pump *pump, uint32_t nowUs) {
  return (pump != NULL) &&
         (!VP37_isReady(pump) ||
          !VP37_controlDueWithin(pump, nowUs, CORE1_VP37_GUARD_US) ||
          (pump->controlStarted && VP37_controlDueWithin(pump, nowUs, 0U)));
}

static void vp37AdapterWriteQuantity(int32_t command) {
  if ((command != 0) && !ecuPersistenceControlActive()) {
    /* A calibration can energise the coil with the fuel valve closed. */
    ecuPersistenceSetControlActive(true);
  }
  (void)pwmWrite(JH_HW_NODE_VP37_PIN_QUANTITY_PWM, command);
}

static void vp37AdapterWriteTiming(int32_t command) {
  (void)pwmWrite(JH_HW_NODE_VP37_PIN_TIMING_PWM, command);
}

/* P7 of the expander drives Q10 and relay K1, which powers the pump's stop
 * valve: high opens the valve and lets the pump deliver fuel. */
static bool s_forcedHandover;

static bool vp37AdapterStopValveOpen(void) {
  return pcf8574_read(JH_HW_NODE_VP37_PIN_ENABLE_INDEX) &&
         RPM_drivePermitted() &&
         (!HAL_ATOMIC_LOAD(&s_forcedHandover, HAL_ATOMIC_ACQUIRE) ||
          !RPM_isEngineTurning());
}

/* Calibration may lift the actuator only while the pump physically delivers
 * no fuel: the stop valve output reads back low. A failed read proves
 * nothing, so it refuses as well; sensors.c reports the bus error. */
static bool vp37AdapterStopValveClosed(void) {
  bool open = true;
  const hal_status_t status =
      pcf8574_readLevel(JH_HW_NODE_VP37_PIN_ENABLE_INDEX, &open);
  if ((status == HAL_OK) && open) {
    derr("VP37 calibration refused: the stop valve reads back open");
  }
  return (status == HAL_OK) && !open;
}

static void vp37AdapterSwitchValve(bool open, const uint32_t *parkedEdges) {
  if (open) {
    ecuPersistenceSetControlActive(true);
    /* A preceding flash transaction or I2C access may have taken time. */
    open = RPM_drivePermitted() &&
           (parkedEdges == NULL || RPM_edgeSequence() == *parkedEdges);
  }
  pcf8574_write(JH_HW_NODE_VP37_PIN_ENABLE_INDEX, open);
  if (!open) {
    /* A failed read leaves the flash reservation in force. */
    ecuPersistenceSetControlActive(!vp37AdapterStopValveClosed());
  }
}

static void vp37AdapterSetStopValveOpen(bool open) {
  if (open && HAL_ATOMIC_LOAD(&s_forcedHandover, HAL_ATOMIC_ACQUIRE)) {
    /* A configurator RUN cuts fuel to stop the engine. A coasting shaft
     * must not pick up fuel again at the end of the sweeps. */
    const uint32_t edges = RPM_edgeSequence();
    vp37AdapterSwitchValve(!RPM_isEngineTurning(), &edges);
  } else {
    vp37AdapterSwitchValve(open, NULL);
  }
}

static hal_status_t
vp37AdapterSaveCalibration(const VP37CalibrationReference *ref) {
  /* Learning checked P7 immediately before this callback, after the
   * zero-command return window. Core 0 still owns the pump. */
  ecuPersistenceSetControlActive(false);
  return ecuPersistenceExecute(vp37AdapterWriteCalibration, ref);
}

static hal_status_t vp37AdapterAdjustometerTransfer(uint8_t reg, uint8_t *data,
                                                    size_t len) {
  return i2cReadRegisters(ADJUSTOMETER_I2C_ADDR, reg, data, len);
}

static const VP37Callbacks k_vp37AdapterCallbacks = {
    .writeQuantityPwm = vp37AdapterWriteQuantity,
    .writeTimingPwm = vp37AdapterWriteTiming,
    .setStopValveOpen = vp37AdapterSetStopValveOpen,
    .stopValveOpen = vp37AdapterStopValveOpen,
    .adjustometerTransfer = vp37AdapterAdjustometerTransfer,
    .driveAllowed = RPM_drivePermitted,
    .feedWatchdog = watchdog_feed,
    .activeTestName = testsActiveName,
    .cyclicDelayMs = testsCyclicDelayMs,
};

/* One reported fault on its way to a DTC. */
typedef struct {
  bool confirmed; /* the DTC is reported active */
} VP37AdapterFault;

/* The DTC of each supply fault bit VP37 publishes. */
typedef struct {
  uint8_t fault; /* VP37_SUPPLY_FAULT_* */
  uint8_t index; /* bit number of fault, for VP37Status::supplyFaultSinceMs */
  uint16_t code;
} VP37AdapterSupplyDtc;

static const VP37AdapterSupplyDtc k_vp37AdapterSupplyDtcs[] = {
    {VP37_SUPPLY_FAULT_LOCAL, 0U, DTC_SYSTEM_VOLTAGE_MALFUNCTION},
    {VP37_SUPPLY_FAULT_OVERVOLTAGE, 1U, DTC_SYSTEM_VOLTAGE_HIGH},
    {VP37_SUPPLY_FAULT_ADJUSTOMETER, 2U, DTC_ADJ_VOLTAGE_BAD},
};
JB_STATIC_ASSERT((VP37_SUPPLY_FAULT_LOCAL == (1U << 0)) &&
                     (VP37_SUPPLY_FAULT_OVERVOLTAGE == (1U << 1)) &&
                     (VP37_SUPPLY_FAULT_ADJUSTOMETER == (1U << 2)),
                 "supply DTC rows name each fault by its bit number");

/* What core 0 took from the published status; no other core touches it. */
typedef struct {
  uint32_t reads;     /* good Adjustometer frames already copied */
  bool fuelTempValid; /* F_FUEL_TEMP holds a measurement */
  bool overspeed;
  VP37AdapterFault fuelTemp; /* DTC_ADJ_FUEL_TEMP_BROKEN, per good frame */
  VP37AdapterFault supply[COUNTOF(k_vp37AdapterSupplyDtcs)]; /* per status */
} VP37AdapterPublished;

static VP37AdapterPublished s_vp37Published;

/**
 * @brief Raise or clear one DTC from one new sample of its fault.
 * @param fault What was reported so far; updated.
 * @param code DTC the fault raises.
 * @param present The sample reported the fault.
 * @param sinceMs Start of the present run of the fault, as the core that
 * evaluates every sample counted it [ms]; read only while @p present.
 * @param nowMs Current time [ms], taken after the status was read.
 * @param confirmMs How long the run must last [ms].
 * @note The run comes from the control core: this core sees only some of its
 * samples, so counting here would join separate short faults into one.
 * Samples that never arrive neither confirm nor clear the fault. A confirmed
 * fault is asserted again with every faulty sample, so it returns after a
 * diagnostic clear while the fault lasts.
 */
static void vp37AdapterTrackFault(VP37AdapterFault *fault, uint16_t code,
                                  bool present, uint32_t sinceMs,
                                  uint32_t nowMs, uint32_t confirmMs) {
  const uint32_t runMs = nowMs - sinceMs;
  // A start stamped a tick ahead of this core's clock reads as a fresh run.
  const bool confirmed =
      present && (runMs < (UINT32_MAX / 2U)) && (runMs >= confirmMs);
  if (confirmed || fault->confirmed) {
    dtcManagerSetActive(code, confirmed);
  }
  fault->confirmed = confirmed;
}

void vp37AdapterPublish(const VP37Pump *pump) {
  const bool overspeed = RPM_takeOverspeedReport();
  if (overspeed || s_vp37Published.overspeed) {
    dtcManagerSetActive(DTC_ENGINE_OVERSPEED, overspeed);
  }
  s_vp37Published.overspeed = overspeed;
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
                          status.fuelTempFault, status.fuelTempFaultSinceMs,
                          nowMs, ECU_FUEL_TEMP_FAULT_CONFIRM_MS);
    fuelTempChanged = true;
  }
  /* A stopped pump compares nothing: its last supply faults stay published
   * but neither confirm nor clear a code. */
  if (status.initialized) {
    for (size_t i = 0U; i < COUNTOF(k_vp37AdapterSupplyDtcs); i++) {
      const VP37AdapterSupplyDtc *const dtc = &k_vp37AdapterSupplyDtcs[i];
      vp37AdapterTrackFault(&s_vp37Published.supply[i], dtc->code,
                            (status.supplyFaults & dtc->fault) != 0U,
                            status.supplyFaultSinceMs[dtc->index], nowMs,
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

/* Core 0 requests an idle pump for a synchronous configurator write. Core 1
 * acknowledges between steps and stays off the pump until core 0 releases it.
 */
enum { PARK_IDLE, PARK_REQUESTED, PARK_GRANTED, PARK_BUSY };
static uint32_t s_parkState;
#define VP37_PARK_WAIT_US 20000U

/* Core 0 only. */
typedef struct {
  VP37AdapterCalInfo info;
  uint32_t lastAttemptMs;
  uint8_t retriesUsed; /* counted repeats of the current run */
  bool retryPending;   /* core 0 holds the pump and repeats the attempt */
  bool releasing;      /* waiting for core 1 to hand the pump back */
  bool cancelPending;  /* a stop arrived while waiting for it */
  bool forced;         /* the current run ignores the stored reference */
  bool supplyWait;     /* the repeat waits for the ECU supply */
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
      .calibrationPermitted = vp37AdapterStopValveClosed,
      .closesStopValve = true,
  };
  static const VP37CalibrationStorage forcedStorage = {
      .load = vp37AdapterLoadNothing,
      .save = vp37AdapterSaveCalibration,
      .calibrationPermitted = vp37AdapterStopValveClosed,
      .closesStopValve = true,
  };
  VP37InitStatus status = VP37_INIT_OUTPUT_UNAVAILABLE;
  /* The services go in before the outputs are checked: a pump the outputs
   * keep stopped still reads the Adjustometer, which keeps its host and the
   * fuel temperature. A pump started before keeps its services. */
  (void)VP37_setCallbacks(pump, &k_vp37AdapterCallbacks);
  const bool outputs = pwmChannelReady(JH_HW_NODE_VP37_PIN_QUANTITY_PWM) &&
                       pwmChannelReady(JH_HW_NODE_VP37_PIN_TIMING_PWM);
  dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, !outputs);
  if (!RPM_irqReady()) {
    VP37_stop(pump);
    dtcManagerSetActive(DTC_RPM_IRQ_INIT_FAIL, true);
  } else if (!outputs) {
    derr("VP37 drive outputs are not initialized");
  } else {
    HAL_ATOMIC_STORE(&s_forcedHandover, forced, HAL_ATOMIC_RELEASE);
    status = vp37AdapterInit(pump, forced ? &forcedStorage : &storage);
    HAL_ATOMIC_STORE(&s_forcedHandover, false, HAL_ATOMIC_RELEASE);
  }
  vp37AdapterPublish(pump);
  return status;
}

/** @brief Keep what the configurator reports and give the pump to core 1. */
static void vp37AdapterHandOver(const VP37Pump *pump) {
  VP37AdapterCalInfo *const info = &s_vp37Startup.info;
  const VP37Feedback *const feedback = &pump->feedback;
  info->source =
      VP37_isReady(pump) ? feedback->calibrationSource : VP37_CAL_SOURCE_NONE;
  // The installed stroke on the sensor scale it was measured on.
  info->min = feedback->calibratedMin;
  info->middle = feedback->calibratedMin +
                 ((feedback->calibratedMax - feedback->calibratedMin) / 2);
  info->max = feedback->calibratedMax;
  info->restHz = feedback->referenceRestHz;
  info->topHz = feedback->referenceTopHz;
  info->ftDeciC = feedback->referenceFtDeciC;
  s_vp37Startup.retryPending = false;
  s_vp37Startup.supplyWait = false;
  s_vp37Startup.forced = false;
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE1, HAL_ATOMIC_RELEASE);
}

/**
 * @brief Whether an attempt that ended with @p status is repeated.
 * @note An attempt that ends with the ECU supply out of the calibration range
 * says nothing about the pump: an ECU started from USB alone, or a rail that
 * sagged. It costs no repeat, and the next attempt waits for the supply.
 */
static bool vp37AdapterRepeat(VP37InitStatus status) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  const bool failed = (status == VP37_INIT_CALIBRATION_INTERRUPTED) ||
                      (status == VP37_INIT_CALIBRATION_FAILED);
  bool repeat = false;
  if (failed && !VP37_calibrationSupplyValid()) {
    derr("VP37 calibration %s at %.1f V: waits for the ECU supply",
         VP37_initStatusName(status), (double)getSystemSupplyVoltage());
    startup->supplyWait = true;
    repeat = true;
  } else if (failed && (startup->retriesUsed < ECU_VP37_START_RETRIES)) {
    startup->retriesUsed++;
    derr("VP37 calibration %s: repeat %u of %u", VP37_initStatusName(status),
         (unsigned)startup->retriesUsed, (unsigned)ECU_VP37_START_RETRIES);
    repeat = true;
  } else {
    /* Run over: started, or stopped for good. */
  }
  return repeat;
}

/**
 * @brief Say on the console that the engine turns during @p what.
 * @return Whether it turns.
 * @note Engine rotation does not stop a calibration: the closed stop valve
 * keeps the fuel off, so the engine turns only by cranking or towing.
 */
static bool vp37AdapterWarnTurning(const char *what) {
  const bool turning = RPM_isEngineTurning();
  if (turning) {
    derr("VP37 warning: the engine turns during %s", what);
  }
  return turning;
}

/** @brief One calibration attempt on core 0 and what follows it. */
static VP37InitStatus vp37AdapterAttempt(VP37Pump *pump) {
  VP37AdapterStartup *const startup = &s_vp37Startup;
  const bool warned = vp37AdapterWarnTurning("the pump calibration");
  const VP37InitStatus status = vp37AdapterStart(pump, startup->forced);
  if (!warned) {
    (void)vp37AdapterWarnTurning("the pump calibration");
  }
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
  startup->supplyWait = false;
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
  if (!startup->retryPending) {
    return;
  }
  if (startup->supplyWait) {
    if (!VP37_calibrationSupplyValid()) {
      VP37_monitorAdjustometer(pump);
      return;
    }
    /* The repeat follows a full pause after the supply returned. */
    startup->supplyWait = false;
    startup->lastAttemptMs = hal_millis();
    deb("VP37 ECU supply %.1f V: the calibration repeats",
        (double)getSystemSupplyVoltage());
  }
  const bool waitForStop =
      startup->forced && (startup->retriesUsed != 0U) && RPM_isEngineTurning();
  if (!waitForStop && hal_elapsed_u32(hal_millis(), startup->lastAttemptMs,
                                      ECU_VP37_START_RETRY_MS)) {
    (void)vp37AdapterAttempt(pump);
  } else {
    /* Core 0 holds the pump between the attempts, so it keeps reading the
     * Adjustometer. */
    VP37_monitorAdjustometer(pump);
  }
}

bool vp37AdapterControlOwnsPump(VP37Pump *pump) {
  if (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) !=
      VP37_ADAPTER_OWNER_CORE1) {
    return false;
  }
  if (!HAL_ATOMIC_LOAD(&s_vp37ReleaseRequested, HAL_ATOMIC_ACQUIRE)) {
    uint32_t park = HAL_ATOMIC_LOAD(&s_parkState, HAL_ATOMIC_ACQUIRE);
    if (park == PARK_REQUESTED) {
      const bool resting =
          !VP37_isReady(pump) ||
          (pump->demand.atRest && pump->demand.requestedPercent <= 0.0f &&
           pump->output.lastPWMval == 0);
      const bool canPark =
          resting && !testsDrivingDemand() && !RPM_isEngineTurning();
      const uint32_t answer = canPark ? PARK_GRANTED : PARK_BUSY;
      if (HAL_ATOMIC_COMPARE_EXCHANGE(&s_parkState, &park, answer,
                                      HAL_ATOMIC_ACQ_REL, HAL_ATOMIC_ACQUIRE)) {
        park = answer;
      }
    }
    if (park == PARK_GRANTED) {
      return false;
    }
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
  if (startup->releasing || startup->retryPending ||
      (HAL_ATOMIC_LOAD(&s_vp37Owner, HAL_ATOMIC_ACQUIRE) !=
       VP37_ADAPTER_OWNER_CORE1) ||
      testsRunning()) {
    return HAL_EBUSY;
  }
  vp37AdapterBeginRun(true);
  startup->releasing = true;
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, true, HAL_ATOMIC_RELEASE);
  /* Cut the fuel as soon as the command is accepted. Core 1 then zeros PWM
   * before handing over. Calibration checks P7 before every active sweep. */
  pcf8574_write(JH_HW_NODE_VP37_PIN_ENABLE_INDEX, false);
  deb("VP37 forced calibration requested");
  return HAL_OK;
}

static hal_status_t vp37AdapterDeleteCalibration(const void *user) {
  (void)user;
  return VP37_clearCalibrationFromKv();
}

hal_status_t vp37AdapterWhileParked(ecu_persistence_operation_fn operation,
                                    const void *user) {
  if (operation == NULL) {
    return HAL_EINVAL;
  }
  const uint32_t parkedEdges = RPM_edgeSequence();
  if (s_vp37Startup.releasing || s_vp37Startup.retryPending ||
      testsDrivingDemand() || RPM_isEngineTurning()) {
    return HAL_EBUSY;
  }
  if (!ecuPersistenceControlActive()) {
    return operation(user);
  }
  if (!vp37AdapterControllerReady()) {
    return HAL_EBUSY;
  }
  HAL_ATOMIC_STORE(&s_parkState, PARK_REQUESTED, HAL_ATOMIC_RELEASE);
  const uint32_t start = hal_micros();
  while (HAL_ATOMIC_LOAD(&s_parkState, HAL_ATOMIC_ACQUIRE) == PARK_REQUESTED &&
         !hal_elapsed_u32(hal_micros(), start, VP37_PARK_WAIT_US)) {
    hal_delay_us(50U);
  }
  hal_status_t status = HAL_EBUSY;
  if (HAL_ATOMIC_LOAD(&s_parkState, HAL_ATOMIC_ACQUIRE) == PARK_GRANTED &&
      !RPM_isEngineTurning()) {
    VP37Pump *const pump = &getECUContext()->injectionPump;
    const bool resume = VP37_isReady(pump);
    const uint32_t baselineHz = pump->adjustometer.last.baselineHz;
    bool reopened = false;
    vp37AdapterSetStopValveOpen(false);
    if (ecuPersistenceWritesAllowed() && RPM_edgeSequence() == parkedEdges) {
      status = operation(user);
      if (resume && (status != HAL_EBUSY) &&
          RPM_edgeSequence() == parkedEdges &&
          VP37_checkDriveHandover(pump, baselineHz)) {
        vp37AdapterSwitchValve(true, &parkedEdges);
        reopened =
            vp37AdapterStopValveOpen() && RPM_edgeSequence() == parkedEdges;
      }
    }
    if (resume && !reopened) {
      VP37_stop(pump);
      VP37_process(pump);
    }
  }
  HAL_ATOMIC_STORE(&s_parkState, PARK_IDLE, HAL_ATOMIC_RELEASE);
  return status;
}

typedef struct {
  ecu_persistence_operation_fn operation;
  const void *user;
} VP37ParkedWrite;

static hal_status_t vp37AdapterWriteParked(const void *user) {
  const VP37ParkedWrite *const write = (const VP37ParkedWrite *)user;
  return ecuPersistenceExecute(write->operation, write->user);
}

hal_status_t vp37AdapterExecuteParked(ecu_persistence_operation_fn operation,
                                      const void *user) {
  if (operation == NULL) {
    return HAL_EINVAL;
  }
  const VP37ParkedWrite write = {.operation = operation, .user = user};
  return vp37AdapterWhileParked(vp37AdapterWriteParked, &write);
}

hal_status_t vp37AdapterClearCalibration(void) {
  const hal_status_t status =
      vp37AdapterExecuteParked(vp37AdapterDeleteCalibration, NULL);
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
  HAL_ATOMIC_STORE(&s_parkState, PARK_IDLE, HAL_ATOMIC_RELAXED);
  ecuPersistenceSetControlActive(false);
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE0, HAL_ATOMIC_RELEASE);
}

void vp37AdapterGiveToControlForTest(void) {
  (void)memset(&s_vp37Startup, 0, sizeof(s_vp37Startup));
  HAL_ATOMIC_STORE(&s_parkState, PARK_IDLE, HAL_ATOMIC_RELAXED);
  ecuPersistenceSetControlActive(false);
  HAL_ATOMIC_STORE(&s_vp37ReleaseRequested, false, HAL_ATOMIC_RELAXED);
  HAL_ATOMIC_STORE(&s_vp37Owner, VP37_ADAPTER_OWNER_CORE1, HAL_ATOMIC_RELEASE);
}
#endif
