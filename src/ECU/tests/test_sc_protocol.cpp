#include "unity.h"

#include "../../common/scDefinitions/sc_fiesta_module_tokens.h"
#include "../../common/tests/sc_session_test_support.h"
#include "../../common/vp37/vp37_internal.h"
#include "config.h"
#include "dtcManager.h"
#include "ecuContext.h"
#include "hal/impl/.mock/hal_mock.h"
#include "hal/security/hal_sc_auth.h"
#include "hal/serial/hal_serial_frame.h"
#include "hal/storage/hal_eeprom.h"
#include "hal/storage/hal_kv.h"
#include "hal/system/hal_system.h"
#include "rpm.h"
#include "sensors.h"
#include "testable/ecuParams_testable.h"
#include "vp37_adapter.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern "C" const char *test_stubs_last_forwarded_serial_line(void);
extern "C" unsigned test_stubs_forwarded_serial_count(void);
extern "C" void test_stubs_reset_forwarded_serial(void);
extern "C" unsigned test_stubs_session_ended_count(void);

void setUp(void) {
  hal_mock_set_millis(0);
  hal_mock_eeprom_set_io_status(HAL_OK);
  hal_mock_secure_random_reset();
  hal_mock_secure_random_set_seed(0x0123456789ABCDEFull);
  hal_mock_secure_random_set_status(HAL_OK);
  /* Wipe any blob that previous tests in this program may have
   * persisted. ecuParamsInit then loads pristine defaults. */
  (void)hal_kv_delete(ecuParamsBlobKeyForTest());
  ecuParamsResetRuntimeStateForTest();
  configSessionInit();
  ecuParamsInit();
  test_stubs_reset_forwarded_serial();
  hal_mock_bootloader_reset_flag();
  hal_mock_serial_reset();
}

void tearDown(void) {}

void test_sc_get_meta_requires_hello_first(void) {
  const char *response = sendSerialLine("SC_GET_META\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_NOT_READY"));
  TEST_ASSERT_NOT_NULL(strstr(response, "HELLO_REQUIRED"));
  TEST_ASSERT_EQUAL_UINT(0u, test_stubs_forwarded_serial_count());
}

void test_sc_get_meta_returns_sc_ok_with_identity_fields(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_META\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_OK META"));
  TEST_ASSERT_NOT_NULL(strstr(response, "module=" SC_MODULE_TOKEN_ECU));
  TEST_ASSERT_NOT_NULL(strstr(response, "proto=1"));
  TEST_ASSERT_NOT_NULL(strstr(response, "session="));
  TEST_ASSERT_NOT_NULL(strstr(response, "fw="));
  TEST_ASSERT_NOT_NULL(strstr(response, "build="));
  TEST_ASSERT_NOT_NULL(strstr(response, "uid="));
}

void test_sc_get_meta_with_trailing_space_returns_unknown(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_META \n");
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);
}

void test_sc_get_param_list_returns_all_known_ids(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_PARAM_LIST\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_OK PARAM_LIST"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_coolant_start_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_coolant_stop_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_air_start_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_air_stop_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "heater_stop_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "nominal_rpm"));
}

void test_sc_get_param_returns_value_and_bounds(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_PARAM nominal_rpm\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_OK PARAM id=nominal_rpm"));
  TEST_ASSERT_NOT_NULL(strstr(response, "value=890"));
  TEST_ASSERT_NOT_NULL(strstr(response, "min=700"));
  TEST_ASSERT_NOT_NULL(strstr(response, "max=1200"));
  TEST_ASSERT_NOT_NULL(strstr(response, "default=890"));
  /* Phase 8.6: descriptor group surfaces in the reply so the host
   * GUI can section the Values tab. */
  TEST_ASSERT_NOT_NULL(strstr(response, "group=idle"));
}

void test_sc_get_param_rejects_unknown_parameter(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_PARAM unknown_param\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_INVALID_PARAM_ID"));
  TEST_ASSERT_NOT_NULL(strstr(response, "id=unknown_param"));
}

