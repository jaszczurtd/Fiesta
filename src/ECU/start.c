
#include "start.h"

#include "../common/scDefinitions/sc_fiesta_module_tokens.h"
#include "../common/vp37/vp37_current.h"
#include "ecuContext.h"
#include "ecuPersistence.h"
#include "obd-2.h"
#include "rtcTime.h"
#include "vp37_adapter.h"
#include <hal/core/hal_app.h>
#include <hal/core/hal_target.h>
#include <hal/system/hal_system.h>
#include <hal/time/jh_calendar.h>
#include <hal/timers/hal_soft_timer.h>
#include <hal/usb/hal_usb.h>
#include <utils/multicoreWatchdog.h>
#include <utils/tools_common_defs.h>

//-----------------------------------------------------------------------------
// Central ECU context - single owner of all module instances
//-----------------------------------------------------------------------------

static ecu_context_t s_ctx;

/**
 * @brief Return the single ECU context instance shared by both cores.
 * @return Pointer to the global ECU context.
 */
ecu_context_t *getECUContext(void) { return &s_ctx; }

//-----------------------------------------------------------------------------

typedef struct {
  hal_soft_timer_t timerEverySecondHandle;
  hal_soft_timer_t timerMediumHandle;
  hal_soft_timer_t timerThrottleHandle;
  hal_soft_timer_t timerDebugHandle;
  hal_soft_timer_t timerCANLoopHandle;
  hal_soft_timer_t timerCANCheckHandle;
  int *wValuesPtr;
  int wSizeVal;
  bool alertBlinkState;
  hal_status_t core1InitStatus;
  bool core1InitErrorReported;
  bool resetReasonReported;
  uint32_t rebootUtcVal; // trusted UTC before a watchdog reboot, 0 = unknown
  uint32_t highValuesPhaseMs;
  uint32_t canStatusPhaseMs;
#if ECU_FUNCTIONAL_TESTS_ENABLED
  uint32_t vp37DebugLastMs;
  uint32_t vp37CurrentLastMs;
  uint32_t vp37CurrentLastSequence;
#endif
} start_runtime_state_t;

typedef struct {
  int statusVariable0Val;
  int statusVariable1Val;
  uint32_t lastUtcVal; // trusted RTC time (UTC) of the last second, 0 = unknown
} start_persistent_state_t;

#if defined(VP37) && ECU_FUNCTIONAL_TESTS_ENABLED
/* Core 0 reporting buffers of the bench telemetry. Both pump reporters run
 * one after another on core 0, so they share one snapshot. Kept off the 4 KiB
 * core-0 stack: the 1 KiB snapshot, the trace samples and the CFG print with
 * its ~70 arguments exhausted it once the USB IRQ nested on top (rev98,
 * 2026-09-25). */
static VP37Snapshot s_vp37Snapshot;
static union {
  VP37TraceSample trace[4];
  struct {
    VP37MetricSample sample;
    char line[480];
  } metric;
} s_vp37ConsoleSamples;
/* Longest wait of a reporter for the end of a control step: two 5 ms periods,
 * after which a stopped pump is reported as it is. */
#define START_VP37_REPORT_WAIT_US 10000U
/* Limit formatting per pass so console input, CAN and C guards get serviced
 * even when the producer records every millisecond. TX enqueue never waits. */
#define START_VP37_STREAM_BUDGET_US 20000U
#endif

static start_runtime_state_t s_startRuntimeState = {
    .timerEverySecondHandle = NULL,
    .timerMediumHandle = NULL,
    .timerThrottleHandle = NULL,
    .timerDebugHandle = NULL,
    .timerCANLoopHandle = NULL,
    .timerCANCheckHandle = NULL,
    .wValuesPtr = NULL,
    .wSizeVal = 0,
    .alertBlinkState = false,
    .core1InitStatus = HAL_NONE,
    .core1InitErrorReported = false,
    .resetReasonReported = false,
    .rebootUtcVal = 0u};

NOINIT static start_persistent_state_t s_startPersistentState;
static hal_mutex_t turboStateMutex = NULL;
static uint8_t s_consoleTxBuffer[4096];
static uint32_t s_consoleReportedDrops;

/**
 * @brief Create shared module mutexes once during startup.
 */
