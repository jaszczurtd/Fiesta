#include "dtcManager.h"
#include "ecuContext.h"
#include "ecuPersistence.h"
#include "hal/impl/.mock/hal_mock.h"
#include "hal/storage/hal_eeprom.h"
#include "hal/storage/hal_kv.h"
#include "hardwareConfig.h"
#include "sensors.h"
#include "tests.h"
#include "tests_workers.h"
#include "unity.h"
#include "vp37_adapter.h"
#include "vp37_current.h"
#include "vp37_internal.h"
#include "vp37_tuning.h"

#include "../../common/scDefinitions/sc_command_handlers.h"
#include "../../common/scDefinitions/sc_protocol.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef ECU_TEST_CLOCK_INTERLEAVING
static void (*s_clockHook)(void);
static bool s_finishManual;
extern "C" uint32_t __real_hal_millis(void);
extern "C" uint32_t __wrap_hal_millis(void) {
  const uint32_t now = __real_hal_millis();
  if (s_clockHook != nullptr) {
    void (*hook)(void) = s_clockHook;
    s_clockHook = nullptr;
    hook();
  }
  return now;
}
extern "C" float __real_testsWorkersManualStep(bool *finished);
extern "C" float __wrap_testsWorkersManualStep(bool *finished) {
  if (s_finishManual) {
    hal_mock_advance_millis(1U);
    *finished = true;
    return 0.0f;
  }
  return __real_testsWorkersManualStep(finished);
}
// Stand-in for the parked write: core 1 lets go of the pump for the write and
// takes it back. The park itself has its own test binary.
static bool s_parkStandIn;
static unsigned s_parkedWrites;
extern "C" hal_status_t
__real_vp37AdapterExecuteParked(ecu_persistence_operation_fn operation,
                                const void *user);
extern "C" hal_status_t
__wrap_vp37AdapterExecuteParked(ecu_persistence_operation_fn operation,
                                const void *user) {
  if (!s_parkStandIn) {
    return __real_vp37AdapterExecuteParked(operation, user);
  }
  ++s_parkedWrites;
  ecuPersistenceSetControlActive(false);
  const hal_status_t status = ecuPersistenceExecute(operation, user);
  ecuPersistenceSetControlActive(true);
  return status;
}
#endif

// Core 1 controls the pump, as after the start-up calibration.
void setUp(void) { vp37AdapterGiveToControlForTest(); }

/** @brief Release the controller each fixture allocates, so runs stay clean. */
void tearDown(void) {
#ifdef ECU_TEST_CLOCK_INTERLEAVING
  s_clockHook = nullptr;
  s_finishManual = false;
#endif
  VP37Pump *pump = &getECUContext()->injectionPump;
  if (pump->pid.controller != NULL) {
    hal_pid_controller_destroy(pump->pid.controller);
    pump->pid.controller = NULL;
  }
}

static VP37Pump *preparePump(void) {
  VP37Pump *pump = &getECUContext()->injectionPump;
  memset(pump, 0, sizeof(*pump));
  pump->pid.controller = hal_pid_controller_create();
  pump->pid.researchReferenceWeight = 1.0f;
  pump->feedback.calibrationDone = true;
  pump->vp37Initialized = true;
  pump->feedback.adjustMin = 100;
  pump->feedback.adjustMax = 9100;
  pump->feedback.calibratedMin = pump->feedback.adjustMin;
  pump->feedback.calibratedMax = pump->feedback.adjustMax;
  // The tests below place the drive by writing the position itself.
  pump->feedback.positionValid = true;
  pump->demand.requestedPercent = -1.0f;
  pump->demand.physicalLimitPercent = (float)VP37_PERCENT_MAX;
  hal_mock_set_millis(0U);
  return pump;
}

/** @brief Deliver one console line and let the controller core apply it. */
static void console(const char *line) {
  tickTestsHandleSerialLine(line);
  (void)tickTests();
}

/** @brief Advance simulated time until the active test changes or time runs
 * out. Returns the milliseconds spent. */
static uint32_t runUntilTestChanges(const char *expected, uint32_t limitMs) {
  for (uint32_t ms = 1U; ms <= limitMs; ms++) {
    hal_mock_set_millis(ms);
    (void)tickTests();
    const char *active = testsActiveName();
    const bool changed =
        expected == nullptr
            ? (active != nullptr)
            : (active == nullptr) || (strcmp(active, expected) != 0);
    if (changed) {
      return ms;
    }
  }
  return limitMs;
}

// The registry must refuse every call before initTests(); this has to run
// first, because initialization is a one-way step for the whole binary.
void test_registry_refuses_every_call_before_initialization(void) {
  TEST_ASSERT_EQUAL_INT(HAL_EUNINIT, startTest(START_TEST_CYCLIC));
  TEST_ASSERT_EQUAL_INT(HAL_EUNINIT, stopTest());
  TEST_ASSERT_EQUAL_INT(HAL_EUNINIT, stopTests());
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_NULL(testsActiveName());
}

void test_one_test_owns_the_demand_and_gives_it_back_on_stop(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());

  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FLOAT_WITHIN(.001f, -1.0f, pump->demand.requestedPercent);

  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_CYCLIC));
  TEST_ASSERT_EQUAL_STRING("cyclic", testsActiveName());
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);

  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_UINT32(0U, testsCyclicDelayMs());

  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, startTest(START_TEST_COUNT));
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_NONE));
}

void test_random_draws_a_bounded_and_repeatable_sequence(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  console("Y2");
  console("A1");

  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_RANDOM));
  TEST_ASSERT_TRUE(tickTests());
  const float first = pump->demand.requestedPercent;
  TEST_ASSERT_TRUE(first >= 0.0f);
  TEST_ASSERT_TRUE(first <= 100.0f);

  // A second position is drawn once the hold elapses.
  hal_mock_set_millis(1100U);
  TEST_ASSERT_TRUE(tickTests());
  const float second = pump->demand.requestedPercent;
  TEST_ASSERT_TRUE(second >= 0.0f);
  TEST_ASSERT_TRUE(second <= 100.0f);

  // The seed is fixed, so restarting repeats the same draw.
  hal_mock_set_millis(1500U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_RANDOM));
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, first, pump->demand.requestedPercent);

  // The configured duration ends the test and releases the demand.
  hal_mock_set_millis(1500U + 2001U);
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
}

void test_sequence_visits_every_sequenced_test_in_registry_order(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  console("Z1");
  console("Y1");
  console("A1");

  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_ALL));
  // The one-shot storage checks run first and never own the demand.
  TEST_ASSERT_EQUAL_STRING("dtc", testsActiveName());
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_STRING("kv", testsActiveName());
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_STRING("cyclic", testsActiveName());

  // One pass over the four profiles is 24 full ramps; allow generous headroom.
  (void)runUntilTestChanges("cyclic", 120000U);
  TEST_ASSERT_EQUAL_STRING("random", testsActiveName());

  (void)runUntilTestChanges("random", 120000U);
  // manual is on request only, so the sequence skips it and ends after top.
  TEST_ASSERT_EQUAL_STRING("top", testsActiveName());

  // The staircases keep their default dwell and series here.
  (void)runUntilTestChanges("top", 120000U);
  TEST_ASSERT_EQUAL_STRING("topzero", testsActiveName());

  (void)runUntilTestChanges("topzero", 200000U);
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
}

/** @brief Bring up an empty key-value store the way the ECU lays it out. */
static void prepareStorage(void) {
  hal_mock_eeprom_reset();
  hal_mock_eeprom_set_io_status(HAL_OK);
  hal_mock_eeprom_set_replace_fail_phase(HAL_MOCK_EEPROM_REPLACE_FAIL_NONE);
  hal_eeprom_init(HAL_EEPROM_FLASH, ECU_EEPROM_SIZE_BYTES, 0);
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(ECU_KV_BASE, ECU_KV_SIZE));
  // The state the ECU's own initialisation leaves behind.
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_set_read_through(true));
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_set_auto_commit(true));
  TEST_ASSERT_EQUAL_INT(HAL_OK, ecuPersistenceInit());
  dtcManagerInit();
}

void test_dtc_one_shot_reports_the_injected_active_code(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  prepareStorage();
  TEST_ASSERT_TRUE(dtcManagerClearAll());
  console("run dtc");
  TEST_ASSERT_EQUAL_STRING("dtc", testsActiveName());
  TEST_ASSERT_EQUAL_UINT8(0U, dtcManagerCount(DTC_KIND_ACTIVE));
  testsPrintEvents();
  TEST_ASSERT_EQUAL_UINT8(1U, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_CAN_TX_RPM,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_EQUAL_FLOAT(-1.0f, pump->demand.requestedPercent);
  hal_mock_serial_reset();
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(
      strstr(hal_mock_deb_last_line(), "TEST: dtc result: ok"));
  TEST_ASSERT_TRUE(dtcManagerClearAll());
  TEST_ASSERT_EQUAL_UINT8(0U, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(0U, dtcManagerCount(DTC_KIND_STORED));
}

void test_dtc_result_requires_the_active_code_and_expected_detail(void) {
  prepareStorage();
  TEST_ASSERT_TRUE(dtcManagerClearAll());
  size_t count = 0U;
  const ecu_test_t *suite = testsSuite(&count);
  const ecu_test_t *dtc = nullptr;
  for (size_t i = 0U; i < count; ++i) {
    if (suite[i].id == START_TEST_DTC) {
      dtc = &suite[i];
    }
  }
  TEST_ASSERT_NOT_NULL(dtc);
  TEST_ASSERT_NOT_NULL(dtc->result);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_FAILED, dtc->result());
  dtcManagerSetActiveDetail(DTC_PCF8574_COMM_FAIL, true, DTC_DETAIL_CAN_TX_RPM);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_FAILED, dtc->result());
  dtcManagerSetActiveDetail(DTC_CAN_BUS_FAULT, true, DTC_DETAIL_CAN_TX_RPM);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_OK, dtc->result());
  // Stored codes retain their detail after becoming inactive.
  dtcManagerSetActive(DTC_CAN_BUS_FAULT, false);
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_CAN_TX_RPM,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_FAILED, dtc->result());
  dtcManagerSetActiveDetail(DTC_CAN_BUS_FAULT, true, DTC_DETAIL_CAN_BUS_OFF);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_FAILED, dtc->result());
  TEST_ASSERT_TRUE(dtcManagerClearAll());
}