void test_sc_get_param_requires_argument(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_PARAM\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_BAD_REQUEST"));
}

void test_sc_unknown_command_returns_sc_unknown_cmd(void) {
  performHello();

  const char *response = sendSerialLine("SC_DO_SOMETHING\n");
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);
}

void test_sc_get_values_returns_snapshot(void) {
  performHello();

  const char *response = sendSerialLine("SC_GET_VALUES\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_OK PARAM_VALUES"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_coolant_start_c=102"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_coolant_stop_c=95"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_air_start_c=55"));
  TEST_ASSERT_NOT_NULL(strstr(response, "fan_air_stop_c=45"));
  TEST_ASSERT_NOT_NULL(strstr(response, "heater_stop_c=80"));
  TEST_ASSERT_NOT_NULL(strstr(response, "nominal_rpm=890"));
}

void test_reboot_before_hello_preserves_not_authorized_reply(void) {
  const char *response = sendSerialLine("SC_REBOOT_BOOTLOADER\n");
  TEST_ASSERT_EQUAL_STRING("SC_NOT_AUTHORIZED", response);
  TEST_ASSERT_FALSE(hal_mock_bootloader_was_requested());
}

void test_reboot_with_trailing_space_stays_unknown_and_never_reboots(void) {
  const char *response = sendSerialLine("SC_REBOOT_BOOTLOADER \n");
  TEST_ASSERT_EQUAL_STRING("SC_NOT_READY HELLO_REQUIRED", response);
  TEST_ASSERT_FALSE(hal_mock_bootloader_was_requested());

  performHello();
  response = sendSerialLine("SC_REBOOT_BOOTLOADER \n");
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);
  TEST_ASSERT_FALSE(hal_mock_bootloader_was_requested());

  performAuth();
  response = sendSerialLine("SC_REBOOT_BOOTLOADER \n");
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);
  TEST_ASSERT_FALSE(hal_mock_bootloader_was_requested());
}

void test_authenticated_reboot_replies_before_deferred_bootloader_entry(void) {
  performAuth();

  const char *response = sendSerialLine("SC_REBOOT_BOOTLOADER\n");
  TEST_ASSERT_EQUAL_STRING("SC_OK REBOOT", response);
  TEST_ASSERT_TRUE(hal_mock_bootloader_was_requested());

  static uint8_t tx[512];
  hal_mock_bootloader_reset_flag();
  TEST_ASSERT_EQUAL(HAL_OK, hal_serial_buffered_init(tx, sizeof(tx)));
  response = sendSerialLine("SC_REBOOT_BOOTLOADER\n");
  TEST_ASSERT_EQUAL_STRING("", response);
  TEST_ASSERT_FALSE(hal_mock_bootloader_was_requested());
  hal_mock_serial_set_tx_limit(0U);
  size_t written = 0U;
  TEST_ASSERT_EQUAL(HAL_EAGAIN, hal_serial_buffered_poll(sizeof(tx), &written));
  configSessionTick();
  TEST_ASSERT_FALSE(hal_mock_bootloader_was_requested());
  hal_mock_serial_set_tx_limit(SIZE_MAX);
  TEST_ASSERT_EQUAL(HAL_OK, hal_serial_buffered_poll(sizeof(tx), &written));
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_serial_last_line(), ",SC_OK REBOOT*"));
  configSessionTick();
  TEST_ASSERT_EQUAL(HAL_OK, hal_serial_buffered_init(NULL, 0U));
  TEST_ASSERT_TRUE(hal_mock_bootloader_was_requested());
}

void test_framed_non_sc_payload_is_forwarded_to_pid_fallback(void) {
  const char *response = sendSerialLine("PID_KP 12\n");
  TEST_ASSERT_EQUAL_STRING("", response);
  TEST_ASSERT_EQUAL_UINT(1u, test_stubs_forwarded_serial_count());
  TEST_ASSERT_EQUAL_STRING("PID_KP 12",
                           test_stubs_last_forwarded_serial_line());
}