static void start_initContextMutexes(void) {
  hal_critical_section_enter();
  if (turboStateMutex == NULL) {
    turboStateMutex = hal_mutex_create();
  }
  hal_critical_section_exit();
}

/**
 * @brief Persist and log a core-1 RPM initialization failure from core 0.
 * @note DTC persistence intentionally remains on core 0 so core 1 never writes
 *       flash while reporting its startup failure.
 */
static void start_reportCore1InitError(void) {
  const hal_status_t status =
      HAL_ATOMIC_LOAD(&s_startRuntimeState.core1InitStatus, HAL_ATOMIC_ACQUIRE);
  if (!hal_status_is_error(status) ||
      s_startRuntimeState.core1InitErrorReported) {
    return;
  }

  s_startRuntimeState.core1InitErrorReported = true;
  derr("Core 1 RPM initialization failed: %s (%d)",
       hal_status_to_string(status), (int)status);
  dtcManagerSetActive(DTC_RPM_IRQ_INIT_FAIL, true);
}

/**
 * @brief Stop feeding the watchdog and blink LED until reset occurs.
 * @param reason Human-readable reason logged before forcing reset.
 */
static void start_forceWatchdogReset(const char *reason) {
  derr("Forcing watchdog reset: %s", reason);
  bool ledOn = false;
  while (true) {
    ledOn = !ledOn;
    hal_gpio_write(JH_HW_NODE_BOARD_STATUS_LED_PIN_OUT, ledOn);
    size_t written = 0U;
    (void)hal_serial_buffered_poll(512U, &written);
    // Intentionally do not feed/update watchdog.
    hal_idle();
    hal_delay_ms(150);
  }
}

static const hal_soft_timer_table_entry_t startTimerInitTable[] = {
    {&s_startRuntimeState.timerThrottleHandle, readThrottleValues,
     THROTTLE_UPDATE_MS},
    {&s_startRuntimeState.timerEverySecondHandle, callAtEverySecond,
     (uint32_t)SECOND},
    {&s_startRuntimeState.timerMediumHandle, readMediumValues,
     (uint32_t)(SECOND / MEDIUM_TIME_ONE_SECOND_DIVIDER)},
    {&s_startRuntimeState.timerDebugHandle, updateValsForDebug,
     (uint32_t)DEBUG_UPDATE},
    {&s_startRuntimeState.timerCANLoopHandle, canMainLoop,
     (uint32_t)CAN_MAIN_LOOP_READ_INTERVAL},
    {&s_startRuntimeState.timerCANCheckHandle, canCheckConnection,
     (uint32_t)CAN_CHECK_CONNECTION}};

/* Keep the I/O phase after a late poll, serving only the newest due slot. */
static bool start_periodicIOSlot(uint32_t nowMs, uint32_t *phaseMs,
                                 uint32_t intervalMs) {
  if (!hal_elapsed_u32(nowMs, *phaseMs, intervalMs)) {
    return false;
  }
  const uint32_t elapsed = nowMs - *phaseMs;
  *phaseMs += (elapsed / intervalMs) * intervalMs;
  return true;
}

static void start_resetFastIOCadence(void) {
  const uint32_t nowMs = hal_millis();
  s_startRuntimeState.highValuesPhaseMs = nowMs;
  s_startRuntimeState.canStatusPhaseMs = nowMs;
}

static void start_tickFastIO(void) {
  const uint32_t nowMs = hal_millis();
  if (start_periodicIOSlot(
          nowMs, &s_startRuntimeState.highValuesPhaseMs,
          (uint32_t)(SECOND / FREQUENT_TIME_ONE_SECOND_DIVIDER))) {
    readHighValues();
  }
  if (start_periodicIOSlot(nowMs, &s_startRuntimeState.canStatusPhaseMs,
                           (uint32_t)CAN_UPDATE_RECIPIENTS)) {
    CAN_updaterecipients_01();
  }
}

/**
 * @brief Configure the shared soft-timer table used by core 0.
 */
void setupTimers(void) {
  hal_soft_timer_setup_table(startTimerInitTable, COUNTOF(startTimerInitTable),
                             watchdog_feed, CORE_OPERATION_DELAY);
  start_resetFastIOCadence();
}

