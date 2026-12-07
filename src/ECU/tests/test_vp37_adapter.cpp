// The ECU side of the VP37 module: the board services of vp37_adapter.c, the
// values published into the ECU's global table, and the bench test layer
// driving the pump. The module's own suite lives in
// src/common/vp37/tests/test_vp37.cpp.
#include "dtcManager.h"
#include "ecuContext.h"
#include "hal/impl/.mock/hal_mock.h"
#include "sensors.h"
#include "testable/adjustometer_test_helpers.h"
#include "testable/vp37_test_fixture.h"
#include "tests_workers.h"
#include "unity.h"
#include "vp37_adapter.h"
#include <hal/storage/hal_eeprom.h>
#include <hal/storage/hal_kv.h>
#include <math.h>

// ── Lifecycle ────────────────────────────────────────────────────────────────

void test_overdue_control_keeps_demand_and_stop_services_schedulable(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  pump->controlDueUs = 1000U;
  pump->controlStarted = false;
  TEST_ASSERT_TRUE(vp37AdapterCanServiceCore1(pump, 0U));
  pump->vp37Initialized = true;
  pump->feedback.calibrationDone = true;
  TEST_ASSERT_FALSE(vp37AdapterCanServiceCore1(pump, 0U));
  pump->controlStarted = true;
  TEST_ASSERT_TRUE(vp37AdapterCanServiceCore1(pump, 599U));
  TEST_ASSERT_FALSE(vp37AdapterCanServiceCore1(pump, 600U));
  TEST_ASSERT_FALSE(vp37AdapterCanServiceCore1(pump, 999U));
  TEST_ASSERT_TRUE(vp37AdapterCanServiceCore1(pump, 1000U));
  TEST_ASSERT_TRUE(vp37AdapterCanServiceCore1(pump, 2700U));
  // The same guard and overdue recovery across the MCU clock wrap.
  pump->controlDueUs = 200U;
  TEST_ASSERT_FALSE(vp37AdapterCanServiceCore1(pump, UINT32_MAX - 100U));
  TEST_ASSERT_TRUE(vp37AdapterCanServiceCore1(pump, 201U));
  pump->vp37Initialized = false;
  TEST_ASSERT_TRUE(vp37AdapterCanServiceCore1(pump, 200U));
  TEST_ASSERT_FALSE(vp37AdapterCanServiceCore1(nullptr, 201U));
}

void setUp(void) {
  setUpVp37Fixture();
  vp37AdapterGiveToControlForTest();
}

void tearDown(void) {
  (void)VP37_currentScanStop();
  hal_mock_i2c_set_busy(false);
  VP37Pump *pump = &getECUContext()->injectionPump;
  if (pump->pid.controller != NULL) {
    hal_pid_controller_destroy(pump->pid.controller);
    pump->pid.controller = NULL;
  }
}

void test_vp37_process_disables_when_rpm_above_max(void) {
  ecu_context_t *ctx = getECUContext();
  VP37Pump *pump = &ctx->injectionPump;
  setupPumpForProcessTests(pump);

  setGlobalValue(F_RPM, (float)(RPM_MAX_EVER + 1));
  injectAdjRegisterData(300, 136, 42, ADJ_STATUS_OK);
  VP37_process(pump);

  TEST_ASSERT_FALSE(pump->vp37Initialized);
}

void test_vp37_process_updates_globals_from_adjustometer_reading(void) {
  ecu_context_t *ctx = getECUContext();
  VP37Pump *pump = &ctx->injectionPump;
  setupPumpForProcessTests(pump);

  // The pump keeps the frame's temperature and supply; the ECU copies them
  // from the published status into its global values.
  injectAdjRegisterData(321, 137, 44, ADJ_STATUS_OK);
  VP37_process(pump);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 14.0f, getGlobalValue(F_VOLTS));
  vp37AdapterPublish(pump);

  TEST_ASSERT_EQUAL_INT32(321, pump->feedback.position);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 13.7f, pump->feedback.supplyVolts);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 44.0f, pump->feedback.fuelTempC);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 13.7f, getGlobalValue(F_VOLTS));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 44.0f, getGlobalValue(F_FUEL_TEMP));
}

static bool pwmDtcActive(void) {
  uint16_t codes[32] = {0};
  const uint8_t count = dtcManagerGetCodes(DTC_KIND_ACTIVE, codes, 32);
  for (uint8_t i = 0U; i < count; i++) {
    if (codes[i] == DTC_PWM_CHANNEL_NOT_INIT) {
      return true;
    }
  }
  return false;
}