void test_non_framed_lines_are_silently_discarded(void) {
  /* Plain-text input has no place in the framed-only protocol. The HAL
   * session must silently drop it without invoking the unknown-line
   * handler or producing any reply. */
  const char *response = sendRawSerialLine("WHAT\n");
  TEST_ASSERT_EQUAL_STRING("", response);
  TEST_ASSERT_EQUAL_UINT(0u, test_stubs_forwarded_serial_count());
  TEST_ASSERT_FALSE(configSessionActive());

  /* A line that contains the frame sentinel as a substring (e.g. inside
   * a debug log) must also be ignored - only lines that *start* with
   * `$SC,` are accepted. */
  const char *response2 = sendRawSerialLine("[INFO] saw $SC,1,HELLO*00\n");
  TEST_ASSERT_EQUAL_STRING("", response2);
  TEST_ASSERT_FALSE(configSessionActive());
}

/* ------------------------------------------------------------------ */
/* Wire-framing tests: $SC,<seq>,<payload>*<crc8>\n with CRC-8/CCITT. */
/* ------------------------------------------------------------------ */

void test_framed_hello_responds_with_same_seq_and_valid_crc(void) {
  char frame[160];
  buildFrame(7u, "HELLO", frame, sizeof(frame));

  const char *response = sendRawSerialLine(frame);
  TEST_ASSERT_NOT_NULL(response);
  TEST_ASSERT_EQUAL_STRING_LEN("$SC,7,", response, 6);
  TEST_ASSERT_NOT_NULL(strstr(response, "OK HELLO"));
  TEST_ASSERT_NOT_NULL(strstr(response, "module=" SC_MODULE_TOKEN_ECU));

  /* Validate CRC of the response over the bytes between '$' and '*'. */
  const char *star = strrchr(response, '*');
  TEST_ASSERT_NOT_NULL(star);
  const size_t body_len = (size_t)(star - (response + 1));
  const uint8_t expected = refCrc8(response + 1, body_len);
  unsigned actual = 0u;
  TEST_ASSERT_EQUAL_INT(1, sscanf(star + 1, "%2x", &actual));
  TEST_ASSERT_EQUAL_UINT(expected, (uint8_t)actual);
}

void test_framed_request_with_bad_crc_is_silently_dropped(void) {
  char frame[160];
  buildFrame(11u, "HELLO", frame, sizeof(frame));
  /* Corrupt the CRC by flipping the low nibble. */
  char *star = strrchr(frame, '*');
  TEST_ASSERT_NOT_NULL(star);
  char *low = star + 2;
  *low = (char)((*low == '0') ? '1' : '0');

  const char *response = sendRawSerialLine(frame);
  TEST_ASSERT_EQUAL_STRING("", response);
  TEST_ASSERT_EQUAL_UINT(0u, test_stubs_forwarded_serial_count());
  TEST_ASSERT_FALSE(configSessionActive());
}

void test_framed_command_after_framed_hello_preserves_seq(void) {
  char hello_frame[160];
  buildFrame(100u, "HELLO", hello_frame, sizeof(hello_frame));
  const char *hello_response = sendRawSerialLine(hello_frame);
  TEST_ASSERT_NOT_NULL(hello_response);
  TEST_ASSERT_EQUAL_STRING_LEN("$SC,100,", hello_response, 8);

  char meta_frame[160];
  buildFrame(101u, "SC_GET_META", meta_frame, sizeof(meta_frame));
  const char *meta_response = sendRawSerialLine(meta_frame);
  TEST_ASSERT_NOT_NULL(meta_response);
  TEST_ASSERT_EQUAL_STRING_LEN("$SC,101,", meta_response, 8);
  TEST_ASSERT_NOT_NULL(strstr(meta_response, "SC_OK META"));
  TEST_ASSERT_NOT_NULL(strstr(meta_response, "module=" SC_MODULE_TOKEN_ECU));
}