void test_one_shot_work_is_deferred_to_console_and_cancelled_before_dispatch(
    void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  prepareStorage();
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_kv_set_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, 41U));
  console("run kv");
  uint32_t counter = 0U;
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(41U, counter);
  TEST_ASSERT_EQUAL_STRING("kv", testsActiveName());
  testsPrintEvents();
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(42U, counter);
  testsPrintEvents();
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(42U, counter);
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());
  console("run kv");
  console("stop");
  testsPrintEvents();
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(42U, counter);
  console("run kv");
  testsPrintEvents();
  (void)tickTests();
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(43U, counter);
  TEST_ASSERT_NULL(testsActiveName());
}

void test_kv_one_shot_counts_up_and_reports_the_store(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  prepareStorage();
  uint32_t counter = 0U;
  TEST_ASSERT_EQUAL_INT(
      HAL_ENOENT, hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));

  // From the console, as on the bench: a one-shot that never owns the demand.
  console("run kv");
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_NULL(testsActiveName());
  const tests_workers_kv_result_t *result = testsWorkersKvLastResult();
  TEST_ASSERT_TRUE(result->ok);
  TEST_ASSERT_EQUAL_UINT32(0U, result->before);
  TEST_ASSERT_EQUAL_UINT32(1U, result->after);
  TEST_ASSERT_EQUAL_INT(HAL_OK, result->write);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(1U, counter);

  // The counter is what the next run reads back: two runs across a reset or
  // a power cycle prove the store persists. The report names the numbers.
  hal_mock_serial_reset();
  testsWorkersKvStart();
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(),
                              "TEST: KV counter 1 -> 2 write=HAL_OK keys="));
  // The time the write held the core, which an erase used to make 150 ms.
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(), " us="));
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_kv_get_u32_ex(TESTS_WORKERS_KV_COUNTER_KEY, &counter));
  TEST_ASSERT_EQUAL_UINT32(2U, counter);
}

void test_kv_one_shot_writes_while_the_control_holds_the_pump(void) {
#ifdef ECU_TEST_CLOCK_INTERLEAVING
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  prepareStorage();
  // As on the bench: the stop valve is open, so a plain write is refused and
  // only the parked path reaches the store.
  ecuPersistenceSetControlActive(true);
  s_parkStandIn = true;
  s_parkedWrites = 0U;
  console("run kv");
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  s_parkStandIn = false;
  ecuPersistenceSetControlActive(false);
  const tests_workers_kv_result_t *result = testsWorkersKvLastResult();
  TEST_ASSERT_EQUAL_INT(HAL_OK, result->write);
  TEST_ASSERT_TRUE(result->ok);
  TEST_ASSERT_EQUAL_UINT32(1U, result->after);
  TEST_ASSERT_EQUAL_UINT(1U, s_parkedWrites);
#else
  TEST_IGNORE_MESSAGE("needs link-time wrapping of the park");
#endif
}

void test_kv_one_shot_names_a_failed_write(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  prepareStorage();
  console("run kv");
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_TRUE(testsWorkersKvLastResult()->ok);

  // The write fails half way, as a flash write the coordinator refused did
  // on the bench for ten days: the report must say so instead of looking
  // fine.
  hal_mock_eeprom_tear_next_append(5U);
  hal_mock_serial_reset();
  testsWorkersKvStart();
  const tests_workers_kv_result_t *result = testsWorkersKvLastResult();
  TEST_ASSERT_FALSE(result->ok);
  TEST_ASSERT_EQUAL_INT(HAL_EIO, result->write);
  // Errors leave through the serial channel, as derr() does on the ECU.
  const char *line = hal_mock_serial_last_line();
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "TEST: KV counter"), line);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "FAILED"), line);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "write=HAL_EIO"), line);
}

/** @brief One control tick and one independent diagnostic drain. */
static float tickAt(uint32_t ms) {
  hal_mock_set_millis(ms);
  (void)tickTests();
  if (testsWorkersStepEventPending()) {
    testsPrintEvents();
  }
  return getECUContext()->injectionPump.demand.requestedPercent;
}

/** @brief The demand applied after one bare tick, without core 0. */
static float bareTickAt(uint32_t ms) {
  hal_mock_set_millis(ms);
  (void)tickTests();
  return getECUContext()->injectionPump.demand.requestedPercent;
}

void test_top_steps_hold_every_setpoint_for_the_dwell(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));

  // The series the bench expects, written out instead of read back from the
  // fixture, so a reordered or retuned staircase fails here.
  static const float setpoints[] = {75.0f, 85.5f, 88.0f, 95.0f, 0.0f};
  uint32_t ms = 0U;
  for (uint32_t series = 0U; series < TOP_STEPS_SERIES; series++) {
    for (size_t i = 0U; i < COUNTOF(setpoints); i++) {
      TEST_ASSERT_EQUAL_STRING("top", testsActiveName());
      TEST_ASSERT_FLOAT_WITHIN(0.001f, setpoints[i], tickAt(ms));
      // Still the same setpoint one millisecond before the dwell is over.
      TEST_ASSERT_FLOAT_WITHIN(0.001f, setpoints[i],
                               tickAt(ms + TOP_STEPS_DWELL_MS - 1U));
      ms += TOP_STEPS_DWELL_MS;
    }
  }

  // The last series releases the actuator and hands the demand back.
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms));
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
}

void test_top_zero_returns_to_rest_between_thresholds(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPZERO));

  // Same thresholds as the "top" ladder, but each one is reached from zero.
  static const float thresholds[] = {75.0f, 85.5f, 88.0f, 95.0f};
  uint32_t ms = 0U;
  for (uint32_t series = 0U; series < TOP_STEPS_SERIES; series++) {
    for (size_t i = 0U; i < COUNTOF(thresholds); i++) {
      TEST_ASSERT_EQUAL_STRING("topzero", testsActiveName());
      TEST_ASSERT_FLOAT_WITHIN(0.001f, thresholds[i], tickAt(ms));
      TEST_ASSERT_FLOAT_WITHIN(0.001f, thresholds[i],
                               tickAt(ms + TOP_ZERO_DWELL_MS - 1U));
      ms += TOP_ZERO_DWELL_MS;
      // The hard descent between thresholds, held just as long.
      TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms));
      TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f,
                               tickAt(ms + TOP_ZERO_DWELL_MS - 1U));
      ms += TOP_ZERO_DWELL_MS;
    }
  }

  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms));
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
}

void test_pot_turns_to_full_demand_as_a_tracked_target_then_holds_and_returns(
    void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_POT));

  // A quarter of a percent every millisecond at the default rate: the target
  // moves on every tick of the turn, so the controller tracks it instead of
  // treating it as a lone step.
  const float perMs = POT_RATE_PERCENT_PER_S_DEFAULT * 0.001f;
  const uint32_t turnMs = (uint32_t)(100.0f / perMs);
  uint32_t ms = 0U;
  for (uint32_t pass = 0U; pass < POT_PASSES; pass++) {
    TEST_ASSERT_EQUAL_STRING("pot", testsActiveName());
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms));
    for (uint32_t t = 1U; t < turnMs; t++) {
      TEST_ASSERT_FLOAT_WITHIN(0.01f, perMs * (float)t, tickAt(ms + t));
      if (t > 1U) {
        TEST_ASSERT_TRUE(pump->demand.targetMoving);
      }
    }
    ms += turnMs;
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 100.0f, tickAt(ms));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 100.0f, tickAt(ms + POT_HOLD_MS - 1U));
    ms += POT_HOLD_MS;
    // The turn back runs at the same rate and ends at rest.
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 100.0f, tickAt(ms));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 100.0f - perMs * 100.0f, tickAt(ms + 100U));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms + turnMs));
    ms += turnMs;
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms + POT_REST_MS - 1U));
    ms += POT_REST_MS;
  }

  // The last rest ends the test and hands the demand back at zero.
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(ms));
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
}

void test_pot_rate_command_is_bounded_and_reset_restores_the_default(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());

  console("X1=500");
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_POT));
  (void)tickAt(0U);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, tickAt(100U));

  // Out-of-range rates are refused and leave the rate alone. A restart
  // re-arms the turn at the clock it sees.
  console("X1=5");
  console("X1=5000");
  hal_mock_set_millis(200U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_POT));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(200U));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, tickAt(300U));

  // R restores the default rate.
  console("R");
  hal_mock_set_millis(400U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_POT));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, tickAt(400U));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, tickAt(500U));
  console("stop");
  TEST_ASSERT_NULL(testsActiveName());
}

void test_skip_advances_the_sequence_and_stop_ends_it(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());

  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_ALL));
  // The two storage one-shots pass by themselves before the first profile.
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_STRING("kv", testsActiveName());
  testsPrintEvents();
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_STRING("cyclic", testsActiveName());

  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTest());
  TEST_ASSERT_EQUAL_STRING("random", testsActiveName());

  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
  TEST_ASSERT_NULL(testsActiveName());
  // The sequence is over, so stopping again changes nothing.
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTest());
  TEST_ASSERT_NULL(testsActiveName());
}