void test_vp37_adapter_pwm_writes_leave_the_dtc_store_alone(void) {
  // The control step must not wait on the DTC mutex: the adapter writes the
  // channels directly, while valToPWM() still reports the DTC on each write.
  dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, true);
  vp37AdapterCallbacks()->writeQuantityPwm(500);
  vp37AdapterCallbacks()->writeTimingPwm(300);
  TEST_ASSERT_TRUE(pwmDtcActive());
  valToPWM(JH_HW_NODE_VP37_PIN_QUANTITY_PWM, 500);
  TEST_ASSERT_FALSE(pwmDtcActive());
}

void test_vp37_invalid_timing_or_pid_step_disables_output(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  VP37_setPositionDemandPercentage(pump, 50);
  VP37_enableVP37(pump, true);
  hal_mock_i2c_reset_write_log_bus(JH_HW_NODE_EXPANDER_BUS_INDEX);
  pump->pidTimeUpdate = 0.0f;
  VP37_process(pump);
  TEST_ASSERT_FALSE(pump->vp37Initialized);
  uint8_t latch = 0xff;
  TEST_ASSERT_EQUAL_INT(1, hal_mock_i2c_get_write_frame_bus(
                               JH_HW_NODE_EXPANDER_BUS_INDEX, 0, &latch, 1));
  TEST_ASSERT_EQUAL_UINT8(0, latch & (1U << JH_HW_NODE_VP37_PIN_ENABLE_INDEX));

  pump->vp37Initialized = true;
  pump->pidTimeUpdate = VP37_PID_TIME_UPDATE;
  VP37_enableVP37(pump, true);
  injectAdjRegisterData(4600, 144, 26, ADJ_STATUS_OK);
  hal_mock_i2c_reset_write_log_bus(JH_HW_NODE_EXPANDER_BUS_INDEX);
  pump->output.finalPWM = 700;
  hal_pid_controller_set_tf(pump->pid.controller, -1.0f);
  VP37_process(pump);
  TEST_ASSERT_FALSE(pump->vp37Initialized);
  TEST_ASSERT_EQUAL_INT32(0, pump->output.finalPWM);
  TEST_ASSERT_EQUAL_INT32(0, pump->output.lastPWMval);
  const int lastFrame =
      hal_mock_i2c_get_write_frame_count_bus(JH_HW_NODE_EXPANDER_BUS_INDEX) - 1;
  TEST_ASSERT_EQUAL_INT(
      1, hal_mock_i2c_get_write_frame_bus(JH_HW_NODE_EXPANDER_BUS_INDEX,
                                          lastFrame, &latch, 1));
  TEST_ASSERT_EQUAL_UINT8(0, latch & (1U << JH_HW_NODE_VP37_PIN_ENABLE_INDEX));
}

#if ECU_FUNCTIONAL_TESTS_ENABLED
void test_vp37_cyclic_counts_full_cycles_and_restarts_deterministically(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  TEST_ASSERT_TRUE(initTests());

  // Nothing runs until a test is started, and the demand stays with whoever
  // owns it outside the test layer.
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_UINT32(0U, testsCyclicDelayMs());

  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_CYCLIC));
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_UINT32(CYCLIC_DELAYTIME_A, testsCyclicDelayMs());

  for (uint32_t step = 1U; step <= 200U * CYCLIC_FULL_CYCLES; ++step) {
    hal_mock_set_millis(step * CYCLIC_DELAYTIME_A);
    TEST_ASSERT_TRUE(tickTests());
    if (step == 100U) {
      TEST_ASSERT_FLOAT_WITHIN(.001f, 100.0f, pump->demand.requestedPercent);
    }
    if (step == 200U) {
      TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
      TEST_ASSERT_EQUAL_UINT32(CYCLIC_DELAYTIME_A, testsCyclicDelayMs());
    }
  }
  TEST_ASSERT_EQUAL_UINT32(CYCLIC_DELAYTIME_B, testsCyclicDelayMs());

  // Restarting the same test rewinds the generator to the first profile.
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_CYCLIC));
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_EQUAL_UINT32(CYCLIC_DELAYTIME_A, testsCyclicDelayMs());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
  hal_mock_set_millis(hal_millis() + CYCLIC_DELAYTIME_A);
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 1.0f, pump->demand.requestedPercent);

  // Stopping hands the demand back and commands zero on the way out.
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
  TEST_ASSERT_FALSE(tickTests());
}

#endif