/* ------------------------------------------------------------------ */
/* Phase 8.3: SET_PARAM / COMMIT_PARAMS / REVERT_PARAMS over the wire. */
/* ------------------------------------------------------------------ */

void test_sc_set_param_rejects_without_auth(void) {
  performHello();
  /* No AUTH_PROVE. */
  const char *response =
      sendSerialLine("SC_SET_PARAM fan_coolant_start_c 110\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_NOT_AUTHORIZED"));
  /* Active untouched. */
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_START, ecuParamsFanCoolantStart());
}

void test_sc_commit_params_rejects_without_auth(void) {
  performHello();
  const char *response = sendSerialLine("SC_COMMIT_PARAMS\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_NOT_AUTHORIZED"));
}

void test_sc_commit_with_trailing_space_stays_unknown_across_auth(void) {
  performHello();
  const char *response = sendSerialLine("SC_COMMIT_PARAMS \n");
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);

  performAuth();
  response = sendSerialLine("SC_COMMIT_PARAMS \n");
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_START, ecuParamsFanCoolantStart());
}

void test_sc_revert_params_rejects_without_auth(void) {
  performHello();
  const char *response = sendSerialLine("SC_REVERT_PARAMS\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_NOT_AUTHORIZED"));
}

void test_sc_set_param_writes_only_staging_after_auth(void) {
  performAuth();

  const char *response =
      sendSerialLine("SC_SET_PARAM fan_coolant_start_c 110\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_OK PARAM_SET"));
  TEST_ASSERT_NOT_NULL(strstr(response, "id=fan_coolant_start_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "staged=110"));
  /* Active still at default until COMMIT. */
  char activeFragment[32];
  snprintf(activeFragment, sizeof(activeFragment), "active=%d", TEMP_FAN_START);
  TEST_ASSERT_NOT_NULL(strstr(response, activeFragment));
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_START, ecuParamsFanCoolantStart());
}

void test_sc_set_param_rejects_out_of_range(void) {
  performAuth();

  const char *response =
      sendSerialLine("SC_SET_PARAM fan_coolant_start_c 200\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_BAD_REQUEST"));
  TEST_ASSERT_NOT_NULL(strstr(response, "out_of_range"));
  TEST_ASSERT_NOT_NULL(strstr(response, "id=fan_coolant_start_c"));
  TEST_ASSERT_NOT_NULL(strstr(response, "min=70"));
  TEST_ASSERT_NOT_NULL(strstr(response, "max=130"));
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_START, ecuParamsFanCoolantStart());
}

void test_sc_set_param_rejects_unknown_id(void) {
  performAuth();

  const char *response = sendSerialLine("SC_SET_PARAM nope 0\n");
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_INVALID_PARAM_ID"));
  TEST_ASSERT_NOT_NULL(strstr(response, "id=nope"));
}

void test_sc_commit_persists_blob_and_updates_active(void) {
  performAuth();

  /* Step the staged value away from the default. */
  (void)sendSerialLine("SC_SET_PARAM fan_coolant_start_c 109\n");

  const char *commitReply = sendSerialLine("SC_COMMIT_PARAMS\n");
  TEST_ASSERT_NOT_NULL(strstr(commitReply, "SC_OK PARAMS_COMMITTED"));
  TEST_ASSERT_NOT_NULL(strstr(commitReply, "count=6"));
  /* Active mirror reflects the new value immediately. */
  TEST_ASSERT_EQUAL_INT16(109, ecuParamsFanCoolantStart());

  /* Reset runtime state and reload from KV: the persisted blob must
   * round-trip the new value. */
  ecuParamsResetRuntimeStateForTest();
  ecuParamsInit();
  TEST_ASSERT_EQUAL_INT16(109, ecuParamsFanCoolantStart());
}