void test_console_starts_tests_by_name_and_keeps_parameters_on_letters(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());

  console("run cyclic");
  TEST_ASSERT_EQUAL_STRING("cyclic", testsActiveName());
  console("stop");
  TEST_ASSERT_NULL(testsActiveName());

  // Case and leading spaces do not matter; an unknown name changes nothing.
  console("  RUN Random");
  TEST_ASSERT_EQUAL_STRING("random", testsActiveName());
  console("run nonsense");
  TEST_ASSERT_EQUAL_STRING("random", testsActiveName());
  console("stop");

  // A demand command starts the manual test, which stays out of the sequence.
  console("S12");
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 12.0f, pump->demand.requestedPercent);

  // Listing and help leave the active test alone.
  console("list");
  console("?");
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  console("stop");
  TEST_ASSERT_NULL(testsActiveName());
}

void test_upper_derivative_command_is_deferred_bounded_and_resettable(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  VP37_setVP37PID(pump, .3f, .2f, .001f, false);
  hal_pid_controller_set_max_integral(pump->pid.controller, 100.0f);
  console("S90");
  const int32_t target = pump->demand.target;
  pump->output.finalPWM = 777;
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_pid_controller_step_ex(pump->pid.controller, 100.0f, 8000.0f,
                                         .005f, 0.0f, &pump->pid.terms));
  const float integral = pump->pid.terms.integral;
  TEST_ASSERT_GREATER_THAN_FLOAT(0.0f, integral);

  tickTestsHandleSerialLine("H0.002");
  TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->pid.topKd);
  (void)tickTests();
  TEST_ASSERT_FLOAT_WITHIN(.000001f, .002f, pump->pid.topKd);
  TEST_ASSERT_EQUAL_INT32(target, pump->demand.target);
  TEST_ASSERT_EQUAL_INT32(777, pump->output.finalPWM);
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_pid_controller_step_ex(pump->pid.controller, 0.0f, 8000.0f,
                                         .005f, 0.0f, &pump->pid.terms));
  TEST_ASSERT_EQUAL_FLOAT(integral, pump->pid.terms.integral);

  const char *invalid[] = {"H",    "H-0.001", "H0.01001", "Hnan",
                           "Hinf", "H1e99",   "H0.001x"};
  for (size_t i = 0U; i < COUNTOF(invalid); ++i) {
    console(invalid[i]);
    TEST_ASSERT_FLOAT_WITHIN(.000001f, .002f, pump->pid.topKd);
  }
  console("H0");
  TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->pid.topKd);
  console("h0.01");
  TEST_ASSERT_FLOAT_WITHIN(.000001f, .01f, pump->pid.topKd);
  TEST_ASSERT_FLOAT_WITHIN(.000001f, .001f, pump->pid.kd);
  console("P0.4");
  console("I0.3");
  TEST_ASSERT_FLOAT_WITHIN(.000001f, .001f, pump->pid.kd);
  TEST_ASSERT_FLOAT_WITHIN(.000001f, .01f, pump->pid.topKd);
  console("R");
  TEST_ASSERT_EQUAL_FLOAT(VP37_PID_TOP_KD, pump->pid.topKd);
  TEST_ASSERT_EQUAL_FLOAT(VP37_PID_KD, pump->pid.kd);
  console("stop");
}

void test_manual_command_keeps_fractional_demand_and_zero(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  console("S50.5");
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_EQUAL_FLOAT(50.5f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT32(4645, pump->demand.target);

  console("S101");
  TEST_ASSERT_EQUAL_FLOAT(50.5f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT32(4645, pump->demand.target);
  console("S0");
  TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT32(pump->feedback.adjustMin, pump->demand.target);
  console("stop");
  TEST_ASSERT_NULL(testsActiveName());
}

void test_repeated_manual_command_preserves_settled_target_and_ramp(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  console("S95");
  const int32_t target = pump->demand.target;
  const uint32_t changedMs = pump->demand.targetChangedMs;
  pump->demand.desired = target;
  pump->demand.desiredPosition = (float)target;
  pump->pid.topDBlend = 1.0f;
  pump->pid.effectiveKd = .004f;
  hal_pid_controller_set_kd(pump->pid.controller, pump->pid.effectiveKd);
  for (uint32_t ms = 10U; ms <= 100U; ms += 10U) {
    hal_mock_set_millis(ms);
    console("S95");
    TEST_ASSERT_EQUAL_INT32(target, pump->demand.target);
    TEST_ASSERT_EQUAL_UINT32(changedMs, pump->demand.targetChangedMs);
    TEST_ASSERT_EQUAL_INT32(target, pump->demand.desired);
    TEST_ASSERT_EQUAL_FLOAT((float)target, pump->demand.desiredPosition);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, pump->pid.topDBlend);
    TEST_ASSERT_EQUAL_FLOAT(.004f,
                            hal_pid_controller_get_kd(pump->pid.controller));
  }
  TEST_ASSERT_TRUE(hal_millis_deadline_expired(pump->demand.targetChangedMs,
                                               VP37_TARGET_STABLE_MS));

  hal_mock_set_millis(105U);
  console("S10");
  TEST_ASSERT_EQUAL_FLOAT(10.0f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT32(1000, pump->demand.target);
  TEST_ASSERT_EQUAL_UINT32(105U, pump->demand.targetChangedMs);
  // Accepting another target must leave the running trajectory in place.
  TEST_ASSERT_EQUAL_INT32(target, pump->demand.desired);
  TEST_ASSERT_EQUAL_FLOAT((float)target, pump->demand.desiredPosition);
  console("stop");
}

void test_stopped_manual_command_hands_over_through_common_demand(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  console("S95");
  const int32_t previousDesired = pump->demand.target;
  pump->demand.desired = previousDesired;
  pump->demand.desiredPosition = (float)previousDesired;
  hal_mock_set_millis(5U);
  console("stop");
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT32(pump->feedback.adjustMin, pump->demand.target);
  TEST_ASSERT_EQUAL_INT32(previousDesired, pump->demand.desired);

  // The normal source resumes through the same entry in the next iteration.
  hal_mock_set_millis(10U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandPercentage(pump, 10.25f));
  TEST_ASSERT_EQUAL_FLOAT(10.25f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT32(1022, pump->demand.target);
  TEST_ASSERT_EQUAL_UINT32(10U, pump->demand.targetChangedMs);
  TEST_ASSERT_EQUAL_INT32(previousDesired, pump->demand.desired);
  TEST_ASSERT_EQUAL_FLOAT((float)previousDesired, pump->demand.desiredPosition);
}

// ── SerialConfigurator surface ─────────────────────────────────────────────

static const sc_command_test_ops_t *scOps(void) { return testsScOps(); }

/** @brief Configurator status with the host's poll counted as contact. */
static sc_command_test_status_t scStatus(void) {
  sc_command_test_status_t status = {};
  scOps()->status(nullptr, &status);
  return status;
}

/** @brief Value of one progress key in a status, or INT32_MIN when absent. */
static int32_t statusField(const sc_command_test_status_t &status,
                           const char *key) {
  for (size_t i = 0U; i < status.field_count; i++) {
    if (strcmp(status.fields[i].key, key) == 0) {
      return status.fields[i].value;
    }
  }
  return INT32_MIN;
}

/** @brief Sensor values at rest: the engine speed reads zero. */
static void engineAtRest(void) { initSensors(); }

/** @brief Advance time in 1 ms ticks while the host keeps polling. */
static void runPolled(uint32_t fromMs, uint32_t toMs) {
  for (uint32_t ms = fromMs; ms <= toMs; ms++) {
    hal_mock_set_millis(ms);
    (void)tickTests();
    if ((ms % 250U) == 0U) {
      (void)scStatus();
    }
  }
}

void test_configurator_catalog_offers_only_supervisable_tests(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();

  // dtc leaves a fault behind, kv writes flash and manual never ends: none
  // of them is offered.
  static const struct {
    const char *name;
    bool inSequence;
    size_t params;
  } k_expected[] = {
      {SC_TEST_NAME_CYCLIC, true, 2U}, {SC_TEST_NAME_RANDOM, true, 2U},
      {SC_TEST_NAME_TOP, true, 2U},    {SC_TEST_NAME_TOPZERO, true, 2U},
      {SC_TEST_NAME_POT, false, 4U},
  };
  TEST_ASSERT_EQUAL_UINT(COUNTOF(k_expected), ops->count(nullptr));
  for (size_t i = 0U; i < COUNTOF(k_expected); i++) {
    sc_command_test_info_t info = {};
    TEST_ASSERT_TRUE(ops->info(nullptr, i, &info));
    TEST_ASSERT_EQUAL_STRING(k_expected[i].name, info.name);
    TEST_ASSERT_EQUAL(k_expected[i].inSequence, info.in_sequence);
    TEST_ASSERT_EQUAL_UINT(k_expected[i].params, info.param_count);
  }
  sc_command_test_info_t info = {};
  TEST_ASSERT_FALSE(ops->info(nullptr, COUNTOF(k_expected), &info));

  // Parameters come in table order with their unit, range and default.
  sc_command_test_param_t param = {};
  TEST_ASSERT_TRUE(ops->param_at(nullptr, 4U, 0U, &param));
  TEST_ASSERT_EQUAL_STRING(SC_TEST_PARAM_POT_RATE, param.id);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_POT, param.test);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_UNIT_PCT_PER_S, param.unit);
  TEST_ASSERT_EQUAL_INT32((int32_t)POT_RATE_PERCENT_PER_S_DEFAULT,
                          param.default_value);
  TEST_ASSERT_EQUAL_INT32(param.default_value, param.value);
  TEST_ASSERT_EQUAL_INT32(POT_RATE_PERCENT_PER_S_MIN, param.min);
  TEST_ASSERT_EQUAL_INT32(POT_RATE_PERCENT_PER_S_MAX, param.max);
  TEST_ASSERT_FALSE(ops->param_at(nullptr, 4U, 4U, &param));
  TEST_ASSERT_FALSE(ops->param_at(nullptr, 5U, 0U, &param));
  TEST_ASSERT_TRUE(ops->param(nullptr, SC_TEST_PARAM_TOP_DWELL, &param));
  TEST_ASSERT_EQUAL_INT32((int32_t)TOP_STEPS_DWELL_MS, param.value);
  TEST_ASSERT_FALSE(ops->param(nullptr, "no_such_param", &param));
}

void test_runtime_params_are_bounded_shared_with_the_console_and_reset(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();

  TEST_ASSERT_EQUAL_INT(
      HAL_OK, ops->set_param(nullptr, SC_TEST_PARAM_CYCLIC_PASSES, 7));
  TEST_ASSERT_EQUAL_INT32(7, testsHelpersParam(TEST_PARAM_CYCLIC_PASSES));
  // Console letter Z writes the same value the configurator reads.
  console("Z3");
  sc_command_test_param_t param = {};
  TEST_ASSERT_TRUE(ops->param(nullptr, SC_TEST_PARAM_CYCLIC_PASSES, &param));
  TEST_ASSERT_EQUAL_INT32(3, param.value);

  // Out of range and unknown ids change nothing.
  TEST_ASSERT_EQUAL_INT(
      HAL_EINVAL, ops->set_param(nullptr, SC_TEST_PARAM_CYCLIC_PASSES, 0));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        ops->set_param(nullptr, SC_TEST_PARAM_CYCLIC_PASSES,
                                       (int32_t)CYCLIC_PASSES_MAX + 1));
  TEST_ASSERT_EQUAL_INT32(3, testsHelpersParam(TEST_PARAM_CYCLIC_PASSES));
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, ops->set_param(nullptr, "missing", 1));

  // The console reaches every parameter by id, too.
  console("set " SC_TEST_PARAM_POT_HOLD " 1500");
  TEST_ASSERT_EQUAL_INT32(1500, testsHelpersParam(TEST_PARAM_POT_HOLD));
  console("set " SC_TEST_PARAM_POT_HOLD " 10");
  TEST_ASSERT_EQUAL_INT32(1500, testsHelpersParam(TEST_PARAM_POT_HOLD));

  // R, like a restart, brings every default back.
  console("R");
  for (size_t i = 0U; i < (size_t)TEST_PARAM_COUNT; i++) {
    TEST_ASSERT_EQUAL_INT32(testsHelpersParamDesc((test_param_id_t)i)->def,
                            testsHelpersParam((test_param_id_t)i));
  }
}