/**
 * @brief Store watchdog snapshot data received after an automatic reboot.
 * @param values Pointer to watchdog snapshot values.
 * @param size Number of snapshot elements available at @p values.
 */
void executeByWatchdog(int *values, int size) {
  s_startRuntimeState.wValuesPtr = values;
  s_startRuntimeState.wSizeVal = size;
}

/**
 * @brief Report the snapshot left by a watchdog reboot, then clear it.
 * @note The snapshot stays latched until a USB host is attached. Output sent
 * while nobody listens is dropped by the CDC stack, and a reboot is exactly
 * the moment the host is still reconnecting.
 */
static void start_reportWatchdogSnapshot(void) {
  bool hostAttached = false;
  if ((s_startRuntimeState.wValuesPtr == NULL) ||
      (hal_usb_cdc_is_connected(&hostAttached) != HAL_OK) || !hostAttached) {
    return;
  }
  watchdog_feed();
  jh_calendar_datetime_t lastUtc;
  /* Only the years of 0x130 can be real; others come from damaged RAM. */
  if ((s_startRuntimeState.rebootUtcVal != 0u) &&
      (jh_calendar_epoch_to_datetime(s_startRuntimeState.rebootUtcVal,
                                     FIESTA_CAN_DATETIME_MAX_YEAR,
                                     &lastUtc) == HAL_OK) &&
      (lastUtc.year >= FIESTA_CAN_DATETIME_MIN_YEAR)) {
    derr("Watchdog reboot at %04u-%02u-%02u %02u:%02u:%02u UTC",
         (unsigned)lastUtc.year, (unsigned)lastUtc.month, (unsigned)lastUtc.day,
         (unsigned)lastUtc.hour, (unsigned)lastUtc.minute,
         (unsigned)lastUtc.second);
  } else {
    derr("Watchdog reboot, time of day unknown");
  }
  if (s_startRuntimeState.wSizeVal >= 4) {
    derr("Watchdog cores: core0 started:%d running:%d core1 started:%d "
         "running:%d",
         s_startRuntimeState.wValuesPtr[0], s_startRuntimeState.wValuesPtr[1],
         s_startRuntimeState.wValuesPtr[2], s_startRuntimeState.wValuesPtr[3]);
  } else {
    derr("Watchdog snapshot truncated: size=%d", s_startRuntimeState.wSizeVal);
  }
  derr("Watchdog build:%s sv0:%d sv1:%d", ecu_BuildDateTime,
       s_startPersistentState.statusVariable0Val,
       s_startPersistentState.statusVariable1Val);
  watchdog_feed();

  s_startRuntimeState.wSizeVal = 0;
  s_startRuntimeState.wValuesPtr = NULL;
}

/**
 * @brief Report the HAL reset reason and any retained fault record, once.
 * @note Waits for a USB host like the watchdog snapshot: the CDC stack drops
 * output while nobody listens, and a fault reboot is exactly such a moment.
 */
static void start_reportResetReason(void) {
  bool hostAttached = false;
  const bool pending = !s_startRuntimeState.resetReasonReported &&
                       (hal_usb_cdc_is_connected(&hostAttached) == HAL_OK) &&
                       hostAttached;
  if (pending) {
    s_startRuntimeState.resetReasonReported = true;
    const hal_reset_reason_t reason = hal_get_reset_reason();
    hal_fault_info_t fault = {.valid = false};
    const bool faulted = hal_get_last_fault(&fault);
    if (faulted || (reason == HAL_RESET_REASON_WATCHDOG) ||
        (reason == HAL_RESET_REASON_HARDFAULT) ||
        (reason == HAL_RESET_REASON_STACK_OVERFLOW)) {
      derr("Reset reason: %s", hal_reset_reason_str(reason));
    } else {
      deb("Reset reason: %s", hal_reset_reason_str(reason));
    }
    if (faulted) {
      derr("Last fault: pc=0x%08lx lr=0x%08lx psr=0x%08lx build:%s",
           (unsigned long)fault.pc, (unsigned long)fault.lr,
           (unsigned long)fault.psr, ecu_BuildDateTime);
      hal_clear_last_fault();
    }
  }
}

static void feedWatchdogDuringPersistence(void *user) {
  (void)user;
  watchdog_feed();
}