void test_sc_commit_fails_on_hysteresis_rule(void) {
  performAuth();

  /* fan_coolant_stop_c >= fan_coolant_start_c violates hysteresis. */
  (void)sendSerialLine("SC_SET_PARAM fan_coolant_stop_c 110\n");

  const char *commitReply = sendSerialLine("SC_COMMIT_PARAMS\n");
  TEST_ASSERT_NOT_NULL(strstr(commitReply, "SC_COMMIT_FAILED"));
  TEST_ASSERT_NOT_NULL(strstr(commitReply, "reason=fan_coolant_hysteresis"));
  /* Active and persisted state untouched. */
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_STOP, ecuParamsFanCoolantStop());
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_START, ecuParamsFanCoolantStart());
}

void test_sc_revert_restores_staging_from_active(void) {
  performAuth();

  /* Mutate staging away from active, REVERT, then COMMIT - the blob
   * must reflect the original defaults rather than the staged 110. */
  (void)sendSerialLine("SC_SET_PARAM fan_coolant_start_c 110\n");
  const char *revertReply = sendSerialLine("SC_REVERT_PARAMS\n");
  TEST_ASSERT_NOT_NULL(strstr(revertReply, "SC_OK PARAMS_REVERTED"));

  const char *commitReply = sendSerialLine("SC_COMMIT_PARAMS\n");
  TEST_ASSERT_NOT_NULL(strstr(commitReply, "SC_OK PARAMS_COMMITTED"));

  ecuParamsResetRuntimeStateForTest();
  ecuParamsInit();
  /* If revert had failed, the blob would carry 110. */
  TEST_ASSERT_EQUAL_INT16(TEMP_FAN_START, ecuParamsFanCoolantStart());
}

void test_sc_set_param_rejects_malformed_payload(void) {
  performAuth();

  /* Missing value. */
  const char *missingValue =
      sendSerialLine("SC_SET_PARAM fan_coolant_start_c\n");
  TEST_ASSERT_NOT_NULL(strstr(missingValue, "SC_BAD_REQUEST"));

  /* Non-numeric value. */
  const char *badValue =
      sendSerialLine("SC_SET_PARAM fan_coolant_start_c xyz\n");
  TEST_ASSERT_NOT_NULL(strstr(badValue, "SC_BAD_REQUEST"));
  TEST_ASSERT_NOT_NULL(strstr(badValue, "value_not_int16"));

  /* Out of int16 domain. */
  const char *outOfDomain =
      sendSerialLine("SC_SET_PARAM fan_coolant_start_c 70000\n");
  TEST_ASSERT_NOT_NULL(strstr(outOfDomain, "SC_BAD_REQUEST"));
  TEST_ASSERT_NOT_NULL(strstr(outOfDomain, "value_not_int16"));
}

void test_sc_writes_wait_for_parameter_storage_recovery(void) {
  performAuth();
  TEST_ASSERT_EQUAL_INT(HAL_OK, ecuParamsPersist(ecuParamsActive()));
  ecuParamsResetRuntimeStateForTest();
  hal_mock_eeprom_set_io_status(HAL_EIO);
  ecuParamsInit();

  const char *blocked = sendSerialLine("SC_SET_PARAM nominal_rpm 900\n");
  TEST_ASSERT_EQUAL_STRING("SC_NOT_READY STORAGE_RECOVERY", blocked);

  hal_mock_eeprom_set_io_status(HAL_OK);
  hal_mock_advance_millis(1000u);
  ecuParamsPoll();
  const char *accepted = sendSerialLine("SC_SET_PARAM nominal_rpm 900\n");
  TEST_ASSERT_NOT_NULL(strstr(accepted, "SC_OK PARAM_SET"));
}