#if ECU_FUNCTIONAL_TESTS_ENABLED
void test_vp37_serial_demand_remains_until_the_next_command(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  TEST_ASSERT_TRUE(initTests());

  // A demand command starts the manual test by itself.
  tickTestsHandleSerialLine("S73");
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 73.0f, pump->demand.requestedPercent);

  hal_mock_set_millis(60000U);
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 73.0f, pump->demand.requestedPercent);

  tickTestsHandleSerialLine("S25.5");
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 25.5f, pump->demand.requestedPercent);

  // An auto-zero deadline releases the demand without ending the test.
  tickTestsHandleSerialLine("G2000");
  TEST_ASSERT_TRUE(tickTests());
  tickTestsHandleSerialLine("S40");
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 40.0f, pump->demand.requestedPercent);
  hal_mock_set_millis(hal_millis() + 2001U);
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
}
#endif

#if ECU_FUNCTIONAL_TESTS_ENABLED
void test_vp37_current_observation_command_preserves_control_state(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  pump->currentControl.enabled = true;
  TEST_ASSERT_TRUE(initTests());
  tickTestsHandleSerialLine("S73");
  tickTests();
  tickTests();
  const int32_t pwm = pump->output.finalPWM;
  const float integral = pump->pid.terms.integral;
  const int32_t target = pump->demand.target;
  const struct {
    const char *line;
    bool observation;
    bool feedback;
  } commands[] = {
      {"Q1", true, true},       {"Q0", false, true},      {"Q0.5", false, true},
      {"Q1extra", false, true}, {"Q1", true, true},       {"C0", true, false},
      {"C0.5", true, false},    {"C1extra", true, false}, {"C1", true, true},
      {"C0.5", true, true},     {"C1extra", true, true}};
  pump->currentControl.correctionPwm = 12.0f;
  for (size_t i = 0U; i < COUNTOF(commands); i++) {
    tickTestsHandleSerialLine(commands[i].line);
    tickTests();
    tickTests();
    TEST_ASSERT_EQUAL(commands[i].observation,
                      pump->thermal.observationEnabled);
    TEST_ASSERT_EQUAL(commands[i].feedback, pump->currentControl.enabled);
    TEST_ASSERT_EQUAL_FLOAT(12.0f, pump->currentControl.correctionPwm);
    TEST_ASSERT_EQUAL_INT32(pwm, pump->output.finalPWM);
    TEST_ASSERT_EQUAL_INT32(target, pump->demand.target);
    TEST_ASSERT_FLOAT_WITHIN(.001f, integral, pump->pid.terms.integral);
  }
}
#endif

void test_vp37_sensor_demand_uses_shared_ramp_and_motion_feedforward(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  pump->pid.topKd = .004f;
  pump->feedforward.motionBoostUp = VP37_PWM_FF_MOTION_BOOST_DEFAULT;
  int32_t previousTarget = -1;
  float peakMotion = 0.0f;
  // Raw ADC fixtures for 90..95% with the 1795..3605 calibration. The
  // RP2040 transfer-gap compensation adds 16 before the sensor maps them.
  const int rawCodes[] = {1960, 1941, 1923, 1905, 1887, 1869};
  for (uint32_t ms = 0U; ms <= 800U; ms += 5U) {
    const uint32_t inputStep = ms < 310U ? (ms / 62U) : 5U;
    const uint32_t motionMs = ms < 310U ? ms : 310U;
    hal_mock_set_millis(ms);
    if ((ms % 10U) == 0U) {
      hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, rawCodes[inputStep]);
      readThrottleValues();
    }
    TEST_ASSERT_EQUAL(HAL_OK, VP37_setPositionDemandPercentage(
                                  pump, getDriverDemandPercent()));
    if (previousTarget < 0) {
      previousTarget = pump->demand.target;
    }
    injectAdjRegisterData((int16_t)(8200U + ((90U * motionMs) / 62U)), 144U,
                          49U, ADJ_STATUS_OK);
    VP37_process(pump);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(previousTarget, pump->demand.target);
    // Less than 0.4% of this 9000 Hz stroke per 5 ms control step.
    TEST_ASSERT_LESS_OR_EQUAL_INT32(36, pump->demand.target - previousTarget);
    TEST_ASSERT_LESS_THAN_FLOAT(20.0f, pump->feedforward.motion);
    peakMotion = fmaxf(peakMotion, pump->feedforward.motion);
    previousTarget = pump->demand.target;
  }
  // The shared upper profile suppresses acceleration for this source too.
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, peakMotion);
  TEST_ASSERT_FLOAT_WITHIN(.11f, 95.0f, pump->demand.requestedPercent);
  TEST_ASSERT_INT32_WITHIN(10, 8650, pump->demand.target);
  TEST_ASSERT_EQUAL_INT32(pump->demand.target, pump->demand.desired);
}

