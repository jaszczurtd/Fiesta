/*
 * Host side of the ECU's VP37 calibration: status decoding, the two
 * authenticated actions and the wait after a forced run, against a mock ECU
 * that answers the SC_VP37_CAL_* commands the way the firmware does
 * (sc_command_handlers.c).
 */

#include "sc_core.h"
#include "sc_mock_ecu.h"
#include "sc_protocol.h"
#include "sc_test_transport.h"
#include "sc_transport.h"
#include "sc_vp37_cal.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_ASSERT(cond, msg)                                                 \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL: %s - %s (line %d)\n", __func__, (msg), __LINE__); \
      return 1;                                                                \
    }                                                                          \
  } while (0)

#define TEST_ASSERT_STR(got, want, msg)                                        \
  do {                                                                         \
    if (strcmp((got), (want)) != 0) {                                          \
      fprintf(stderr, "FAIL: %s - %s (line %d): got '%s', want '%s'\n",        \
              __func__, (msg), __LINE__, (got), (want));                       \
      return 1;                                                                \
    }                                                                          \
  } while (0)

static bool parse(const char *details, ScVp37CalStatus *status, char *error,
                  size_t error_size) {
  const ScCommandResult result =
      sc_test_ok_result(SC_REPLY_TAG_VP37_CAL, details);
  return sc_vp37_cal_parse_status(&result, status, error, error_size);
}

/* ── Parser ─────────────────────────────────────────────────────────────── */

static int test_status_decodes_the_stroke_and_the_reference(void) {
  ScVp37CalStatus status;
  char error[256] = {0};
  TEST_ASSERT(parse("state=ready result=ok attempts=2 stored=1 source=reused "
                    "min=-12 mid=388 max=789 rest=-15 top=786 ft_x10=-54",
                    &status, error, sizeof(error)),
              error);
  TEST_ASSERT(status.supported, "supported");
  TEST_ASSERT(status.state == SC_VP37_CAL_READY, "ready");
  TEST_ASSERT_STR(status.result, SC_VP37_CAL_RESULT_OK, "result");
  TEST_ASSERT(status.attempts == 2u, "attempts");
  TEST_ASSERT(status.stored, "stored");
  TEST_ASSERT_STR(status.source, SC_VP37_CAL_SOURCE_REUSED, "source");
  TEST_ASSERT(status.axis_valid, "stroke");
  TEST_ASSERT(status.min_hz == -12 && status.mid_hz == 388 &&
                  status.max_hz == 789,
              "stroke values, the bottom below zero");
  TEST_ASSERT(status.reference_valid, "reference");
  TEST_ASSERT(status.rest_hz == -15 && status.top_hz == 786 &&
                  status.ft_x10 == -54,
              "reference values, a cold fuel temperature");
  return 0;
}

static int test_status_without_a_stroke_or_reference(void) {
  ScVp37CalStatus status;
  char error[256] = {0};
  TEST_ASSERT(parse("state=stopped result=failed attempts=3 stored=0 "
                    "source=none",
                    &status, error, sizeof(error)),
              error);
  TEST_ASSERT(status.state == SC_VP37_CAL_STOPPED, "stopped");
  TEST_ASSERT(!status.stored, "nothing stored");
  TEST_ASSERT(!status.axis_valid && !status.reference_valid, "no values");

  /* A measured stroke has no reference; a missing value voids its group. */
  TEST_ASSERT(parse("state=ready result=ok attempts=1 stored=0 "
                    "source=measured min=4 mid=400 max=796 rest=1 top=2",
                    &status, error, sizeof(error)),
              error);
  TEST_ASSERT(status.axis_valid, "measured stroke");
  TEST_ASSERT(!status.reference_valid, "two of three reference values");
  TEST_ASSERT(parse("state=ready result=ok attempts=1 stored=1 "
                    "source=reused min=4 max=796 rest=1 top=2 ft_x10=250",
                    &status, error, sizeof(error)),
              error);
  TEST_ASSERT(!status.axis_valid, "two of three stroke values");
  TEST_ASSERT(status.reference_valid, "complete reference");
  return 0;
}

static int test_status_takes_new_keys_and_rejects_bad_ones(void) {
  ScVp37CalStatus status;
  char error[256] = {0};
  TEST_ASSERT(parse("state=calibrating result=none attempts=0 stored=1 "
                    "source=none future=7 phase=sweep",
                    &status, error, sizeof(error)),
              "keys of a newer firmware are skipped");
  TEST_ASSERT(status.state == SC_VP37_CAL_CALIBRATING, "calibrating");

  static const char *const k_bad[] = {
      "result=ok source=none",                         /* no state */
      "state=ready source=none",                       /* no result */
      "state=ready result=ok",                         /* no source */
      "state=warming result=ok source=none",           /* unknown state */
      "state=ready result=ok source=none stored=2",    /* stored not 0/1 */
      "state=ready result=ok source=none attempts=-1", /* negative count */
      "state=ready result=ok source=none min=1x",      /* not a number */
      "state=ready result=ok source=none max=",        /* empty value */
      "state=ready result=ok source=none =3",          /* empty key */
  };
  for (size_t i = 0u; i < sizeof(k_bad) / sizeof(k_bad[0]); ++i) {
    error[0] = '\0';
    TEST_ASSERT(!parse(k_bad[i], &status, error, sizeof(error)), k_bad[i]);
    TEST_ASSERT(error[0] != '\0', "the reason is given");
    TEST_ASSERT(!status.supported, "nothing half-decoded");
  }

  const ScCommandResult other =
      sc_test_ok_result(SC_REPLY_TAG_TEST_STATUS, "state=idle runs=0");
  TEST_ASSERT(!sc_vp37_cal_parse_status(&other, &status, error, sizeof(error)),
              "another reply");
  TEST_ASSERT(!sc_vp37_cal_parse_status(NULL, &status, error, sizeof(error)),
              "no reply");
  return 0;
}