void test_session_end_is_reported_to_the_test_registry(void) {
  performHello();
  const unsigned before = test_stubs_session_ended_count();
  configSessionTick(); // an idle poll ends nothing
  TEST_ASSERT_EQUAL_UINT(before, test_stubs_session_ended_count());

  // A second HELLO keeps the session open, and a configurator test goes on:
  // the host starts every authentication, Skip and Stop included, with one.
  performHello();
  TEST_ASSERT_EQUAL_UINT(before, test_stubs_session_ended_count());

  const char *response = sendSerialLine("SC_BYE\n");
  TEST_ASSERT_NOT_NULL(response);
  TEST_ASSERT_NOT_NULL(strstr(response, "SC_OK BYE"));
  TEST_ASSERT_FALSE(configSessionActive());
  TEST_ASSERT_EQUAL_UINT(before + 1u, test_stubs_session_ended_count());

  // Reported once per session, not on every idle poll.
  configSessionTick();
  TEST_ASSERT_EQUAL_UINT(before + 1u, test_stubs_session_ended_count());

  // SC_BYE and the next HELLO drained by one poll: a session is active before
  // and after it, yet the one before has ended.
  performHello();
  const uint32_t owner = configSessionId();
  (void)sendTwoLinesInOnePoll("SC_BYE", "HELLO");
  TEST_ASSERT_TRUE(configSessionActive());
  TEST_ASSERT_NOT_EQUAL(owner, configSessionId());
  TEST_ASSERT_EQUAL_UINT(before + 2u, test_stubs_session_ended_count());
}

void test_test_commands_are_absent_without_the_test_registry(void) {
  // This build links no functional tests, like a production image with no
  // test operations: the configurator reads the command as unsupported.
  performHello();
  const char *response = sendSerialLine("SC_TEST_LIST\n");
  TEST_ASSERT_NOT_NULL(response);
  TEST_ASSERT_EQUAL_STRING("SC_UNKNOWN_CMD", response);
}

static VP37InitStatus s_vp37InitResult;

/* Stands in for the calibration. The feedback always holds a stroke; only a
 * start that succeeds installs it, as reused from flash. */
static VP37InitStatus scriptedVp37Init(VP37Pump *pump,
                                       const VP37CalibrationStorage *storage) {
  (void)storage;
  const bool started = s_vp37InitResult == VP37_INIT_OK;
  pump->vp37Initialized = started;
  pump->feedback.calibrationDone = started;
  pump->feedback.calibrationSource =
      started ? VP37_CAL_SOURCE_REUSED : VP37_CAL_SOURCE_NONE;
  // The status reports the installed stroke on the sensor scale.
  pump->feedback.calibratedMin = -12;
  pump->feedback.calibratedMax = 8218;
  pump->feedback.referenceRestHz = 34730;
  pump->feedback.referenceTopHz = 26511;
  pump->feedback.referenceFtDeciC = 200;
  VP37_publish(pump);
  return s_vp37InitResult;
}

void test_vp37_calibration_status_reports_the_installed_stroke(void) {
  vp37AdapterResetForTest();
  VP37Pump *pump = &getECUContext()->injectionPump;
  *pump = VP37Pump{};
  pwm_init();
  // The start refuses without the engine speed interrupt and closes the stop
  // valve through the expander; give it both, as the firmware start does.
  initSensors();
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());
  vp37AdapterSetInitForTest(scriptedVp37Init);
  performHello();
  // Core 0 holds the pump until the first attempt ends: no stroke yet.
  TEST_ASSERT_EQUAL_STRING("SC_OK VP37_CAL state=calibrating result=none "
                           "attempts=0 stored=0 source=none",
                           sendSerialLine("SC_VP37_CAL_STATUS\n"));
  // A start that gives up reports no stroke, whatever the feedback holds.
  s_vp37InitResult = VP37_INIT_PID_CREATE_FAILED;
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_EQUAL_STRING("SC_OK VP37_CAL state=stopped result=pid "
                           "attempts=1 stored=0 source=none",
                           sendSerialLine("SC_VP37_CAL_STATUS\n"));
  vp37AdapterResetForTest(); // also forgets the scripted calibration
  vp37AdapterSetInitForTest(scriptedVp37Init);
  *pump = VP37Pump{};
  s_vp37InitResult = VP37_INIT_OK;
  (void)vp37AdapterStartupBegin(pump);
  TEST_ASSERT_EQUAL_STRING("SC_OK VP37_CAL state=ready result=ok attempts=1 "
                           "stored=0 source=reused min=-12 mid=4103 max=8218 "
                           "rest=34730 top=26511 ft_x10=200",
                           sendSerialLine("SC_VP37_CAL_STATUS\n"));
  vp37AdapterSetInitForTest(NULL);
  vp37AdapterResetForTest();
}