void test_runtime_params_shape_the_staircase(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  console("set " SC_TEST_PARAM_TOP_SERIES " 1");
  console("set " SC_TEST_PARAM_TOP_DWELL " 200");

  // Five setpoints of 200 ms, one series: the staircase ends after a second.
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  const uint32_t endedMs = runUntilTestChanges("top", 20000U);
  TEST_ASSERT_UINT32_WITHIN(2U, 1000U, endedMs);
}

void test_configurator_run_is_queued_and_reports_progress(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();
  engineAtRest();

  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, ops->run(nullptr, "dtc"));
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, ops->run(nullptr, "kv"));
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, ops->run(nullptr, "manual"));
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, ops->run(nullptr, "missing"));

  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->run(nullptr, SC_TEST_NAME_CYCLIC));
  // The controller core takes the request on its next tick.
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, ops->stop(nullptr));
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, testsActiveName());

  // Parked at the top of the usable stroke: position reads 100.0 %.
  pump->feedback.position = VP37_getPositionDemandMaxValue(pump);
  hal_mock_set_millis(40U);
  (void)tickTests();
  const sc_command_test_status_t status = scStatus();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, status.active);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_SOURCE_SC, status.source);
  TEST_ASSERT_EQUAL_UINT8(0U, status.seq_count);
  TEST_ASSERT_EQUAL_UINT32(40U, status.elapsed_ms);
  // The rate is measured over a full cycle; none has closed yet.
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_PROFILE));
  TEST_ASSERT_EQUAL_INT32(INT32_MIN, statusField(status, SC_TEST_FIELD_RATE));
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_CYCLE));
  TEST_ASSERT_EQUAL_INT32((int32_t)CYCLIC_FULL_CYCLES,
                          statusField(status, SC_TEST_FIELD_CYCLES));
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_PASS));
  TEST_ASSERT_EQUAL_INT32((int32_t)CYCLIC_PASSES_DEFAULT,
                          statusField(status, SC_TEST_FIELD_PASSES));
  // Demand and position are percent of the usable stroke, times ten.
  TEST_ASSERT_TRUE(status.drive_valid);
  TEST_ASSERT_EQUAL_INT32(
      (int32_t)lroundf(pump->demand.requestedPercent * 10.0f),
      status.demand_x10);
  TEST_ASSERT_EQUAL_INT32(1000, status.position_x10);

  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->stop(nullptr));
  TEST_ASSERT_FALSE(tickTests());
  const sc_command_test_status_t stopped = scStatus();
  TEST_ASSERT_NULL(stopped.active);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, stopped.last);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_STOPPED, stopped.result);
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
}

/** @brief Tick the cyclic ramp once per @p tickMs for @p steps steps. */
static uint32_t tickCyclic(uint32_t fromMs, uint32_t steps, uint32_t tickMs) {
  uint32_t ms = fromMs;
  for (uint32_t step = 0U; step < steps; step++) {
    ms += tickMs;
    hal_mock_set_millis(ms);
    (void)tickTests();
  }
  return ms;
}

// E2: the console watch is off by default; `watch <ms>` arms it, every console
// line renews it, and a host silent for the limit stops the console test with
// host_lost, which releases the demand. `watch 0` restores the unsupervised
// console. The configurator keepalive is separate.
void test_console_watch_stops_a_quiet_console_test(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  engineAtRest();
  console("S90");
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_EQUAL_FLOAT(90.0f, pump->demand.requestedPercent);

  // Off by default: a long silence keeps the hold.
  uint32_t ms = 10U * ECU_SC_TESTS_KEEPALIVE_MS;
  hal_mock_set_millis(ms);
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());

  // Armed at 2 s; a renewal every 1.5 s keeps the hold through many limits.
  console("watch 2000");
  testsPrintEvents();
  for (int i = 0; i < 6; i++) {
    ms += 1500U;
    hal_mock_set_millis(ms);
    console("watch");
    testsPrintEvents();
  }
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_EQUAL_FLOAT(90.0f, pump->demand.requestedPercent);

  // Silence: still held one millisecond before the limit, released at it.
  hal_mock_set_millis(ms + 1999U);
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  hal_mock_set_millis(ms + 2000U);
  (void)tickTests();
  testsPrintEvents(); // The console core prints the stop and its result.
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
  const sc_command_test_status_t status = scStatus();
  TEST_ASSERT_EQUAL_STRING("manual", status.last);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_HOST_LOST, status.result);

  // The watch stays armed for the next hold; a limit out of range is refused
  // and leaves the armed one in force.
  ms += 2000U;
  hal_mock_set_millis(ms);
  console("S90");
  console("watch 5");
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  hal_mock_set_millis(ms + 2000U);
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());

  // watch 0: the console is unsupervised again.
  testsPrintEvents();
  ms += 2000U;
  hal_mock_set_millis(ms);
  console("watch 0");
  testsPrintEvents();
  console("S90");
  hal_mock_set_millis(ms + 100000U);
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  console("stop");
  TEST_ASSERT_NULL(testsActiveName());
}

// The stepping cyclic ramp follows the nominal grid of the profile's step
// delay: a loop that ticks less often takes the missed steps on its next tick,
// so a cycle lasts 200 nominal steps whatever the tick interval, and the
// status reports that rate. A new profile shows no rate until its own first
// cycle closes. Every closing step falls on the 20 ms refresh grid of the
// published status, so each check reads the step that closed the cycle.
void test_cyclic_rate_follows_the_nominal_step_delay(void) {
  // The checks below suit the shipped step delays and keepalive window.
  static_assert(CYCLIC_DELAYTIME_A == 4U, "profile A cycles in 800 ms");
  static_assert(CYCLIC_DELAYTIME_B == 6U, "profile B cycles in 1200 ms");
  static_assert(ECU_SC_TESTS_KEEPALIVE_MS > 1200U,
                "the refresh must outlive the longest gap between polls");
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();
  engineAtRest();
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, ops->set_param(nullptr, SC_TEST_PARAM_CYCLIC_CYCLES, 2));
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->run(nullptr, SC_TEST_NAME_CYCLIC));
  TEST_ASSERT_TRUE(tickTests());

  // Ticks every 10 ms against the 4 ms step delay of profile A: the 200 steps
  // of a cycle still take 800 ms. Before the cycle closes there is no rate.
  uint32_t ms = tickCyclic(0U, 79U, 10U);
  sc_command_test_status_t status = scStatus();
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_PROFILE));
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_CYCLE));
  TEST_ASSERT_EQUAL_INT32(INT32_MIN, statusField(status, SC_TEST_FIELD_RATE));

  // The closing step publishes the cycle: 200 % in 800 ms, the nominal
  // 250 %/s of profile A.
  ms = tickCyclic(ms, 1U, 10U);
  status = scStatus();
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_PROFILE));
  TEST_ASSERT_EQUAL_INT32(2, statusField(status, SC_TEST_FIELD_CYCLE));
  TEST_ASSERT_EQUAL_INT32(250, statusField(status, SC_TEST_FIELD_RATE));

  // Ticks every 20 ms close the second cycle at 1600 ms all the same. The
  // profile ends with it, so profile B starts without a rate.
  ms = tickCyclic(ms, 39U, 20U);
  status = scStatus();
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_PROFILE));
  TEST_ASSERT_EQUAL_INT32(2, statusField(status, SC_TEST_FIELD_CYCLE));
  ms = tickCyclic(ms, 1U, 20U);
  status = scStatus();
  TEST_ASSERT_EQUAL_INT32(2, statusField(status, SC_TEST_FIELD_PROFILE));
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_CYCLE));
  TEST_ASSERT_EQUAL_INT32(INT32_MIN, statusField(status, SC_TEST_FIELD_RATE));

  // Profile B steps every 6 ms: its first cycle closes 1200 ms later, at
  // 167 %/s, again with 10 ms ticks.
  ms = tickCyclic(ms, 119U, 10U);
  status = scStatus();
  TEST_ASSERT_EQUAL_INT32(1, statusField(status, SC_TEST_FIELD_CYCLE));
  (void)tickCyclic(ms, 1U, 10U);
  status = scStatus();
  TEST_ASSERT_EQUAL_INT32(2, statusField(status, SC_TEST_FIELD_PROFILE));
  TEST_ASSERT_EQUAL_INT32(2, statusField(status, SC_TEST_FIELD_CYCLE));
  TEST_ASSERT_EQUAL_INT32(167, statusField(status, SC_TEST_FIELD_RATE));

  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->stop(nullptr));
  TEST_ASSERT_FALSE(tickTests());
}