#ifdef VP37
/**
 * @brief Run the first VP37 start-up attempt on core 0.
 * @note The adapter repeats a failed calibration from vp37AdapterService() and
 * reports every result. Only a baseline that is not ready at power-up resets
 * the board, since the Adjustometer may still be starting.
 */
static void start_initVP37(void) {
  if (vp37AdapterStartupBegin(&s_ctx.injectionPump) ==
      VP37_INIT_BASELINE_NOT_READY) {
    start_forceWatchdogReset("VP37 baseline not ready at startup");
  }
}
#endif

static void start_finishCore0(void) {
  setStartedCore0();
  start_reportCore1InitError();
  deb("Fiesta MTDDI started: %s\n", isEnvironmentStarted() ? "yes" : "no");
  dtcManagerLogStorageStats();
  (void)startTests();
}

/**
 * @brief Initialize all core-0 peripherals, modules and watchdog state.
 */
static void initializeCore0(void) {

  hal_debug_init_default();
  hal_debug_set_module_prefix(SC_MODULE_TOKEN_ECU);

  deb("Build timestamp: %s", ecu_BuildDateTime);

  const hal_status_t persistenceStatus = ecuPersistenceInit();
  if (persistenceStatus != HAL_OK) {
    derr("Persistence initialization failed: %s",
         hal_status_to_string(persistenceStatus));
  }

  // Force local flash-backed EEPROM for this ECU build.
  const hal_status_t eepromStatus =
      hal_eeprom_init(HAL_EEPROM_FLASH, ECU_EEPROM_SIZE_BYTES, 0);
  if (eepromStatus != HAL_OK) {
    derr("EEPROM initialization failed: %s (%d)",
         hal_status_to_string(eepromStatus), (int)eepromStatus);
  }
  deb("EEPROM backend: internal flash (%u bytes)", (unsigned)hal_eeprom_size());

  dtcManagerInit();
  ecuParamsInit();

  // Prepare the spare before pump control starts. A later compaction can
  // need another erase and must run with the pump parked.
  const hal_status_t prepareStatus = ecuPersistencePrepareStorage();
  if (prepareStatus != HAL_OK) {
    derr("KV spare bank erase failed: %s", hal_status_to_string(prepareStatus));
  }

  initTests();
  start_initContextMutexes();

  initI2C();

  initSPI();

  bool rebooted = setupWatchdog(executeByWatchdog, WATCHDOG_TIME);
  const hal_status_t progressStatus =
      hal_eeprom_set_progress_callback(feedWatchdogDuringPersistence, NULL);
  if (progressStatus != HAL_OK) {
    derr("EEPROM progress callback setup failed: %s",
         hal_status_to_string(progressStatus));
  }
  if (rebooted) {
    // Kept apart: the report waits for a USB host while the time moves on.
    s_startRuntimeState.rebootUtcVal = s_startPersistentState.lastUtcVal;
  } else {
    s_startPersistentState.statusVariable0Val =
        s_startPersistentState.statusVariable1Val = 0;
    s_startPersistentState.lastUtcVal = 0u;
  }

  pcf8574_init();

#ifdef RESET_EEPROM
  resetEEPROM();
#endif

  initBasicPIO();

#ifdef I2C_SCANNER
  i2cScanner();
#endif

  initSensors();
#ifdef VP37
  VP37_currentSenseInit();
#endif
  configSessionInit();

  createFan();
  createHeater();
  createGlowPlugs();
  createHeatedWindshields();

  float coolant = readCoolantTemp();
  setGlobalValue(F_COOLANT_TEMP, coolant);
  if (coolant <= TEMP_LOWEST) {
    coolant = TEMP_LOWEST;
  }
  glowPlugs_initGlowPlugsTime(getGlowPlugsInstance(), coolant);

  watchdog_feed();

  m_mutex_enter_blocking(turboStateMutex);
  Turbo_init(&s_ctx.turbo);
  m_mutex_exit(turboStateMutex);

  /* Both log a failure and stay off; OBD also raises DTC_OBD_CAN_INIT_FAIL. */
  (void)canInit(CAN_RETRIES);
  (void)obdInit(CAN_RETRIES);

  setGlobalValue(F_VOLTS, getSystemSupplyVoltage());

  initFuelMeasurement();

  canCheckConnection();
  canMainLoop();
  callAtEverySecond();
  updateValsForDebug();
  CAN_sendAll();
  setupTimers();

  deb("System temperature:%.1fC", hal_math_round_tenth(hal_read_chip_temp()));

  const hal_status_t consoleStatus =
      hal_serial_buffered_init(s_consoleTxBuffer, sizeof(s_consoleTxBuffer));
  HAL_ASSERT(consoleStatus == HAL_OK, "Cannot initialize buffered console");
  if (consoleStatus != HAL_OK) {
    start_forceWatchdogReset("Cannot initialize buffered console");
  }
#ifndef VP37
  start_finishCore0();
#endif
}