/* ── Reads through the core ─────────────────────────────────────────────── */

static int test_status_read_and_older_firmware(void) {
  sc_mock_ecu_reset();
  ScCore core;
  TEST_ASSERT(sc_mock_ecu_detected_core(&core), "detected");
  ScVp37CalStatus status;
  char error[256] = {0};
  TEST_ASSERT(sc_vp37_cal_get_status(&core, sc_mock_ecu_module_index(), &status,
                                     error, sizeof(error)),
              error);
  TEST_ASSERT(status.supported && status.state == SC_VP37_CAL_READY, "ready");
  TEST_ASSERT(status.max_hz == 789, "stroke");

  s_ecu.vp37_compiled = false;
  TEST_ASSERT(sc_vp37_cal_get_status(&core, sc_mock_ecu_module_index(), &status,
                                     error, sizeof(error)),
              "an older ECU reads without error");
  TEST_ASSERT(!status.supported, "but reports nothing");

  sc_mock_ecu_reset();
  s_ecu.clocks = true;
  TEST_ASSERT(sc_mock_ecu_detected_core(&core), "Clocks detected");
  TEST_ASSERT(sc_vp37_cal_get_status(&core, sc_mock_ecu_module_index(), &status,
                                     error, sizeof(error)),
              "Clocks answers");
  TEST_ASSERT(!status.supported, "Clocks has no pump");

  sc_mock_ecu_reset();
  TEST_ASSERT(sc_mock_ecu_detected_core(&core), "detected");
  s_ecu.vp37_silent_polls = 1u;
  TEST_ASSERT(!sc_vp37_cal_get_status(&core, sc_mock_ecu_module_index(),
                                      &status, error, sizeof(error)),
              "a transport failure fails the read");
  TEST_ASSERT(!status.supported, "no status");
  return 0;
}

/* ── Actions ────────────────────────────────────────────────────────────── */

static ScTransport mock_transport(void) {
  ScTransport transport;
  sc_transport_init_custom(&transport, &k_mock_ecu_ops, NULL);
  return transport;
}