// The periodic status refresh shares the loop that releases every control
// step, so it runs only while the configurator polls; starts and stops always
// publish.
void test_configurator_status_refreshes_only_while_polled(void) {
  VP37Pump *pump = preparePump();
  hal_mock_set_millis(1000U);
  TEST_ASSERT_TRUE(initTests());
  engineAtRest();
  pump->feedback.position = VP37_getPositionDemandMinValue(pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_MANUAL));

  // Nobody polls: the drive moves, the published status stays as started.
  pump->feedback.position = VP37_getPositionDemandMaxValue(pump);
  hal_mock_set_millis(1100U);
  (void)tickTests();
  // The first poll reads that snapshot and counts as contact.
  TEST_ASSERT_EQUAL_INT32(0, scStatus().position_x10);
  // One refresh interval later the poll sees the drive as it is.
  hal_mock_set_millis(1120U);
  (void)tickTests();
  TEST_ASSERT_EQUAL_INT32(1000, scStatus().position_x10);

  // Once the host is quiet for the keepalive time, the refresh stops again.
  pump->feedback.position = VP37_getPositionDemandMinValue(pump);
  hal_mock_set_millis(1120U + ECU_SC_TESTS_KEEPALIVE_MS);
  (void)tickTests();
  TEST_ASSERT_EQUAL_INT32(1000, scStatus().position_x10);
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
  TEST_ASSERT_NULL(scStatus().active);
}

#ifdef ECU_TEST_CLOCK_INTERLEAVING
static void pollFromOtherCore(void) {
  hal_mock_advance_millis(1U);
  (void)scStatus();
}

void test_configurator_contact_newer_than_clock_does_not_stop_test(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  engineAtRest();
  TEST_ASSERT_EQUAL_INT(HAL_OK, scOps()->run(nullptr, SC_TEST_NAME_CYCLIC));
  (void)tickTests();
  hal_mock_set_millis(1000U);
  (void)scStatus();
  s_clockHook = pollFromOtherCore;
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, testsActiveName());
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
}

void test_finished_test_keeps_status_refresh_interval(void) {
  VP37Pump *pump = preparePump();
  hal_mock_set_millis(1000U);
  TEST_ASSERT_TRUE(initTests());
  engineAtRest();
  pump->feedback.position = VP37_getPositionDemandMinValue(pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_MANUAL));
  (void)scStatus();
  s_finishManual = true;
  (void)tickTests(); // The worker crosses a millisecond before it finishes.
  TEST_ASSERT_NULL(testsActiveName());
  pump->feedback.position = VP37_getPositionDemandMaxValue(pump);
  hal_mock_set_millis(1020U); // Only 19 ms since the stop publication.
  (void)tickTests();
  TEST_ASSERT_EQUAL_INT32(0, scStatus().position_x10);
  hal_mock_set_millis(1021U);
  (void)tickTests();
  TEST_ASSERT_EQUAL_INT32(1000, scStatus().position_x10);
}
#endif

// Each entry binds its own progress: the staircases share keys, so their
// series counts are set apart to tell a swapped binding.
void test_configurator_tests_report_their_own_progress(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();
  engineAtRest();
  TEST_ASSERT_EQUAL_INT(HAL_OK,
                        ops->set_param(nullptr, SC_TEST_PARAM_TOP_SERIES, 3));
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, ops->set_param(nullptr, SC_TEST_PARAM_TOPZERO_SERIES, 4));

  static const struct {
    const char *name;
    const char *key;
    int32_t value;
  } k_expected[] = {
      {SC_TEST_NAME_CYCLIC, SC_TEST_FIELD_PASSES,
       (int32_t)CYCLIC_PASSES_DEFAULT},
      {SC_TEST_NAME_RANDOM, SC_TEST_FIELD_LEFT_S,
       (int32_t)RANDOM_DURATION_S_DEFAULT},
      {SC_TEST_NAME_TOP, SC_TEST_FIELD_SERIES_COUNT, 3},
      {SC_TEST_NAME_TOPZERO, SC_TEST_FIELD_SERIES_COUNT, 4},
      {SC_TEST_NAME_POT, SC_TEST_FIELD_RATE,
       (int32_t)POT_RATE_PERCENT_PER_S_DEFAULT},
  };
  for (size_t i = 0U; i < COUNTOF(k_expected); i++) {
    TEST_ASSERT_EQUAL_INT(HAL_OK, ops->run(nullptr, k_expected[i].name));
    TEST_ASSERT_TRUE(tickTests());
    const sc_command_test_status_t status = scStatus();
    TEST_ASSERT_EQUAL_STRING(k_expected[i].name, status.active);
    TEST_ASSERT_EQUAL_INT32(k_expected[i].value,
                            statusField(status, k_expected[i].key));
    TEST_ASSERT_EQUAL_INT(HAL_OK, ops->stop(nullptr));
    TEST_ASSERT_FALSE(tickTests());
  }

  // The manual hold has nothing to count and publishes no values.
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_MANUAL));
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_EQUAL_UINT(0U, scStatus().field_count);
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
}

void test_configurator_sequence_runs_only_its_own_tests(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();
  engineAtRest();

  const uint32_t runsBefore = scStatus().runs;
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->run(nullptr, SC_TEST_SEQUENCE));
  // Neither dtc nor kv is a configurator test, so the sequence opens with
  // cyclic, which takes the demand at once.
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, testsActiveName());
  sc_command_test_status_t status = scStatus();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_SOURCE_SC, status.source);
  TEST_ASSERT_EQUAL_UINT8(1U, status.seq_index);
  TEST_ASSERT_EQUAL_UINT8(4U, status.seq_count);
  TEST_ASSERT_NULL(status.last);
  TEST_ASSERT_EQUAL_UINT32(runsBefore + 1U, status.runs);

  // Skip moves on inside the sequence, stop ends it.
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->skip(nullptr));
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_RANDOM, testsActiveName());
  status = scStatus();
  TEST_ASSERT_EQUAL_UINT8(2U, status.seq_index);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, status.last);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_STOPPED, status.result);
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->stop(nullptr));
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());
  status = scStatus();
  TEST_ASSERT_NULL(status.active);
  TEST_ASSERT_EQUAL_UINT8(0U, status.seq_count);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_RANDOM, status.last);

  // Skip with nothing running is harmless.
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->skip(nullptr));
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_NULL(testsActiveName());
}

void test_configurator_test_stops_when_the_host_goes_quiet(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  engineAtRest();
  TEST_ASSERT_EQUAL_INT(HAL_OK, scOps()->run(nullptr, SC_TEST_NAME_POT));
  TEST_ASSERT_TRUE(tickTests());

  // Polling keeps it alive well past the keepalive time.
  runPolled(1U, 3U * ECU_SC_TESTS_KEEPALIVE_MS);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_POT, testsActiveName());

  // Silence for the keepalive time stops it and releases the demand.
  const uint32_t lastPollMs = 3U * ECU_SC_TESTS_KEEPALIVE_MS;
  hal_mock_set_millis(lastPollMs + ECU_SC_TESTS_KEEPALIVE_MS - 1U);
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_POT, testsActiveName());
  hal_mock_set_millis(lastPollMs + ECU_SC_TESTS_KEEPALIVE_MS);
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_FLOAT_WITHIN(.001f, 0.0f, pump->demand.requestedPercent);
  const sc_command_test_status_t status = scStatus();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_POT, status.last);
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_HOST_LOST, status.result);

  // A console test belongs to the bench operator and needs no host.
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_POT));
  hal_mock_set_millis(lastPollMs + 4U * ECU_SC_TESTS_KEEPALIVE_MS);
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_POT, testsActiveName());
}

void test_configurator_test_stops_when_the_session_ends(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  engineAtRest();

  // Console test: a session ending on the same port is not its business.
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_CYCLIC));
  testsScSessionEnded();
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, testsActiveName());

  TEST_ASSERT_EQUAL_INT(HAL_OK, scOps()->run(nullptr, SC_TEST_NAME_CYCLIC));
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_SOURCE_SC, scStatus().source);
  testsScSessionEnded();
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_SESSION_END, scStatus().result);
}