// timer functions
/**
 * @brief Execute periodic once-per-second housekeeping outputs.
 */
void callAtEverySecond(void) {
  s_startRuntimeState.alertBlinkState =
      (s_startRuntimeState.alertBlinkState) ? false : true;
  hal_gpio_write(JH_HW_NODE_BOARD_STATUS_LED_PIN_OUT,
                 s_startRuntimeState.alertBlinkState);
  hal_gpio_write(JH_HW_NODE_DPF_LAMP_PIN_OUT, isDPFRegenerating());
  // Survives a watchdog reboot, which reports it; 0 reports an unknown time.
  s_startPersistentState.lastUtcVal = rtcTimeGetUtc();
  start_reportWatchdogSnapshot();
  start_reportResetReason();

#if SYSTEM_TEMP
  deb("System temperature: %f", hal_read_chip_temp());
#endif
}

#if defined(VP37) && ECU_FUNCTIONAL_TESTS_ENABLED
/**
 * @brief Report the newest reduced scan block from a pump snapshot.
 * @note Reduction and publishing run on core 1 inside the control
 * step; this only prints, at most every VP37_CURRENT_REPORT_MS, right after a
 * step ends.
 */
static void start_reportVP37Current(void) {
  if (!hal_millis_interval_elapsed_now(&s_startRuntimeState.vp37CurrentLastMs,
                                       VP37_CURRENT_REPORT_MS)) {
    return;
  }
  (void)VP37_waitForPublication(&s_ctx.injectionPump,
                                START_VP37_REPORT_WAIT_US);
  if ((VP37_readSnapshot(&s_ctx.injectionPump, &s_vp37Snapshot) != HAL_OK) ||
      !s_vp37Snapshot.status.initialized ||
      (s_vp37Snapshot.telemetry.scan.cycleResultSequence ==
       s_startRuntimeState.vp37CurrentLastSequence)) {
    return;
  }
  s_startRuntimeState.vp37CurrentLastSequence =
      s_vp37Snapshot.telemetry.scan.cycleResultSequence;
  VP37_showCurrentPulse(&s_vp37Snapshot);
}
#endif

/**
 * @brief Drain a bounded batch of console bytes from core 0.
 */
static void start_pollConsole(void) {
  for (unsigned i = 0U; i < 4U; ++i) {
    size_t written = 0U;
    (void)hal_serial_buffered_poll(512U, &written);
    if (written == 0U) {
      break;
    }
  }
  size_t pending;
  uint32_t dropped;
  if (hal_serial_buffered_status(&pending, &dropped) == HAL_OK &&
      dropped != s_consoleReportedDrops &&
      pending < sizeof(s_consoleTxBuffer) - 256U) {
    const uint32_t delta = dropped - s_consoleReportedDrops;
    s_consoleReportedDrops = dropped;
    derr("Console TX dropped:%lu total:%lu", (unsigned long)delta,
         (unsigned long)dropped);
  }
}

/** @brief Reserve room by admission for a bounded core-0 formatter batch.
 * @note All runtime formatters run sequentially on this core during control. */
static bool start_consoleHasRoom(size_t bytes) {
  size_t pending = 0U;
  uint32_t dropped = 0U;
  return (bytes <= sizeof(s_consoleTxBuffer)) &&
         (hal_serial_buffered_status(&pending, &dropped) == HAL_OK) &&
         (pending <= sizeof(s_consoleTxBuffer) - bytes);
}

