/* Replies must leave the control core before formatting or USB writes. */
#include "../../common/scDefinitions/sc_protocol.h"
#include "../../common/test_runner/test_runner.h"
#include "../../common/tests/hal_mock_c_bridge.h"
#include "../../common/vp37/vp37_internal.h"
#include "ecuContext.h"
#include "tests.h"
#include "tests_helpers.h"
#include "tests_workers.h"
#include "unity.h"
#include "vp37_adapter.h"
#include <hal/storage/hal_eeprom.h>
#include <hal/storage/hal_kv.h>
#include <string.h>

static uint32_t s_values[4];
static uint32_t s_details[4];
static unsigned s_replies;
static bool s_draining;

static const fiesta_test_t s_suite[] = {
    {.id = 1U, .name = "idle", .summary = "No output"}};

static const fiesta_test_t *suite(size_t *count) {
  *count = COUNTOF(s_suite);
  return s_suite;
}

static void reply(uint8_t code, uint32_t value, uint32_t detail) {
  TEST_ASSERT_EQUAL_UINT8(42U, code);
  TEST_ASSERT_TRUE(s_draining);
  TEST_ASSERT_LESS_THAN_UINT(COUNTOF(s_values), s_replies);
  s_values[s_replies] = value;
  s_details[s_replies] = detail;
  ++s_replies;
}

static const fiesta_test_config_t s_config = {
    .suite = suite, .keepalive_ms = 1000U, .reply = reply};

void setUp(void) {
  vp37AdapterGiveToControlForTest();
  hal_debug_set_muted(false);
  fiesta_test_set_millis(0U);
  s_replies = 0U;
  s_draining = false;
  TEST_ASSERT_EQUAL(HAL_OK, fiesta_test_init(&s_config));
}

void tearDown(void) {
  hal_debug_set_muted(false);
  TEST_ASSERT_EQUAL(HAL_OK, fiesta_test_init(&s_config));
}

static void drain(void) {
  s_draining = true;
  fiesta_test_events();
  s_draining = false;
}

static void
test_replies_capture_each_payload_and_only_run_on_session_role(void) {
  fiesta_test_reply(42U, 0x12345678U, 60000U);
  fiesta_test_reply(42U, 0x87654321U, 0U);
  TEST_ASSERT_EQUAL_UINT(0U, s_replies);
  drain();
  TEST_ASSERT_EQUAL_UINT(2U, s_replies);
  TEST_ASSERT_EQUAL_HEX32(0x12345678U, s_values[0]);
  TEST_ASSERT_EQUAL_HEX32(0x87654321U, s_values[1]);
  TEST_ASSERT_EQUAL_UINT32(60000U, s_details[0]);
  TEST_ASSERT_EQUAL_UINT32(0U, s_details[1]);
  drain();
  TEST_ASSERT_EQUAL_UINT(2U, s_replies);
}

static void test_reply_overflow_is_bounded_and_reset_discards_pending(void) {
  for (uint32_t i = 0U; i < 6U; ++i) {
    fiesta_test_reply(42U, i, i + 10U);
  }
  drain();
  TEST_ASSERT_EQUAL_UINT(4U, s_replies);
  for (uint32_t i = 0U; i < 4U; ++i) {
    TEST_ASSERT_EQUAL_UINT32(i, s_values[i]);
    TEST_ASSERT_EQUAL_UINT32(i + 10U, s_details[i]);
  }
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_serial_last_line(), "overflow: 2"));
  fiesta_test_reply(42U, 9U, 99U);
  TEST_ASSERT_EQUAL(HAL_OK, fiesta_test_init(&s_config));
  s_replies = 0U;
  drain();
  TEST_ASSERT_EQUAL_UINT(0U, s_replies);
  hal_debug_set_muted(true);
  fiesta_test_reply(42U, 8U, 88U);
  hal_debug_set_muted(false);
  drain();
  TEST_ASSERT_EQUAL_UINT(0U, s_replies);
}

static void test_watch_reply_waits_for_session_and_captures_the_limit(void) {
  deb("reply-test sentinel");
  fiesta_test_console("watch 15000");
  (void)fiesta_test_tick();
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "sentinel"));
  drain();
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "watch 15000 ms"));
  deb("reply-test sentinel");
  fiesta_test_console("watch 0");
  (void)fiesta_test_tick();
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "sentinel"));
  drain();
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "watch off"));
}

static void test_manual_command_applies_without_printing_on_control_role(void) {
  TEST_ASSERT_TRUE(initTests());
  VP37Pump *pump = &getECUContext()->injectionPump;
  pump->feedback.calibrationDone = true;
  pump->feedback.adjustMin = 100;
  pump->feedback.adjustMax = 9100;
  pump->demand.physicalLimitPercent = 100.0f;
  testsWorkersManualHoldSet(4321U);
  deb("reply-test sentinel");
  tickTestsHandleSerialLine("S23.5");
  TEST_ASSERT_TRUE(tickTests());
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_EQUAL_FLOAT(23.5f, pump->demand.requestedPercent);
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "sentinel"));
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(
      strstr(fiesta_test_debug_last_line(), "TEST: manual started"));
  deb("reply-test sentinel");
  testsPrintEvents();
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "sentinel"));
}