void test_configurator_start_follows_the_engine_speed_interlock(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  const sc_command_test_ops_t *ops = scOps();
  engineAtRest();

  setGlobalValue(F_RPM, 900.0f);
#if ECU_SC_TESTS_RPM_INTERLOCK
  TEST_ASSERT_EQUAL_INT(HAL_EPERM, ops->run(nullptr, SC_TEST_NAME_CYCLIC));
  TEST_ASSERT_EQUAL_INT(HAL_EPERM, ops->run(nullptr, SC_TEST_SEQUENCE));
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());

  // Started at rest, stopped once the engine turns.
  setGlobalValue(F_RPM, 0.0f);
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->run(nullptr, SC_TEST_NAME_CYCLIC));
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, testsActiveName());
  setGlobalValue(F_RPM, 900.0f);
  (void)tickTests();
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_EQUAL_STRING(SC_TEST_RESULT_ENGINE_RUNNING, scStatus().result);
#else
  // The bench build turns the interlock off: a generator drives the RPM.
  TEST_ASSERT_EQUAL_INT(HAL_OK, ops->run(nullptr, SC_TEST_NAME_CYCLIC));
  (void)tickTests();
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_CYCLIC, testsActiveName());
#endif

  // Console tests are never interlocked.
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_RANDOM));
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING(SC_TEST_NAME_RANDOM, testsActiveName());
  setGlobalValue(F_RPM, 0.0f);
}

void test_research_limit_requires_zero_and_rest(void) {
  VP37Pump *pump = preparePump();
  initTests();
  pump->demand.physicalLimitPercent = (float)VP37_PHYSICAL_LIMIT_PERCENT;
  pump->demand.requestedPercent = 0.0f;
  pump->demand.atRest = false;
  console("X13=100");
  TEST_ASSERT_EQUAL_FLOAT((float)VP37_PHYSICAL_LIMIT_PERCENT,
                          pump->demand.physicalLimitPercent);
  pump->demand.atRest = true;
  console("X13=100");
  TEST_ASSERT_EQUAL_FLOAT(100.0f, pump->demand.physicalLimitPercent);
  console("X13=50.5");
  TEST_ASSERT_EQUAL_FLOAT(50.5f, pump->demand.physicalLimitPercent);
  // A share of the stroke: nothing above the full travel, nothing at or
  // below zero.
  const char *const rejected[] = {"X13=101", "X13=0", "X13=-5", "X13=nan"};
  for (size_t i = 0U; i < COUNTOF(rejected); ++i) {
    console(rejected[i]);
    TEST_ASSERT_EQUAL_FLOAT(50.5f, pump->demand.physicalLimitPercent);
  }
}

void test_research_scan_requires_unused_current_and_releases_adc(void) {
  VP37Pump *pump = preparePump();
  initTests();
  (void)VP37_currentScanStop();
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_currentScanStart());
  pump->demand.requestedPercent = 0.0f;
  pump->demand.atRest = true;
  pump->thermal.observationEnabled = true;
  console("X12=0");
  TEST_ASSERT_GREATER_THAN_UINT32(0U, VP37_currentScanFrameNs());
  pump->thermal.observationEnabled = false;
  pump->thermal.driveCompensationEnabled = false;
  pump->currentControl.enabled = false;
  pump->supply.cycleEnabled = false;
  console("X12=0");
  TEST_ASSERT_EQUAL_UINT32(0U, VP37_currentScanFrameNs());
  console("X12=1");
  TEST_ASSERT_GREATER_THAN_UINT32(0U, VP37_currentScanFrameNs());
  pump->output.finalPWM = 1;
  console("X12=0");
  TEST_ASSERT_GREATER_THAN_UINT32(0U, VP37_currentScanFrameNs());
  (void)VP37_currentScanStop();
}

void test_fixed_triangle_uses_time_after_skipped_calls_and_wrap(void) {
  (void)preparePump();
  initTests();
  testsWorkersSetFixedCyclicPeriod(2000U);
  hal_mock_set_millis(UINT32_MAX - 400U);
  testsWorkersCyclicStart();
  bool finished = false;
  hal_mock_set_millis(99U);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, testsWorkersCyclicStep(&finished));
  TEST_ASSERT_FALSE(finished);
  hal_mock_set_millis(599U);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 100.0f, testsWorkersCyclicStep(&finished));
  hal_mock_set_millis(1099U);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, testsWorkersCyclicStep(&finished));
  hal_mock_set_millis(2099U);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, testsWorkersCyclicStep(&finished));
  testsWorkersSetFixedCyclicPeriod(0U);
}

void test_research_reference_switch_requires_rest_and_resets_to_modern(void) {
  VP37Pump *pump = preparePump();
  initTests();
  pump->demand.atRest = false;
  pump->demand.requestedPercent = 0.0f;
  pump->output.finalPWM = 0;
  pump->thermal.driveCompensationEnabled = false;
  pump->currentControl.enabled = false;
  pump->supply.cycleEnabled = false;
  console("X15=1");
  TEST_ASSERT_FALSE(pump->pid.septemberReference);
  pump->demand.atRest = true;
  console("X15=1");
  TEST_ASSERT_TRUE(pump->pid.septemberReference);
  TEST_ASSERT_EQUAL_FLOAT(0.001f, pump->pid.kd);
  console("R");
  TEST_ASSERT_FALSE(pump->pid.septemberReference);
  TEST_ASSERT_EQUAL_FLOAT(VP37_PID_KD, pump->pid.kd);
}

void test_full_range_selection_requires_rest_and_preserves_damping_schedule(
    void) {
  VP37Pump *pump = preparePump();
  initTests();
  pump->thermal.driveCompensationEnabled = false;
  pump->currentControl.enabled = false;
  pump->supply.cycleEnabled = false;
  pump->demand.requestedPercent = 0.0f;
  pump->output.finalPWM = 1;
  pump->demand.atRest = true;
  console("X16=1");
  TEST_ASSERT_FALSE(pump->pid.fullRangePrototype);
  pump->output.finalPWM = 0;
  console("X16=1");
  TEST_ASSERT_TRUE(pump->pid.fullRangePrototype);
  TEST_ASSERT_FALSE(pump->pid.septemberReference);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->pid.kd);
  TEST_ASSERT_EQUAL_FLOAT(VP37_PID_TOP_KD, pump->pid.topKd);
  TEST_ASSERT_FALSE(pump->thermal.scaleHoldEnabled);
  console("R");
  TEST_ASSERT_FALSE(pump->pid.fullRangePrototype);
}

void test_research_freeze_is_bounded_profile_gated_and_resettable(void) {
  VP37Pump *pump = preparePump();
  initTests();
  console("X17=1");
  TEST_ASSERT_EQUAL_UINT8(1U, pump->pid.researchFreezeMask);
  pump->pid.fullRangePrototype = true;
  console("X17=1");
  TEST_ASSERT_EQUAL_UINT8(1U, pump->pid.researchFreezeMask);
  console("X17=2");
  TEST_ASSERT_EQUAL_UINT8(1U, pump->pid.researchFreezeMask);
  pump->thermal.driveCompensationEnabled = true;
  pump->thermal.driveCompensationUsed = true;
  pump->thermal.driveResistanceReady = true;
  pump->thermal.scaleReady = true;
  console("X17=3");
  TEST_ASSERT_EQUAL_UINT8(3U, pump->pid.researchFreezeMask);
  console("X17=4");
  console("X17=1.5");
  TEST_ASSERT_EQUAL_UINT8(3U, pump->pid.researchFreezeMask);
  console("R");
  TEST_ASSERT_EQUAL_UINT8(0U, pump->pid.researchFreezeMask);
}

void test_reference_weight_command_is_bounded_profile_gated_and_resettable(
    void) {
  VP37Pump *pump = preparePump();
  initTests();
  pump->demand.atRest = true;
  pump->demand.requestedPercent = 0.0f;
  console("X21=0.1");
  TEST_ASSERT_EQUAL_FLOAT(1.0f, pump->pid.researchReferenceWeight);
  console("X16=1");
  // A real control step releases the output after the profile reset.
  pump->output.finalPWM = 0;
  console("X21=0.1");
  TEST_ASSERT_FLOAT_WITHIN(.0001f, .1f, pump->pid.researchReferenceWeight);
  console("X21=-1");
  console("X21=1.1");
  TEST_ASSERT_FLOAT_WITHIN(.0001f, .1f, pump->pid.researchReferenceWeight);
  pump->output.finalPWM = 700;
  console("X21=1");
  TEST_ASSERT_FLOAT_WITHIN(.0001f, .1f, pump->pid.researchReferenceWeight);
  console("R");
  TEST_ASSERT_EQUAL_FLOAT(1.0f, pump->pid.researchReferenceWeight);
}

void test_ramp_damping_command_is_bounded_and_requires_released_zero(void) {
  VP37Pump *pump = preparePump();
  initTests();
  pump->demand.atRest = true;
  pump->demand.requestedPercent = 0.0f;
  pump->output.finalPWM = 0;
  console("X22=1");
  TEST_ASSERT_FALSE(pump->pid.researchRampDamping);
  console("X16=1");
  pump->output.finalPWM = 0;
  console("X22=1");
  TEST_ASSERT_TRUE(pump->pid.researchRampDamping);
  console("X22=-1");
  console("X22=0.5");
  console("X22=2");
  TEST_ASSERT_TRUE(pump->pid.researchRampDamping);
  pump->output.finalPWM = 700;
  console("X22=0");
  TEST_ASSERT_TRUE(pump->pid.researchRampDamping);
  console("R");
  TEST_ASSERT_FALSE(pump->pid.researchRampDamping);
}

void test_upper_deadband_command_selects_the_mode_and_resets(void) {
  VP37Pump *pump = preparePump();
  initTests();
  pump->demand.atRest = true;
  pump->demand.requestedPercent = 0.0f;
  pump->output.finalPWM = 0;
  console("X23=1");
  TEST_ASSERT_FALSE(pump->pid.researchUpperDeadband);
  console("X16=1");
  pump->output.finalPWM = 0;
  console("N41");
  console("X23=1");
  TEST_ASSERT_TRUE(pump->pid.researchUpperDeadband);
  TEST_ASSERT_EQUAL_FLOAT(41.0f, pump->pid.integralDeadbandTopHz);
  console("R");
  TEST_ASSERT_FALSE(pump->pid.researchUpperDeadband);
}