static void runCore0(void) {
  start_pollConsole();
  s_startPersistentState.statusVariable0Val = 0;
  updateWatchdogCore0();
  start_reportCore1InitError();

  s_startPersistentState.statusVariable0Val = 1;
  glowPlugs_process(getGlowPlugsInstance());

  dtcManagerPoll();
  ecuParamsPoll();

  s_startPersistentState.statusVariable0Val = 2;
  if (!isEnvironmentStarted()) {
    s_startPersistentState.statusVariable0Val = -1;
    hal_idle();
    return;
  }

  // RPM goes out before the soft-timer table so callbacks due in this pass do
  // not delay it.
  CAN_updaterecipients_02();
  s_startPersistentState.statusVariable0Val = 3;
  hal_soft_timer_tick_table(startTimerInitTable, COUNTOF(startTimerInitTable));
  start_tickFastIO();
  s_startPersistentState.statusVariable0Val = 4;
  obdLoop();
  s_startPersistentState.statusVariable0Val = 5;
  engineFan_process(getFanInstance());
  s_startPersistentState.statusVariable0Val = 6;
  engineHeater_process(getHeaterInstance());
  s_startPersistentState.statusVariable0Val = 7;
  heatedWindshields_process(getHeatedWindshieldsInstance());
  s_startPersistentState.statusVariable0Val = 8;
  configSessionTick();
  canServicePeriodic();
  s_startPersistentState.statusVariable0Val = 9;
#ifdef VP37
  vp37AdapterPublish(&s_ctx.injectionPump);
  if (start_consoleHasRoom(512U)) {
    VP37_printEvents(&s_ctx.injectionPump);
  }
#if ECU_ENGINE_CONTROL_ENABLED
  engineOperation_showDebug(&s_ctx.engineOp);
#endif
#endif

#if defined(VP37) && ECU_FUNCTIONAL_TESTS_ENABLED
  // Retain calibration samples until its bounded batch fits the TX queue.
  // Core 0 is the only formatter once control has taken over the pump.
  if (start_consoleHasRoom(1024U)) {
    VP37_showCalibration();
  }
  if (start_consoleHasRoom(1024U)) {
    testsPrintEvents();
  }
  // VP37 telemetry is bench output; the car image keeps the console quiet.
  start_reportVP37Current();
  canServicePeriodic();
  static bool metricPending = false;
  if (hal_millis_interval_elapsed_now(&s_startRuntimeState.vp37DebugLastMs,
                                      VP37_DEBUG_UPDATE)) {
    // Prefer the interval after publication; the formatter runs on core 0.
    (void)VP37_waitForPublication(&s_ctx.injectionPump,
                                  START_VP37_REPORT_WAIT_US);
    size_t sampleCount = 0U;
    while (
        !metricPending && !hal_debug_is_muted() &&
        (sampleCount < COUNTOF(s_vp37ConsoleSamples.trace)) &&
        start_consoleHasRoom(2048U) &&
        (VP37_readTrace(&s_vp37ConsoleSamples.trace[sampleCount]) == HAL_OK)) {
      // Export before taking another sample; a stalled USB retains the rest.
      VP37_showTrace(&s_vp37ConsoleSamples.trace[sampleCount]);
      sampleCount++;
    }
    uint32_t completedCount = 0U;
    if (start_consoleHasRoom(128U) &&
        (VP37_takeTraceCompletion(&completedCount) == HAL_OK)) {
      deb("VP37 trace end samples:%lu", (unsigned long)completedCount);
    }
    // Host guards need fresh feedback while the RAM trace records too.
    if (VP37_readSnapshot(&s_ctx.injectionPump, &s_vp37Snapshot) == HAL_OK) {
      VP37_showDebug(&s_ctx.injectionPump, &s_vp37Snapshot);
    }
  }
  bool connected = false;
  if (!hal_debug_is_muted() &&
      (hal_usb_cdc_is_connected(&connected) == HAL_OK) && connected) {
    // Drain every core-0 iteration, independently of the 20 ms C report.
    // The trace samples above are already printed, so the buffer is free.
    const uint32_t startedUs = hal_micros();
    while (!hal_elapsed_u32(hal_micros(), startedUs,
                            START_VP37_STREAM_BUDGET_US)) {
      // Keep the next event batch admissible even under a continuous stream.
      // Otherwise every pass refills TX before queued command replies fit.
      if (!start_consoleHasRoom(1024U +
                                sizeof(s_vp37ConsoleSamples.metric.line))) {
        break;
      }
      if (!metricPending) {
        if (VP37_readMetricSample(&s_vp37ConsoleSamples.metric.sample) !=
            HAL_OK) {
          break;
        }
        const hal_status_t status =
            VP37_formatMetricSample(&s_vp37ConsoleSamples.metric.sample,
                                    s_vp37ConsoleSamples.metric.line,
                                    sizeof(s_vp37ConsoleSamples.metric.line));
        if (status != HAL_OK) {
          derr("VP37 metric format: %s", hal_status_to_string(status));
          break;
        }
        metricPending = true;
      }
      if (hal_serial_buffered_write(s_vp37ConsoleSamples.metric.line,
                                    strlen(s_vp37ConsoleSamples.metric.line)) !=
          HAL_OK) {
        break;
      }
      metricPending = false;
      // Service transport between records instead of waiting for this batch
      // to finish. The poll never waits for USB space or a connected host.
      start_pollConsole();
    }
    VP37MetricResult metricResult;
    if (!metricPending && VP37_takeMetricResult(&metricResult) == HAL_OK) {
      VP37_showMetricResult(&metricResult);
    }
  }
#endif
  canServicePeriodic();
  /* Keep the formatter and USB transport outside the control core's mutex.
   * The remaining fields of this view are console-owned change detectors. */
  static Turbo turboDebugView;
  m_mutex_enter_blocking(turboStateMutex);
  turboDebugView.posThrottle = s_ctx.turbo.posThrottle;
  turboDebugView.RPM_index = s_ctx.turbo.RPM_index;
  turboDebugView.n75 = s_ctx.turbo.n75;
  m_mutex_exit(turboStateMutex);
  Turbo_showDebug(&turboDebugView);
  start_pollConsole();

  // Bench formatting can outlast a periodic TX slot. Service CAN again
  // before idling so status frames keep their rate without a wire burst.
  canServicePeriodic();
  hal_idle();
  hal_delay_ms(CORE_OPERATION_DELAY);
}