int main(void) {
  /* Phase 8.3 brought a production caller of ecuParamsPersist (the
   * SC_COMMIT_PARAMS branch), so KV-backed persistence has to work
   * during these tests. Older tests in this suite never wrote a
   * blob, so the eeprom + kv init calls were unnecessary then.
   * dtcManagerInit additionally invokes hal_kv_init under the hood,
   * which is why test_ecu_params.cpp (the only other suite that
   * exercises persistence) takes the same shape. */
  hal_mock_eeprom_reset();
  hal_eeprom_init(HAL_EEPROM_FLASH, ECU_EEPROM_SIZE_BYTES, 0);
  dtcManagerInit();

  UNITY_BEGIN();

  RUN_TEST(test_sc_get_meta_requires_hello_first);
  RUN_TEST(test_sc_get_meta_returns_sc_ok_with_identity_fields);
  RUN_TEST(test_sc_get_meta_with_trailing_space_returns_unknown);
  RUN_TEST(test_sc_get_param_list_returns_all_known_ids);
  RUN_TEST(test_sc_get_param_returns_value_and_bounds);
  RUN_TEST(test_sc_get_param_rejects_unknown_parameter);
  RUN_TEST(test_sc_get_param_requires_argument);
  RUN_TEST(test_sc_unknown_command_returns_sc_unknown_cmd);
  RUN_TEST(test_sc_get_values_returns_snapshot);
  RUN_TEST(test_reboot_before_hello_preserves_not_authorized_reply);
  RUN_TEST(test_reboot_with_trailing_space_stays_unknown_and_never_reboots);
  RUN_TEST(test_authenticated_reboot_replies_before_deferred_bootloader_entry);
  RUN_TEST(test_framed_non_sc_payload_is_forwarded_to_pid_fallback);
  RUN_TEST(test_non_framed_lines_are_silently_discarded);
  RUN_TEST(test_framed_hello_responds_with_same_seq_and_valid_crc);
  RUN_TEST(test_framed_request_with_bad_crc_is_silently_dropped);
  RUN_TEST(test_framed_command_after_framed_hello_preserves_seq);

  /* Phase 8.3 - auth-gated SET / COMMIT / REVERT. */
  RUN_TEST(test_sc_set_param_rejects_without_auth);
  RUN_TEST(test_sc_commit_params_rejects_without_auth);
  RUN_TEST(test_sc_commit_with_trailing_space_stays_unknown_across_auth);
  RUN_TEST(test_sc_revert_params_rejects_without_auth);
  RUN_TEST(test_sc_set_param_writes_only_staging_after_auth);
  RUN_TEST(test_sc_set_param_rejects_out_of_range);
  RUN_TEST(test_sc_set_param_rejects_unknown_id);
  RUN_TEST(test_sc_commit_persists_blob_and_updates_active);
  RUN_TEST(test_sc_commit_fails_on_hysteresis_rule);
  RUN_TEST(test_sc_revert_restores_staging_from_active);
  RUN_TEST(test_sc_set_param_rejects_malformed_payload);
  RUN_TEST(test_sc_writes_wait_for_parameter_storage_recovery);
  RUN_TEST(test_session_end_is_reported_to_the_test_registry);
  RUN_TEST(test_test_commands_are_absent_without_the_test_registry);
  RUN_TEST(test_vp37_calibration_status_reports_the_installed_stroke);

  return UNITY_END();
}