static void
test_parameter_and_rejected_commands_never_print_on_control_role(void) {
  TEST_ASSERT_TRUE(initTests());
  static const char *const commands[] = {
      "P0.025", "R", "watch 999", "set missing 7", "run missing", "unknown"};
  for (unsigned i = 0U; i < COUNTOF(commands); ++i) {
    deb("command-test sentinel");
    tickTestsHandleSerialLine(commands[i]);
    (void)tickTests();
    TEST_ASSERT_EQUAL_STRING("command-test sentinel",
                             fiesta_test_debug_last_line());
    TEST_ASSERT_NOT_NULL(strstr(fiesta_test_serial_last_line(), "sentinel"));
    testsPrintEvents();
    TEST_ASSERT_NULL(strstr(fiesta_test_serial_last_line(), "sentinel"));
  }
}

static void test_calclear_needs_a_still_engine_not_a_stopped_pump(void) {
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_eeprom_init(HAL_EEPROM_FLASH, 8192U, 0U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  VP37CalibrationReference record = {
      .restHz = 34700, .topHz = 26500, .fuelTempDeciC = 200};
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&record));
  VP37Pump *pump = &getECUContext()->injectionPump;
  TEST_ASSERT_EQUAL_INT(HAL_OK,
                        VP37_setCallbacks(pump, vp37AdapterCallbacks()));
  fiesta_test_set_micros(1000000U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());

  // The Hall input has not been quiet for the interlock's 500 ms yet.
  pump->vp37Initialized = true;
  VP37_publish(pump);
  fiesta_test_set_micros(1499999U);
  tickTestsHandleSerialLine("calclear");
  testsPrintEvents();
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_loadCalibrationFromKv(&record));
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_debug_last_line(), "HAL_EPERM"));

  // A running pump keeps its axis; only the stored record goes.
  fiesta_test_set_micros(1500000U);
  // The framed serial dispatch mutes debug until it returns to the console.
  hal_debug_set_muted(true);
  tickTestsHandleSerialLine("calclear");
  testsPrintEvents();
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_loadCalibrationFromKv(&record));
  hal_debug_set_muted(false);
  testsPrintEvents();
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, VP37_loadCalibrationFromKv(&record));
  TEST_ASSERT_NOT_NULL(
      strstr(fiesta_test_debug_last_line(), "VP37 calclear: HAL_OK"));
  TEST_ASSERT_TRUE(pump->vp37Initialized);
}

static VP37InitStatus failCalibration(VP37Pump *pump,
                                      const VP37CalibrationStorage *storage) {
  (void)storage;
  pump->vp37Initialized = false;
  VP37_publish(pump);
  return VP37_INIT_CALIBRATION_FAILED;
}

static void test_commands_wait_for_nothing_while_core_0_calibrates(void) {
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_eeprom_init(HAL_EEPROM_FLASH, 8192U, 0U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  TEST_ASSERT_TRUE(initTests());
  VP37Pump *pump = &getECUContext()->injectionPump;
  pwm_init();
  fiesta_test_set_micros(1000000U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());
  fiesta_test_set_micros(1500000U);
  vp37AdapterResetForTest();
  vp37AdapterSetInitForTest(failCalibration);
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_FAILED,
                        vp37AdapterStartupBegin(pump));

  // Core 1 does not tick while core 0 holds the pump: a test command is
  // refused instead of waiting in the queue, and the configurator is told.
  tickTestsHandleSerialLine("run manual");
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_serial_last_line(),
                              "controller does not hold the output"));
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY,
                        testsScOps()->run(NULL, SC_TEST_NAME_CYCLIC));
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, testsScOps()->stop(NULL));
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, testsScOps()->skip(NULL));

  // X ends the repeats, once the console can print again.
  hal_debug_set_muted(true);
  tickTestsHandleSerialLine("x");
  testsPrintEvents();
  TEST_ASSERT_FALSE(vp37AdapterControllerReady());
  hal_debug_set_muted(false);
  testsPrintEvents();
  TEST_ASSERT_TRUE(vp37AdapterControllerReady());
  TEST_ASSERT_NOT_NULL(
      strstr(fiesta_test_debug_last_line(), "calibration cancelled"));
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  fiesta_test_set_micros(60000000U);
  vp37AdapterService(pump);
  VP37AdapterCalInfo info;
  vp37AdapterReadCalibration(pump, &info);
  TEST_ASSERT_EQUAL_UINT8(1U, info.attempts);
  TEST_ASSERT_EQUAL_INT(VP37_ADAPTER_CAL_STOPPED, info.state);

  // From now on the commands reach core 1 again.
  tickTestsHandleSerialLine("run manual");
  (void)tickTests();
  TEST_ASSERT_EQUAL_STRING("manual", testsActiveName());
  TEST_ASSERT_EQUAL_INT(HAL_OK, stopTests());
  vp37AdapterSetInitForTest(NULL);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_replies_capture_each_payload_and_only_run_on_session_role);
  RUN_TEST(test_reply_overflow_is_bounded_and_reset_discards_pending);
  RUN_TEST(test_watch_reply_waits_for_session_and_captures_the_limit);
  RUN_TEST(test_manual_command_applies_without_printing_on_control_role);
  RUN_TEST(test_parameter_and_rejected_commands_never_print_on_control_role);
  RUN_TEST(test_calclear_needs_a_still_engine_not_a_stopped_pump);
  RUN_TEST(test_commands_wait_for_nothing_while_core_0_calibrates);
  return UNITY_END();
}