/**
 * @brief Initialize the second core runtime context.
 */
static void initializeCore1(void) {
  start_initContextMutexes();
  const hal_status_t rpmStatus = RPM_create();
  if (rpmStatus != HAL_OK) {
    HAL_ATOMIC_STORE(&s_startRuntimeState.core1InitStatus, rpmStatus,
                     HAL_ATOMIC_RELEASE);
    return;
  }
  createEngineOperation();
#ifdef VP37
  // The scan and its completion interrupt belong to this core.
  const hal_status_t scanStatus = VP37_currentScanStart();
  if (scanStatus != HAL_OK) {
    derr("VP37 current scan start failed: %s",
         hal_status_to_string(scanStatus));
  } else if (!sensors_scanCoversInputs()) {
    // The scan owns the converter from now on: an input it does not carry
    // cannot be read for the rest of the run.
    derr("ADC scan leaves a sensor input unreadable (pins %u, %u expected)",
         (unsigned)JH_HW_NODE_VP37_SCAN_AUX_PIN_IN,
         (unsigned)JH_HW_NODE_VP37_PIN_SUPPLY_ADC);
  } else {
    // The scan carries every input the sensors read through hal_adc_read().
  }
#endif

  setStartedCore1();
  HAL_ATOMIC_STORE(&s_startRuntimeState.core1InitStatus, HAL_OK,
                   HAL_ATOMIC_RELEASE);

  deb("Second core initialized");
}

//-----------------------------------------------------------------------------
// main logic
//-----------------------------------------------------------------------------

#ifdef VP37
/**
 * @brief Spin until the VP37 deadline when it is due within the guard time.
 * @param pump Pump whose deadline is waited for.
 * @note Retain DMA blocks during the outer guard. The final short spin is
 *       in RAM, so that part does not depend on the flash cache.
 */
static void HAL_RAM_FUNC(start_waitForVP37Deadline)(VP37Pump *pump) {
  // Busy wait while the deadline is within the guard but not reached yet;
  // hal_micros() also runs from RAM.
  bool waiting = true;
  while (waiting) {
    const uint32_t nowUs = hal_micros();
    waiting = VP37_controlDueWithin(pump, nowUs, CORE1_VP37_GUARD_US) &&
              !VP37_controlDueWithin(pump, nowUs, 0U);
    if (waiting && !VP37_controlDueWithin(pump, nowUs, CORE1_VP37_SPIN_US)) {
      VP37_process(pump);
    }
  }
}