// ── The Adjustometer seen from the ECU ──────────────────────────────────────

// ── DTC array expansion test ─────────────────────────────────────────────────

void test_dtc_array_covers_adjustometer_codes(void) {
  // Verify all 4 new DTC codes are recognized by dtcManager
  dtcManagerSetActive(DTC_ADJ_COMM_LOST, true);
  dtcManagerSetActive(DTC_ADJ_SIGNAL_LOST, true);
  dtcManagerSetActive(DTC_ADJ_FUEL_TEMP_BROKEN, true);
  dtcManagerSetActive(DTC_ADJ_VOLTAGE_BAD, true);

  uint16_t codes[16];
  uint8_t count = dtcManagerGetCodes(DTC_KIND_ACTIVE, codes, 16);
  TEST_ASSERT_GREATER_OR_EQUAL(4, count);

  bool foundComm = false, foundSig = false, foundFt = false, foundVolt = false;
  for (uint8_t i = 0; i < count; i++) {
    if (codes[i] == DTC_ADJ_COMM_LOST)
      foundComm = true;
    if (codes[i] == DTC_ADJ_SIGNAL_LOST)
      foundSig = true;
    if (codes[i] == DTC_ADJ_FUEL_TEMP_BROKEN)
      foundFt = true;
    if (codes[i] == DTC_ADJ_VOLTAGE_BAD)
      foundVolt = true;
  }
  TEST_ASSERT_TRUE(foundComm);
  TEST_ASSERT_TRUE(foundSig);
  TEST_ASSERT_TRUE(foundFt);
  TEST_ASSERT_TRUE(foundVolt);
}

void test_supply_voltage_reads_the_local_divider_regardless_of_the_bus(void) {
  injectLocalSupplyVoltage(12.4f);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 12.4f, getSystemSupplyVoltage());
  // A busy Adjustometer bus does not touch the ECU's supply reading.
  hal_mock_i2c_set_busy(true);
  injectLocalSupplyVoltage(12.0f);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 12.0f, getSystemSupplyVoltage());
}

void test_adjustometer_status_flags_do_not_auto_set_dtc(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  const uint8_t statuses[] = {ADJ_STATUS_SIGNAL_LOST,
                              ADJ_STATUS_FUEL_TEMP_BROKEN,
                              ADJ_STATUS_VOLTAGE_BAD};
  for (size_t i = 0U; i < COUNTOF(statuses); i++) {
    injectAdjRegisterData(100, 120, 40, statuses[i]);
    (void)VP37_readAdjustometer(pump);
  }
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_ACTIVE));
}

static bool dtcIs(uint16_t code, dtc_kind_t kind) {
  uint16_t codes[32] = {0};
  const uint8_t count = dtcManagerGetCodes(kind, codes, 32);
  for (uint8_t i = 0U; i < count; i++) {
    if (codes[i] == code) {
      return true;
    }
  }
  return false;
}

/* One control step with its frame and ECU reading, then what core 0 takes
 * from the published status. */
static void publishSupplyStep(VP37Pump *pump, uint8_t adjTenths,
                              uint8_t adjStatus, float localVolts) {
  hal_mock_set_millis(hal_millis() + 5U);
  injectAdjRegisterData(4600, adjTenths, 49U, adjStatus);
  injectLocalSupplyVoltage(localVolts);
  VP37_process(pump);
  vp37AdapterPublish(pump);
}

static VP37Pump *supplyFaultPump(void) {
  vp37AdapterResetForTest();
  vp37AdapterGiveToControlForTest();
  VP37Pump *pump = &getECUContext()->injectionPump;
  setupPumpForProcessTests(pump);
  VP37_setPositionDemandPercentage(pump, 50.0f);
  publishSupplyStep(pump, 135U, ADJ_STATUS_OK, 13.5f);
  return pump;
}