void test_descent_trace_command_requires_profile_and_arms_control_capture(
    void) {
  VP37Pump *pump = preparePump();
  initTests();
  console("B1");
  TEST_ASSERT_FALSE(VP37_traceCapturing());
  pump->pid.fullRangePrototype = true;
  console("B1");
  TEST_ASSERT_FALSE(VP37_traceCapturing());
  pump->pid.researchMotionIntegralGate = true;
  console("B3");
  TEST_ASSERT_FALSE(VP37_traceCapturing());
  console("B1");
  TEST_ASSERT_TRUE(VP37_traceCapturing());
  VP37TraceSample sample = {};
  TEST_ASSERT_EQUAL(HAL_EAGAIN, VP37_readTrace(&sample));
  VP37_traceStop();
  TEST_ASSERT_EQUAL(HAL_ENOENT, VP37_readTrace(&sample));
}

void test_descent_share_command_is_released_profile_gated_and_resettable(void) {
  VP37Pump *pump = preparePump();
  initTests();
  console("R");
  TEST_ASSERT_EQUAL_FLOAT(.4f, pump->pid.descentIntegralRetainedShare);
  console("X26=0.5");
  TEST_ASSERT_EQUAL_FLOAT(.4f, pump->pid.descentIntegralRetainedShare);
  pump->pid.fullRangePrototype = true;
  pump->demand.atRest = true;
  pump->demand.requestedPercent = 0.0f;
  pump->output.finalPWM = 0;
  console("X26=0.5");
  TEST_ASSERT_EQUAL_FLOAT(.5f, pump->pid.descentIntegralRetainedShare);
  console("X26=0.1");
  TEST_ASSERT_EQUAL_FLOAT(.5f, pump->pid.descentIntegralRetainedShare);
  pump->output.finalPWM = 1;
  console("X26=0.4");
  TEST_ASSERT_EQUAL_FLOAT(.5f, pump->pid.descentIntegralRetainedShare);
  pump->output.finalPWM = 0;
  console("R");
  TEST_ASSERT_EQUAL_FLOAT(.4f, pump->pid.descentIntegralRetainedShare);
}

void test_metric_stream_commands_do_not_start_a_test_or_change_demand(void) {
  VP37Pump *pump = preparePump();
  initTests();
  const int32_t target = pump->demand.target;
  console("B2");
  VP37MetricSample sample = {};
  VP37MetricResult result = {};
  TEST_ASSERT_EQUAL(HAL_EAGAIN, VP37_readMetricSample(&sample));
  TEST_ASSERT_EQUAL(HAL_EBUSY, VP37_startTrace(pump));
  TEST_ASSERT_EQUAL_INT32(target, pump->demand.target);
  console("B0");
  TEST_ASSERT_EQUAL(HAL_OK, VP37_takeMetricResult(&result));
  TEST_ASSERT_EQUAL_UINT32(0U, result.samples);
  TEST_ASSERT_FALSE(result.overflow);
  TEST_ASSERT_EQUAL_INT32(target, pump->demand.target);
}

/** @brief The console line core 0 printed last, without the debug prefix. */
static const char *lastTestLine(void) {
  const char *line = hal_mock_deb_last_line();
  const char *found = (line != nullptr) ? strstr(line, "TEST: ") : nullptr;
  return (found != nullptr) ? found : "";
}

void test_console_stop_without_an_active_test_reports_none_running(void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_NULL(testsActiveName());
  hal_mock_serial_reset();

  console("stop");
  TEST_ASSERT_FALSE(tickTests());
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_EQUAL_FLOAT(-1.0f, pump->demand.requestedPercent);
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("TEST: none running", lastTestLine());

  hal_mock_serial_reset();
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
}

void test_registry_console_sequence_completion_contract(void) {
  VP37Pump *pump = preparePump();
  pump->demand.requestedPercent = 0.0f;
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL(HAL_OK, startTest(START_TEST_ALL));
  const char *expected[] = {"dtc", "kv", "cyclic", "random", "top", "topzero"};
  for (const char *name : expected) {
    TEST_ASSERT_EQUAL_STRING(name, testsActiveName());
    testsPrintEvents();
    TEST_ASSERT_EQUAL(HAL_OK, stopTest());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->demand.requestedPercent);
  }
  testsPrintEvents();
  TEST_ASSERT_NULL(testsActiveName());
  TEST_ASSERT_EQUAL_STRING("TEST: sequence finished", lastTestLine());
}

void test_registry_lifecycle_messages_wait_for_the_console_and_report_overflow(
    void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  hal_mock_serial_reset();
  TEST_ASSERT_EQUAL(HAL_OK, startTest(START_TEST_MANUAL));
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(strstr(lastTestLine(), "manual started"));
  hal_mock_serial_reset();
  TEST_ASSERT_EQUAL(HAL_OK, stopTests());
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  hal_debug_set_muted(true);
  testsPrintEvents();
  hal_debug_set_muted(false);
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(strstr(lastTestLine(), "manual result: stopped"));
  hal_mock_serial_reset();
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());

  // A stalled console must never prevent the requested stop.
  for (unsigned i = 0U; i < 12U; ++i) {
    TEST_ASSERT_EQUAL(HAL_OK, startTest(START_TEST_MANUAL));
    TEST_ASSERT_EQUAL(HAL_OK, stopTests());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, pump->demand.requestedPercent);
  }
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(
      strstr(hal_mock_serial_last_line(), "lifecycle log overflow:"));
  hal_mock_serial_reset();
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
}

void test_registry_metadata_prints_on_console_without_occupying_control_mailbox(
    void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  const float previousKp = pump->pid.kp;
  tickTestsHandleSerialLine("P0.025");
  hal_mock_serial_reset();
  // The framed console callback runs while the serial session mutes debug.
  hal_debug_set_muted(true);
  tickTestsHandleSerialLine("  LiSt");
  hal_debug_set_muted(false);
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(), "TEST: pot"));
  TEST_ASSERT_EQUAL_FLOAT(previousKp, pump->pid.kp);
  (void)tickTests();
  TEST_ASSERT_EQUAL_FLOAT(.025f, pump->pid.kp);
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(), "Kp = 0.0250"));
  hal_mock_serial_reset();
  (void)tickTests();
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  hal_debug_set_muted(true);
  tickTestsHandleSerialLine("params");
  testsPrintEvents();
  hal_debug_set_muted(false);
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(), "TEST: "));
}

void test_default_reset_applies_on_control_core_and_replies_once_per_command(
    void) {
  VP37Pump *pump = preparePump();
  TEST_ASSERT_TRUE(initTests());
  hal_mock_serial_reset();
  for (unsigned i = 0U; i < 2U; ++i) {
    pump->pid.kp = .2f;
    console("R");
    TEST_ASSERT_EQUAL_FLOAT(VP37_PID_KP, pump->pid.kp);
    TEST_ASSERT_NULL(
        strstr(hal_mock_deb_last_line(), "PID reset to defaults:"));
    testsPrintEvents();
    TEST_ASSERT_NOT_NULL(
        strstr(hal_mock_deb_last_line(), "PID reset to defaults:"));
    hal_mock_serial_reset();
  }
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
  console("R");
  TEST_ASSERT_TRUE(initTests());
  hal_mock_serial_reset();
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", hal_mock_deb_last_line());
}

static void assertStepLine(const char *prefix, uint32_t occurrenceUs) {
  const char *line = lastTestLine();
  const size_t length = strlen(prefix);
  TEST_ASSERT_EQUAL_INT(0, strncmp(prefix, line, length));
  unsigned long time = 0U;
  unsigned long sequence = 0U;
  int consumed = 0;
  TEST_ASSERT_EQUAL_INT(2, sscanf(line + length, " us:%lu seq:%lu%n", &time,
                                  &sequence, &consumed));
  TEST_ASSERT_EQUAL_CHAR('\0', line[length + (size_t)consumed]);
  TEST_ASSERT_EQUAL_UINT32(occurrenceUs, time);
  TEST_ASSERT_NOT_EQUAL(0U, sequence);
}

void test_step_announcements_are_recorded_by_the_control_core_and_printed_once(
    void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  // The start itself reports once; from here the control core only records
  // each step, so nothing else reaches the console from it.
  hal_mock_serial_reset();
  (void)bareTickAt(0U);
  TEST_ASSERT_EQUAL_STRING("", lastTestLine());
  // Core 0 prints it in the line the bench tools cut the logs with ...
  hal_mock_set_millis(123U); // Delivery time is not occurrence time.
  testsPrintEvents();
  assertStepLine("TEST: top 75.0 % (series 1/5)", 0U);
  // ... once: the same record is not printed again.
  hal_mock_serial_reset();
  testsPrintEvents();
  TEST_ASSERT_EQUAL_STRING("", lastTestLine());
  // The next step of the staircase, after its dwell.
  (void)bareTickAt(TOP_STEPS_DWELL_MS);
  TEST_ASSERT_EQUAL_STRING("", lastTestLine());
  testsPrintEvents();
  assertStepLine("TEST: top 85.5 % (series 1/5)", TOP_STEPS_DWELL_MS * 1000U);
  // A record that core 0 missed is replaced by the newer one.
  hal_mock_serial_reset();
  (void)bareTickAt(2U * TOP_STEPS_DWELL_MS);
  (void)bareTickAt(3U * TOP_STEPS_DWELL_MS);
  testsPrintEvents();
  assertStepLine("TEST: top 95.0 % (series 1/5)",
                 3U * TOP_STEPS_DWELL_MS * 1000U);
}