static void HAL_RAM_FUNC(start_retainVP37BetweenTasks)(VP37Pump *pump) {
  // Leave the due position step until after the test/application demand.
  if (!VP37_controlDueWithin(pump, hal_micros(), CORE1_VP37_GUARD_US)) {
    VP37_process(pump);
  }
}
#endif

/**
 * @brief Run one core-1 control-loop iteration.
 */
static void runCore1(void) {

  s_startPersistentState.statusVariable1Val = 0;
  if (HAL_ATOMIC_LOAD(&s_startRuntimeState.core1InitStatus,
                      HAL_ATOMIC_ACQUIRE) != HAL_OK) {
    s_startPersistentState.statusVariable1Val = -2;
    hal_idle();
    hal_delay_ms(CORE_OPERATION_DELAY);
    return;
  }
  updateWatchdogCore1();

  if (!isEnvironmentStarted()) {
    s_startPersistentState.statusVariable1Val = -1;
    hal_idle();
    return;
  }

  s_startPersistentState.statusVariable1Val = 1;
#ifdef VP37
  // Core 0 holds the pump during every calibration attempt.
  const bool ownsPump = vp37AdapterControlOwnsPump(&s_ctx.injectionPump);
  // Reserve the interval before a deadline, but service demand and stop
  // commands when already late: an overloaded loop must not starve them.
  if (!ownsPump ||
      vp37AdapterCanServiceCore1(&s_ctx.injectionPump, hal_micros())) {
#endif
    hal_mutex_lock(turboStateMutex);
    Turbo_process(&s_ctx.turbo);
    hal_mutex_unlock(turboStateMutex);
#ifdef VP37
    if (ownsPump) {
      start_retainVP37BetweenTasks(&s_ctx.injectionPump);
    }
#endif
    s_startPersistentState.statusVariable1Val = 2;
    RPM_process(getRPMInstance());
#ifdef VP37
    if (!ownsPump) {
      hal_idle();
      return;
    }
    start_retainVP37BetweenTasks(&s_ctx.injectionPump);
    // A running functional test owns the demand; the application produces it
    // otherwise, including every build without tests.
    if (!tickTests()) {
#if ECU_ENGINE_CONTROL_ENABLED
      engineOperation_process(&s_ctx.engineOp);
      engineOperation_recordDebug(&s_ctx.engineOp);
#else
      const uint16_t limit =
          VP37_getPositionDemandLimitNormalized(&s_ctx.injectionPump);
      const int32_t demand =
          hal_math_percent_to_value(getDriverDemandPercent(), (int32_t)limit);
      (void)VP37_setPositionDemandNormalized(&s_ctx.injectionPump,
                                             (uint16_t)demand);
#endif
    }
  }
  start_waitForVP37Deadline(&s_ctx.injectionPump);
  VP37_process(&s_ctx.injectionPump);
#else
  RPM_showDebug(&s_ctx.rpm);
#endif
  s_startPersistentState.statusVariable1Val = 3;

  hal_idle();
}

void app_start(void) {
  initializeCore0();
// init core1 here only if target is not RP (RP2040/RP2350 start it in the HAL)
#if !HAL_TARGET_IS_RP
  initializeCore1();
#endif
}

void app_task0(void) {
#ifdef VP37
  static bool startupFinished = false;
  if (!startupFinished) {
    // The HAL launches app_task1 after app_start returns. Wait for its
    // initialization result before core 0 can attempt to open the valve.
    if (HAL_ATOMIC_LOAD(&s_startRuntimeState.core1InitStatus,
                        HAL_ATOMIC_ACQUIRE) == HAL_NONE) {
      hal_idle();
      return;
    }
    start_initVP37();
    start_finishCore0();
    startupFinished = true;
  } else {
    // Repeats of the start-up calibration and forced calibrations.
    vp37AdapterService(&s_ctx.injectionPump);
  }
#endif
  runCore0();
}

void app_task1(void) {
#if HAL_TARGET_IS_RP
  static bool initialized = false;
  if (!initialized) {
    initializeCore1();
    initialized = true;
  }
#endif
  runCore1();
}