void test_supply_faults_raise_their_codes_after_the_confirm_time(void) {
  VP37Pump *pump = supplyFaultPump();
  // One faulty step between good ones never becomes a stored code.
  publishSupplyStep(pump, 135U, ADJ_STATUS_OK, 18.81f);
  publishSupplyStep(pump, 135U, ADJ_STATUS_OK, 13.5f);
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_STORED));

  const struct {
    uint8_t adjTenths;
    uint8_t adjStatus;
    float localVolts;
    uint16_t code;
  } faults[] = {
      // The ECU reading saturated while the Adjustometer sees 13.5 V.
      {135U, ADJ_STATUS_OK, 18.81f, DTC_SYSTEM_VOLTAGE_MALFUNCTION},
      // Both readings above their ranges: the rail itself.
      {185U, ADJ_STATUS_VOLTAGE_BAD, 18.5f, DTC_SYSTEM_VOLTAGE_HIGH},
      // The Adjustometer flags a lost reading on a healthy rail.
      {0U, ADJ_STATUS_VOLTAGE_BAD, 13.5f, DTC_ADJ_VOLTAGE_BAD},
  };
  for (const auto &fault : faults) {
    publishSupplyStep(pump, fault.adjTenths, fault.adjStatus, fault.localVolts);
    const uint32_t startedMs = hal_millis();
    while (!hal_elapsed_u32(hal_millis() + 5U, startedMs,
                            ECU_SUPPLY_FAULT_CONFIRM_MS)) {
      publishSupplyStep(pump, fault.adjTenths, fault.adjStatus,
                        fault.localVolts);
      TEST_ASSERT_FALSE(dtcIs(fault.code, DTC_KIND_ACTIVE));
    }
    publishSupplyStep(pump, fault.adjTenths, fault.adjStatus, fault.localVolts);
    TEST_ASSERT_TRUE(dtcIs(fault.code, DTC_KIND_ACTIVE));
    TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_ACTIVE));
    // The first status without the fault clears the active code.
    publishSupplyStep(pump, 135U, ADJ_STATUS_OK, 13.5f);
    TEST_ASSERT_FALSE(dtcIs(fault.code, DTC_KIND_ACTIVE));
    TEST_ASSERT_TRUE(dtcIs(fault.code, DTC_KIND_STORED));
    TEST_ASSERT_TRUE(pump->vp37Initialized);
  }
}

void test_stopped_pump_raises_no_supply_code(void) {
  VP37Pump *pump = supplyFaultPump();
  publishSupplyStep(pump, 135U, ADJ_STATUS_OK, 18.81f);
  VP37_stop(pump);
  VP37_process(pump); // publishes a stop made outside the step
  // The fault stays published, but a stopped pump compares nothing.
  VP37Status status = {};
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_readStatus(pump, &status));
  TEST_ASSERT_FALSE(status.initialized);
  TEST_ASSERT_EQUAL_UINT8(VP37_SUPPLY_FAULT_LOCAL, status.supplyFaults);
  for (uint32_t i = 0U; i < (2U * ECU_SUPPLY_FAULT_CONFIRM_MS) / 5U; i++) {
    hal_mock_set_millis(hal_millis() + 5U);
    vp37AdapterPublish(pump);
  }
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_STORED));
}
// ── Start-up calibration and the owner of the pump ───────────────────────────

#if !ECU_FUNCTIONAL_TESTS_ENABLED
extern "C" unsigned test_stubs_stop_tests_count(void);
#endif

static VP37InitStatus s_initScript[8];
static size_t s_initScriptLength;
static size_t s_initCalls;
static hal_status_t s_initLoad;
static bool s_initEngineTurns; // a Hall edge arrives during the attempt
static bool s_initSaves;       // two sweeps agree and the reference is saved

/* Stands in for VP37_initWithCalibration(): returns the next scripted result
 * and leaves the pump as a real start with that result would. */
static VP37InitStatus scriptedInit(VP37Pump *pump,
                                   const VP37CalibrationStorage *storage) {
  VP37CalibrationReference reference;
  s_initLoad = storage->load(&reference);
  const size_t step = (s_initCalls < s_initScriptLength)
                          ? s_initCalls
                          : s_initScriptLength - 1U;
  const VP37InitStatus status = s_initScript[step];
  s_initCalls++;
  if (s_initSaves) {
    // Saved as soon as the sweeps agree, before the checks that end a start.
    const VP37CalibrationReference learned = {
        .restHz = 34710, .topHz = 26490, .fuelTempDeciC = 190};
    TEST_ASSERT_EQUAL_INT(HAL_OK, storage->save(&learned));
  }
  if (s_initEngineTurns) {
    RPM_interrupt(getRPMInstance());
  }
  const bool started = status == VP37_INIT_OK;
  pump->vp37Initialized = started;
  pump->feedback.calibrationDone = started;
  if (started) {
    pump->feedback.calibrationSource = VP37_CAL_SOURCE_LEARNED;
    pump->feedback.adjustMin = 1000;
    pump->feedback.adjustMiddle = 5000;
    pump->feedback.adjustMax = 9000;
    pump->feedback.referenceRestHz = 34700;
    pump->feedback.referenceTopHz = 26500;
    pump->feedback.referenceFtDeciC = 215;
  }
  VP37_publish(pump);
  return status;
}