void test_topzero_and_pot_announcements_keep_their_lines(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  hal_mock_serial_reset();
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPZERO));
  (void)bareTickAt(0U);
  testsPrintEvents();
  assertStepLine("TEST: topzero 75.0 % (series 1/5)", 0U);
  console("stop");
  hal_mock_serial_reset();
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_POT));
  (void)bareTickAt(0U);
  testsPrintEvents();
  char expected[64];
  (void)snprintf(expected, sizeof(expected),
                 "TEST: pot rise %ld %%/s (pass 1/3)",
                 (long)testsHelpersParam(TEST_PARAM_POT_RATE));
  assertStepLine(expected, 0U);
}

static uint32_t s_stepEventHookCalls;

/* The control core enters the next step between the words of a read. */
static void recordNextStepBetweenTheWords(void) {
  if (s_stepEventHookCalls++ == 0U) {
    (void)bareTickAt(TOP_STEPS_DWELL_MS);
  }
}

void test_step_announcement_read_retries_after_a_concurrent_record(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  hal_mock_serial_reset();
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  (void)bareTickAt(0U);
  s_stepEventHookCalls = 0U;
  testsWorkersStepEventReadHookForTest = recordNextStepBetweenTheWords;
  testsPrintEvents();
  testsWorkersStepEventReadHookForTest = nullptr;
  // The torn pair (the first demand with the second record) never prints;
  // the second attempt prints the step in progress.
  assertStepLine("TEST: top 85.5 % (series 1/5)", TOP_STEPS_DWELL_MS * 1000U);
  TEST_ASSERT_EQUAL_UINT32(2U, s_stepEventHookCalls);
}

static void recordAStepEveryTime(void) {
  s_stepEventHookCalls++;
  (void)bareTickAt(s_stepEventHookCalls * TOP_STEPS_DWELL_MS);
}

void test_step_announcement_read_gives_up_while_the_control_core_records(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  hal_mock_serial_reset();
  (void)bareTickAt(0U);
  s_stepEventHookCalls = 0U;
  testsWorkersStepEventReadHookForTest = recordAStepEveryTime;
  testsPrintEvents();
  testsWorkersStepEventReadHookForTest = nullptr;
  // Only the pending lifecycle line printed; the torn step was skipped.
  TEST_ASSERT_EQUAL_STRING("TEST: top started", lastTestLine());
  TEST_ASSERT_GREATER_THAN_UINT32(1U, s_stepEventHookCalls);
  // ... and prints the latest record on its next pass.
  testsPrintEvents();
  assertStepLine("TEST: top 0.0 % (series 1/5)",
                 s_stepEventHookCalls * TOP_STEPS_DWELL_MS * 1000U);
}

void test_changed_demand_applies_before_its_announcement_is_printed(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  // Console scheduling must not shift a control input.
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(0U));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(5U));
  TEST_ASSERT_TRUE(testsWorkersStepEventPending());
  testsPrintEvents();
  TEST_ASSERT_FALSE(testsWorkersStepEventPending());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(10U));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 85.5f, bareTickAt(TOP_STEPS_DWELL_MS));
  testsPrintEvents();
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 85.5f, bareTickAt(TOP_STEPS_DWELL_MS + 5U));
}

void test_changed_demand_progresses_when_the_console_never_drains(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(0U));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(49U));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(50U));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 85.5f, bareTickAt(TOP_STEPS_DWELL_MS));
  TEST_ASSERT_TRUE(testsWorkersStepEventPending());
}

void test_demands_without_an_announcement_apply_at_once(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_CYCLIC));
  // The cyclic profile records nothing, so its demand is never held back.
  float previous = bareTickAt(0U);
  bool moved = false;
  for (uint32_t ms = CYCLIC_DELAYTIME_A; ms <= 20U * CYCLIC_DELAYTIME_A;
       ms += CYCLIC_DELAYTIME_A) {
    const float demand = bareTickAt(ms);
    moved |= demand != previous;
    previous = demand;
  }
  TEST_ASSERT_TRUE(moved);
  TEST_ASSERT_FALSE(testsWorkersStepEventPending());
}

void test_new_test_applies_its_first_demand_after_a_stop(void) {
  (void)preparePump();
  TEST_ASSERT_TRUE(initTests());
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPSTEPS));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, tickAt(0U));
  // Stop commands zero; the next test applies its own demand immediately.
  console("stop");
  TEST_ASSERT_FLOAT_WITHIN(
      0.001f, 0.0f, getECUContext()->injectionPump.demand.requestedPercent);
  TEST_ASSERT_EQUAL_INT(HAL_OK, startTest(START_TEST_TOPZERO));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(10U));
  testsPrintEvents();
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 75.0f, bareTickAt(15U));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_registry_refuses_every_call_before_initialization);
  RUN_TEST(test_descent_share_command_is_released_profile_gated_and_resettable);
  RUN_TEST(
      test_descent_trace_command_requires_profile_and_arms_control_capture);
  RUN_TEST(test_metric_stream_commands_do_not_start_a_test_or_change_demand);
  RUN_TEST(test_upper_deadband_command_selects_the_mode_and_resets);
  RUN_TEST(test_ramp_damping_command_is_bounded_and_requires_released_zero);
  RUN_TEST(
      test_reference_weight_command_is_bounded_profile_gated_and_resettable);
  RUN_TEST(test_one_test_owns_the_demand_and_gives_it_back_on_stop);
  RUN_TEST(test_random_draws_a_bounded_and_repeatable_sequence);
  RUN_TEST(test_sequence_visits_every_sequenced_test_in_registry_order);
  RUN_TEST(
      test_one_shot_work_is_deferred_to_console_and_cancelled_before_dispatch);
  RUN_TEST(test_kv_one_shot_counts_up_and_reports_the_store);
  RUN_TEST(test_dtc_one_shot_reports_the_injected_active_code);
  RUN_TEST(test_dtc_result_requires_the_active_code_and_expected_detail);
  RUN_TEST(test_kv_one_shot_writes_while_the_control_holds_the_pump);
  RUN_TEST(test_kv_one_shot_names_a_failed_write);
  RUN_TEST(test_top_steps_hold_every_setpoint_for_the_dwell);
  RUN_TEST(test_top_zero_returns_to_rest_between_thresholds);
  RUN_TEST(
      test_registry_metadata_prints_on_console_without_occupying_control_mailbox);
  RUN_TEST(
      test_registry_lifecycle_messages_wait_for_the_console_and_report_overflow);
  RUN_TEST(test_registry_console_sequence_completion_contract);
  RUN_TEST(test_console_stop_without_an_active_test_reports_none_running);
  RUN_TEST(
      test_default_reset_applies_on_control_core_and_replies_once_per_command);
  RUN_TEST(
      test_step_announcements_are_recorded_by_the_control_core_and_printed_once);
  RUN_TEST(test_topzero_and_pot_announcements_keep_their_lines);
  RUN_TEST(test_step_announcement_read_retries_after_a_concurrent_record);
  RUN_TEST(test_step_announcement_read_gives_up_while_the_control_core_records);
  RUN_TEST(test_changed_demand_applies_before_its_announcement_is_printed);
  RUN_TEST(test_changed_demand_progresses_when_the_console_never_drains);
  RUN_TEST(test_demands_without_an_announcement_apply_at_once);
  RUN_TEST(test_new_test_applies_its_first_demand_after_a_stop);
  RUN_TEST(
      test_pot_turns_to_full_demand_as_a_tracked_target_then_holds_and_returns);
  RUN_TEST(test_pot_rate_command_is_bounded_and_reset_restores_the_default);
  RUN_TEST(test_skip_advances_the_sequence_and_stop_ends_it);
  RUN_TEST(test_console_starts_tests_by_name_and_keeps_parameters_on_letters);
  RUN_TEST(test_upper_derivative_command_is_deferred_bounded_and_resettable);
  RUN_TEST(test_manual_command_keeps_fractional_demand_and_zero);
  RUN_TEST(test_repeated_manual_command_preserves_settled_target_and_ramp);
  RUN_TEST(test_stopped_manual_command_hands_over_through_common_demand);
  RUN_TEST(test_configurator_catalog_offers_only_supervisable_tests);
  RUN_TEST(test_runtime_params_are_bounded_shared_with_the_console_and_reset);
  RUN_TEST(test_runtime_params_shape_the_staircase);
  RUN_TEST(test_configurator_run_is_queued_and_reports_progress);
  RUN_TEST(test_cyclic_rate_follows_the_nominal_step_delay);
  RUN_TEST(test_console_watch_stops_a_quiet_console_test);
  RUN_TEST(test_configurator_status_refreshes_only_while_polled);
#ifdef ECU_TEST_CLOCK_INTERLEAVING
  RUN_TEST(test_configurator_contact_newer_than_clock_does_not_stop_test);
  RUN_TEST(test_finished_test_keeps_status_refresh_interval);
#endif
  RUN_TEST(test_configurator_tests_report_their_own_progress);
  RUN_TEST(test_configurator_sequence_runs_only_its_own_tests);
  RUN_TEST(test_configurator_test_stops_when_the_host_goes_quiet);
  RUN_TEST(test_configurator_test_stops_when_the_session_ends);
  RUN_TEST(test_configurator_start_follows_the_engine_speed_interlock);
  RUN_TEST(test_research_limit_requires_zero_and_rest);
  RUN_TEST(test_research_scan_requires_unused_current_and_releases_adc);
  RUN_TEST(test_fixed_triangle_uses_time_after_skipped_calls_and_wrap);
  RUN_TEST(test_research_reference_switch_requires_rest_and_resets_to_modern);
  RUN_TEST(
      test_full_range_selection_requires_rest_and_preserves_damping_schedule);
  RUN_TEST(test_research_freeze_is_bounded_profile_gated_and_resettable);
  return UNITY_END();
}