static int test_actions_need_authentication_and_map_refusals(void) {
  sc_mock_ecu_reset();
  ScTransport transport = mock_transport();
  char error[256] = {0};
  TEST_ASSERT(sc_vp37_cal_clear(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_NOT_AUTHORIZED,
              "clear without authentication");
  TEST_ASSERT(sc_vp37_cal_run(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_NOT_AUTHORIZED,
              "run without authentication");
  TEST_ASSERT(s_ecu.vp37_clears == 0u && s_ecu.vp37_runs == 0u, "nothing done");

  s_ecu.authenticated = true;
  s_ecu.vp37_drive_active = true;
  TEST_ASSERT(sc_vp37_cal_clear(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_BUSY,
              "an active actuator blocks the flash erase");
  TEST_ASSERT(strstr(error, "BUSY") != NULL, "firmware reply kept");
  TEST_ASSERT(s_ecu.vp37_clears == 0u, "reference kept");

  s_ecu.vp37_drive_active = false;
  s_ecu.engine_running = true;
  TEST_ASSERT(sc_vp37_cal_clear(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_BUSY,
              "a turning shaft blocks the erase even with the drive idle");
  TEST_ASSERT(sc_vp37_cal_run(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_OK,
              "a forced run can cut fuel to a running engine");
  s_ecu.engine_running = false;
  TEST_ASSERT(sc_vp37_cal_clear(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_OK,
              "a parked ECU permits an erase with the drive idle");
  TEST_ASSERT(s_ecu.vp37_clears == 1u && s_ecu.vp37_runs == 1u, "both done");

  s_ecu.vp37_storage_fails = true;
  TEST_ASSERT(sc_vp37_cal_clear(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_STORAGE_FAILED,
              "failed flash write");

  /* BUSY names a calibration or a test in progress: one request, no retry. */
  s_ecu.vp37_storage_fails = false;
  s_ecu.vp37_busy = true;
  TEST_ASSERT(sc_vp37_cal_clear(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_BUSY,
              "a calibration or test blocks erasing");
  TEST_ASSERT(s_ecu.vp37_clears == 1u, "no second erase");
  const unsigned sent = s_ecu.sent;
  TEST_ASSERT(sc_vp37_cal_run(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_BUSY,
              "busy");
  TEST_ASSERT(s_ecu.sent == sent + 1u, "not repeated");
  TEST_ASSERT(s_ecu.vp37_runs == 1u, "no second run");

  s_ecu.vp37_compiled = false;
  TEST_ASSERT(sc_vp37_cal_run(&transport, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_UNSUPPORTED,
              "older firmware");

  TEST_ASSERT(sc_vp37_cal_run(NULL, MOCK_PATH, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_NULL_ARG,
              "no transport");
  TEST_ASSERT(sc_vp37_cal_clear(&transport, NULL, error, sizeof(error)) ==
                  SC_VP37_CAL_ACTION_ERR_NULL_ARG,
              "no device path");
  TEST_ASSERT_STR(
      sc_vp37_cal_action_status_name(SC_VP37_CAL_ACTION_ERR_STORAGE_FAILED),
      "storage_failed", "status name");
  return 0;
}

/* ── Wait after a forced run ────────────────────────────────────────────── */

static int test_wait_rides_out_the_silent_ecu_until_it_settles(void) {
  sc_mock_ecu_reset();
  ScCore core;
  TEST_ASSERT(sc_mock_ecu_detected_core(&core), "detected");
  s_ecu.vp37_silent_polls = 1u;
  s_ecu.vp37_calibrating_polls = 1u;
  s_ecu.vp37_status_reply =
      "SC_OK VP37_CAL state=ready result=ok attempts=1 stored=1 "
      "source=learned min=0 mid=401 max=802 rest=0 top=802 ft_x10=231";
  ScVp37CalStatus status;
  char error[256] = {0};
  TEST_ASSERT(sc_vp37_cal_wait(&core, sc_mock_ecu_module_index(), 30000u,
                               &status, error, sizeof(error)),
              error);
  TEST_ASSERT(status.state == SC_VP37_CAL_READY, "settled");
  TEST_ASSERT_STR(status.source, SC_VP37_CAL_SOURCE_LEARNED, "new stroke");
  TEST_ASSERT(s_ecu.vp37_status_reads == 3u,
              "a failed read, a calibrating read, then the result");

  /* A run that gave up settles too: the caller reads why. */
  s_ecu.vp37_status_reply = "SC_OK VP37_CAL state=stopped result=failed "
                            "attempts=3 stored=1 source=none";
  TEST_ASSERT(sc_vp37_cal_wait(&core, sc_mock_ecu_module_index(), 30000u,
                               &status, error, sizeof(error)),
              error);
  TEST_ASSERT(status.state == SC_VP37_CAL_STOPPED, "stopped");
  TEST_ASSERT_STR(status.result, SC_VP37_CAL_RESULT_FAILED, "why");
  return 0;
}

static int test_wait_gives_up_after_its_deadline(void) {
  sc_mock_ecu_reset();
  ScCore core;
  TEST_ASSERT(sc_mock_ecu_detected_core(&core), "detected");
  ScVp37CalStatus status;
  char error[256] = {0};

  s_ecu.vp37_silent_polls = 5u;
  TEST_ASSERT(!sc_vp37_cal_wait(&core, sc_mock_ecu_module_index(), 0u, &status,
                                error, sizeof(error)),
              "silent past the deadline");
  TEST_ASSERT(strstr(error, "timeout waiting") != NULL, "last read error");
  TEST_ASSERT(s_ecu.vp37_status_reads == 1u, "one read for a zero deadline");

  s_ecu.vp37_silent_polls = 0u;
  s_ecu.vp37_calibrating_polls = 5u;
  TEST_ASSERT(!sc_vp37_cal_wait(&core, sc_mock_ecu_module_index(), 0u, &status,
                                error, sizeof(error)),
              "still calibrating past the deadline");
  TEST_ASSERT(strstr(error, "still calibrating") != NULL, "says so");

  s_ecu.vp37_compiled = false;
  TEST_ASSERT(!sc_vp37_cal_wait(&core, sc_mock_ecu_module_index(), 30000u,
                                &status, error, sizeof(error)),
              "nothing to wait for on an older ECU");
  TEST_ASSERT(!status.supported, "unsupported");
  return 0;
}

int main(void) {
  int failures = 0;
  failures += test_status_decodes_the_stroke_and_the_reference();
  failures += test_status_without_a_stroke_or_reference();
  failures += test_status_takes_new_keys_and_rejects_bad_ones();
  failures += test_status_read_and_older_firmware();
  failures += test_actions_need_authentication_and_map_refusals();
  failures += test_wait_rides_out_the_silent_ecu_until_it_settles();
  failures += test_wait_gives_up_after_its_deadline();
  if (failures != 0) {
    fprintf(stderr, "test_sc_vp37_cal: %d test(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  fprintf(stdout, "test_sc_vp37_cal: all tests passed\n");
  return EXIT_SUCCESS;
}