static void scriptInit(const VP37InitStatus *statuses, size_t count) {
  TEST_ASSERT_LESS_OR_EQUAL_size_t(COUNTOF(s_initScript), count);
  for (size_t i = 0U; i < count; ++i) {
    s_initScript[i] = statuses[i];
  }
  s_initScriptLength = count;
}

/* Power-up: core 0 holds the pump, the drive outputs exist, the Hall input
 * has been quiet for the interlock's 500 ms and flash holds no record. */
static VP37Pump *startUpFixture(void) {
  vp37AdapterResetForTest();
  VP37Pump *pump = &getECUContext()->injectionPump;
  *pump = VP37Pump{};
  pwm_init();
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_eeprom_init(HAL_EEPROM_FLASH, 8192U, 0U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_clearCalibrationFromKv());
  hal_mock_set_millis(10000U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());
  hal_mock_set_millis(10500U);
  TEST_ASSERT_TRUE(RPM_calibrationAllowed());
  s_initCalls = 0U;
  s_initEngineTurns = false;
  s_initSaves = false;
  s_initLoad = HAL_OK;
  vp37AdapterSetInitForTest(scriptedInit);
#if ECU_FUNCTIONAL_TESTS_ENABLED
  // No test left running by an earlier case.
  TEST_ASSERT_TRUE(initTests());
#endif
  return pump;
}

static VP37AdapterCalInfo readCalibration(const VP37Pump *pump) {
  VP37AdapterCalInfo info;
  vp37AdapterReadCalibration(pump, &info);
  return info;
}

void test_startup_repeats_a_failed_calibration_twice_then_stops_the_pump(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus failing[] = {VP37_INIT_CALIBRATION_FAILED};
  scriptInit(failing, COUNTOF(failing));

  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_FAILED,
                        vp37AdapterStartupBegin(pump));
  TEST_ASSERT_FALSE(vp37AdapterControllerReady());
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));
  VP37AdapterCalInfo info = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_CALIBRATING, info.state);
  TEST_ASSERT_EQUAL_UINT8(1U, info.attempts);

  // Repeats keep their distance, so core 0 serves the rest in between.
  hal_mock_set_millis(11499U);
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_size_t(1U, s_initCalls);
  for (uint32_t repeat = 1U; repeat <= ECU_VP37_START_RETRIES; ++repeat) {
    hal_mock_set_millis(10500U + (repeat * ECU_VP37_START_RETRY_MS));
    vp37AdapterService(pump);
    TEST_ASSERT_EQUAL_size_t(1U + repeat, s_initCalls);
  }
  TEST_ASSERT_TRUE(vp37AdapterControllerReady());
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  info = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_STOPPED, info.state);
  TEST_ASSERT_TRUE(info.attempted);
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_FAILED, info.result);
  TEST_ASSERT_EQUAL_UINT8(1U + ECU_VP37_START_RETRIES, info.attempts);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_NONE, info.source);

  hal_mock_advance_millis(60000U);
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_size_t(1U + ECU_VP37_START_RETRIES, s_initCalls);
}

void test_startup_repeats_interruptions_by_the_engine_without_counting(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus interrupted[] = {
      VP37_INIT_CALIBRATION_INTERRUPTED};
  scriptInit(interrupted, COUNTOF(interrupted));
  s_initEngineTurns = true;

  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                        vp37AdapterStartupBegin(pump));
  uint32_t nowMs = 10500U;
  for (uint32_t attempt = 2U; attempt <= ECU_VP37_START_RETRIES + 4U;
       ++attempt) {
    // Nothing while the Hall input is not quiet for the interlock.
    nowMs += 499U;
    hal_mock_set_millis(nowMs);
    vp37AdapterService(pump);
    TEST_ASSERT_EQUAL_size_t(attempt - 1U, s_initCalls);
    nowMs += ECU_VP37_START_RETRY_MS;
    hal_mock_set_millis(nowMs);
    vp37AdapterService(pump);
    TEST_ASSERT_EQUAL_size_t(attempt, s_initCalls);
    TEST_ASSERT_FALSE(vp37AdapterControllerReady());
  }

  // A sensor or the drive interrupting it with the engine still counts.
  s_initEngineTurns = false;
  for (uint32_t repeat = 0U; repeat <= ECU_VP37_START_RETRIES; ++repeat) {
    nowMs += 500U + ECU_VP37_START_RETRY_MS;
    hal_mock_set_millis(nowMs);
    vp37AdapterService(pump);
  }
  TEST_ASSERT_TRUE(vp37AdapterControllerReady());
  const VP37AdapterCalInfo info = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_STOPPED, info.state);
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED, info.result);
}

void test_startup_hands_over_a_calibrated_pump_and_reports_its_axis(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus startsLate[] = {VP37_INIT_CALIBRATION_FAILED,
                                              VP37_INIT_OK};
  scriptInit(startsLate, COUNTOF(startsLate));
  const VP37CalibrationReference record = {
      .restHz = 34700, .topHz = 26500, .fuelTempDeciC = 215};
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&record));

  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_initLoad);
  // Between the attempts the status names the record flash holds.
  const VP37AdapterCalInfo waiting = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_CALIBRATING, waiting.state);
  TEST_ASSERT_TRUE(waiting.stored);
  hal_mock_advance_millis(ECU_VP37_START_RETRY_MS);
  vp37AdapterService(pump);
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  const VP37AdapterCalInfo info = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_READY, info.state);
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, info.result);
  TEST_ASSERT_EQUAL_UINT8(2U, info.attempts);
  TEST_ASSERT_TRUE(info.stored);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_LEARNED, info.source);
  TEST_ASSERT_EQUAL_INT32(1000, info.min);
  TEST_ASSERT_EQUAL_INT32(5000, info.middle);
  TEST_ASSERT_EQUAL_INT32(9000, info.max);
  TEST_ASSERT_EQUAL_INT32(34700, info.restHz);
  TEST_ASSERT_EQUAL_INT32(26500, info.topHz);
  TEST_ASSERT_EQUAL_INT16(215, info.ftDeciC);
}

void test_status_names_a_reference_saved_by_an_attempt_that_failed(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus interrupted[] = {
      VP37_INIT_CALIBRATION_INTERRUPTED};
  scriptInit(interrupted, COUNTOF(interrupted));
  s_initSaves = true;
  TEST_ASSERT_FALSE(readCalibration(pump).stored);

  (void)vp37AdapterStartupBegin(pump);
  const VP37AdapterCalInfo info = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_CALIBRATING, info.state);
  TEST_ASSERT_TRUE(VP37_hasCalibrationInKv());
  TEST_ASSERT_TRUE(info.stored);
}

void test_forced_calibration_takes_the_pump_back_and_ignores_the_record(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus starts[] = {VP37_INIT_OK};
  scriptInit(starts, COUNTOF(starts));
  const VP37CalibrationReference record = {
      .restHz = 34700, .topHz = 26500, .fuelTempDeciC = 215};
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&record));
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));

  // Refused while the engine turns.
  hal_mock_advance_millis(100U);
  RPM_interrupt(getRPMInstance());
  TEST_ASSERT_EQUAL_INT(HAL_EPERM, vp37AdapterRequestCalibration());
  TEST_ASSERT_TRUE(vp37AdapterControllerReady());
  hal_mock_advance_millis(500U);

  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterRequestCalibration());
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterRequestCalibration());
  TEST_ASSERT_FALSE(vp37AdapterControllerReady());
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_CALIBRATING,
                        readCalibration(pump).state);
  // Core 0 waits for core 1 to let go.
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_size_t(1U, s_initCalls);

#if !ECU_FUNCTIONAL_TESTS_ENABLED
  const unsigned stops = test_stubs_stop_tests_count();
#endif
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));
  TEST_ASSERT_FALSE(pump->vp37Initialized);
#if !ECU_FUNCTIONAL_TESTS_ENABLED
  TEST_ASSERT_EQUAL_UINT(stops + 1U, test_stubs_stop_tests_count());
#endif
  VP37Status status;
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_readStatus(pump, &status));
  TEST_ASSERT_FALSE(status.initialized);
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));

  // The first attempt is due at once and does not see the record.
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_size_t(2U, s_initCalls);
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, s_initLoad);
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  const VP37AdapterCalInfo info = readCalibration(pump);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_READY, info.state);
  TEST_ASSERT_EQUAL_UINT8(1U, info.attempts);
  TEST_ASSERT_TRUE(info.stored);

  // The next start offers the record again.
  vp37AdapterResetForTest();
  vp37AdapterSetInitForTest(scriptedInit);
  pump->vp37Initialized = false;
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_initLoad);
}

void test_stop_ends_the_repeats_and_a_forced_run_that_waits(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus failing[] = {VP37_INIT_CALIBRATION_FAILED};
  scriptInit(failing, COUNTOF(failing));
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterCancelStartup(pump));
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_STOPPED, readCalibration(pump).state);
  hal_mock_advance_millis(10U * ECU_VP37_START_RETRY_MS);
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_size_t(1U, s_initCalls);
  // Core 1 controls the pump now: it stops it itself.
  TEST_ASSERT_EQUAL_INT(HAL_ESTATE, vp37AdapterCancelStartup(pump));

  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterRequestCalibration());
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterCancelStartup(pump));
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_size_t(1U, s_initCalls);
  TEST_ASSERT_TRUE(vp37AdapterControllerReady());
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_STOPPED, readCalibration(pump).state);
}

void test_clear_deletes_the_record_only_with_a_still_engine(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus starts[] = {VP37_INIT_OK};
  scriptInit(starts, COUNTOF(starts));
  const VP37CalibrationReference record = {
      .restHz = 34700, .topHz = 26500, .fuelTempDeciC = 215};
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&record));
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_TRUE(readCalibration(pump).stored);

  RPM_interrupt(getRPMInstance());
  TEST_ASSERT_EQUAL_INT(HAL_EPERM, vp37AdapterClearCalibration());
  TEST_ASSERT_TRUE(VP37_hasCalibrationInKv());

  hal_mock_advance_millis(500U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterClearCalibration());
  TEST_ASSERT_FALSE(VP37_hasCalibrationInKv());
  // The running pump keeps its axis; only the record is gone.
  const VP37AdapterCalInfo info = readCalibration(pump);
  TEST_ASSERT_FALSE(info.stored);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_READY, info.state);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_LEARNED, info.source);
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterClearCalibration());
}

#if ECU_FUNCTIONAL_TESTS_ENABLED
void test_forced_calibration_waits_for_tests_and_stops_a_late_one(void) {
  VP37Pump *pump = startUpFixture();
  static const VP37InitStatus starts[] = {VP37_INIT_OK};
  scriptInit(starts, COUNTOF(starts));
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_MANUAL));
  TEST_ASSERT_TRUE(testsRunning());
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterRequestCalibration());
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
  TEST_ASSERT_FALSE(testsRunning());

  // A test that starts after the request is stopped with the pump.
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterRequestCalibration());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_MANUAL));
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(testsRunning());
}
#endif

void test_vp37_reinitialization_does_not_exhaust_pwm_channels(void) {
  for (unsigned int i = 0; i <= HAL_PWM_FREQ_MAX_CHANNELS; ++i) {
    pwm_init();
  }
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_overdue_control_keeps_demand_and_stop_services_schedulable);
  RUN_TEST(test_vp37_sensor_demand_uses_shared_ramp_and_motion_feedforward);

  RUN_TEST(test_vp37_process_disables_when_rpm_above_max);
  RUN_TEST(test_vp37_process_updates_globals_from_adjustometer_reading);
  RUN_TEST(test_vp37_adapter_pwm_writes_leave_the_dtc_store_alone);

  RUN_TEST(test_vp37_invalid_timing_or_pid_step_disables_output);
#if ECU_FUNCTIONAL_TESTS_ENABLED
  RUN_TEST(test_vp37_current_observation_command_preserves_control_state);
#endif
#if ECU_FUNCTIONAL_TESTS_ENABLED
  RUN_TEST(test_vp37_cyclic_counts_full_cycles_and_restarts_deterministically);
  RUN_TEST(test_vp37_serial_demand_remains_until_the_next_command);
#endif
  RUN_TEST(test_dtc_array_covers_adjustometer_codes);
  RUN_TEST(test_supply_voltage_reads_the_local_divider_regardless_of_the_bus);
  RUN_TEST(test_adjustometer_status_flags_do_not_auto_set_dtc);
  RUN_TEST(test_supply_faults_raise_their_codes_after_the_confirm_time);
  RUN_TEST(test_stopped_pump_raises_no_supply_code);
  RUN_TEST(test_vp37_reinitialization_does_not_exhaust_pwm_channels);
  RUN_TEST(test_startup_repeats_a_failed_calibration_twice_then_stops_the_pump);
  RUN_TEST(test_startup_repeats_interruptions_by_the_engine_without_counting);
  RUN_TEST(test_startup_hands_over_a_calibrated_pump_and_reports_its_axis);
  RUN_TEST(test_status_names_a_reference_saved_by_an_attempt_that_failed);
  RUN_TEST(test_forced_calibration_takes_the_pump_back_and_ignores_the_record);
  RUN_TEST(test_stop_ends_the_repeats_and_a_forced_run_that_waits);
  RUN_TEST(test_clear_deletes_the_record_only_with_a_still_engine);
#if ECU_FUNCTIONAL_TESTS_ENABLED
  RUN_TEST(test_forced_calibration_waits_for_tests_and_stops_a_late_one);
#endif
  return UNITY_END();
}
