/*
 * Mock ECU or Clocks for host tests; see sc_mock_ecu.h.
 */

#include "sc_mock_ecu.h"

#include "sc_protocol.h"

#include <stdio.h>
#include <string.h>

MockEcu s_ecu;

void sc_mock_ecu_reset(void) {
  memset(&s_ecu, 0, sizeof(s_ecu));
  s_ecu.tests_compiled = true;
  s_ecu.cyclic_passes = 4;
  s_ecu.step_ms = 2000;
  s_ecu.status_reply = "SC_OK TEST_STATUS state=idle runs=0";
  s_ecu.vp37_compiled = true;
  s_ecu.vp37_status_reply = MOCK_VP37_READY;
}

static bool mock_list(void *ctx, ScTransportCandidateList *list, char *err,
                      size_t err_size) {
  (void)ctx;
  (void)err;
  (void)err_size;
  list->count = 1u;
  list->truncated = false;
  (void)snprintf(list->paths[0], sizeof(list->paths[0]), "%s", MOCK_PATH);
  return true;
}

static bool mock_resolve(void *ctx, const char *candidate, char *out,
                         size_t out_size, char *err, size_t err_size) {
  (void)ctx;
  (void)err;
  (void)err_size;
  (void)snprintf(out, out_size, "%s", candidate);
  return true;
}

static const char *module_token(void) {
  return s_ecu.clocks ? SC_MODULE_TOKEN_CLOCKS : SC_MODULE_TOKEN_ECU;
}

/* Tests of the mocked module, in catalog order. */
static const char *const k_ecu_tests[] = {"pot", "cyclic"};
static const char *const k_clocks_tests[] = {
    SC_TEST_NAME_CHARGE, SC_TEST_NAME_OIL, SC_TEST_NAME_RPM, SC_TEST_NAME_SPEED,
    SC_TEST_NAME_BUZZER};

static bool has_test(const char *name) {
  const char *const *tests = s_ecu.clocks ? k_clocks_tests : k_ecu_tests;
  const size_t count = s_ecu.clocks
                           ? sizeof(k_clocks_tests) / sizeof(k_clocks_tests[0])
                           : sizeof(k_ecu_tests) / sizeof(k_ecu_tests[0]);
  for (size_t i = 0u; i < count; ++i) {
    if (strcmp(tests[i], name) == 0) {
      return true;
    }
  }
  return false;
}

static bool mock_hello(void *ctx, const char *path, char *response,
                       size_t response_size, char *err, size_t err_size) {
  (void)ctx;
  (void)path;
  (void)err;
  (void)err_size;
  s_ecu.authenticated = false; /* HELLO opens a new, unauthenticated session */
  (void)snprintf(response, response_size,
                 "OK HELLO module=%s proto=1 session=7 fw=v1 build=b1 "
                 "uid=E661A4D1234567AB",
                 module_token());
  return true;
}

static void reply(char *response, size_t size, const char *text) {
  (void)snprintf(response, size, "%s", text);
}

/** @brief Authenticated command: false (and the refusal) when not. */
static bool gate(char *response, size_t size) {
  if (!s_ecu.authenticated) {
    reply(response, size, SC_STATUS_NOT_AUTHORIZED);
    return false;
  }
  return true;
}

/** @brief One queued request: BUSY while the mock slot is still full. */
static bool take_request(char *response, size_t size) {
  if (s_ecu.busy_replies != 0u) {
    s_ecu.busy_replies--;
    reply(response, size, SC_REPLY_NOT_READY_BUSY);
    return false;
  }
  return true;
}

/** @brief The SC_VP37_CAL_* commands; false when @p command is another one
 *         or the read fails on the transport (@p handled tells which). */
static bool vp37_command(const char *command, char *response, size_t size,
                         char *err, size_t err_size, bool *handled) {
  *handled = true;
  if (strcmp(command, SC_CMD_VP37_CAL_STATUS) == 0) {
    s_ecu.vp37_status_reads++;
    if (s_ecu.vp37_silent_polls != 0u) {
      s_ecu.vp37_silent_polls--;
      (void)snprintf(err, err_size, "timeout waiting for the reply");
      return false;
    }
    if (s_ecu.vp37_calibrating_polls != 0u) {
      s_ecu.vp37_calibrating_polls--;
      reply(response, size, MOCK_VP37_CALIBRATING);
    } else {
      reply(response, size, s_ecu.vp37_status_reply);
    }
  } else if (strcmp(command, SC_CMD_VP37_CAL_CLEAR) == 0) {
    if (!gate(response, size)) {
      return true;
    }
    if (s_ecu.engine_running) {
      reply(response, size, SC_REPLY_NOT_READY_ENGINE_RUNNING);
    } else if (s_ecu.vp37_storage_fails) {
      reply(response, size, SC_REPLY_NOT_READY_STORAGE_FAILED);
    } else {
      s_ecu.vp37_clears++;
      reply(response, size, SC_REPLY_VP37_CAL_CLEAR);
    }
  } else if (strcmp(command, SC_CMD_VP37_CAL_RUN) == 0) {
    if (!gate(response, size)) {
      return true;
    }
    if (s_ecu.engine_running) {
      reply(response, size, SC_REPLY_NOT_READY_ENGINE_RUNNING);
    } else if (s_ecu.vp37_busy) {
      reply(response, size, SC_REPLY_NOT_READY_BUSY);
    } else {
      s_ecu.vp37_runs++;
      reply(response, size, SC_REPLY_VP37_CAL_RUN);
    }
  } else {
    *handled = false;
  }
  return true;
}

static bool mock_command(void *ctx, const char *path, const char *command,
                         char *response, size_t size, char *err,
                         size_t err_size) {
  (void)ctx;
  (void)path;
  s_ecu.sent++;
  if (!s_ecu.clocks && s_ecu.vp37_compiled) {
    bool handled = false;
    const bool ok =
        vp37_command(command, response, size, err, err_size, &handled);
    if (handled) {
      return ok;
    }
  }
  if (strcmp(command, SC_CMD_GET_META) == 0) {
    (void)snprintf(response, size,
                   "SC_OK META module=%s proto=1 session=7 fw=v1 build=b1 "
                   "uid=E661A4",
                   module_token());
    return true;
  }
  if (strcmp(command, SC_CMD_AUTH_BEGIN) == 0) {
    reply(response, size,
          "SC_OK AUTH_CHALLENGE 101112131415161718191a1b1c1d1e1f");
    return true;
  }
  if (strncmp(command, SC_CMD_AUTH_PROVE " ", 14u) == 0) {
    s_ecu.authenticated = true;
    reply(response, size, SC_REPLY_AUTH_OK);
    return true;
  }
  if (!s_ecu.tests_compiled) {
    reply(response, size, SC_STATUS_UNKNOWN_CMD);
    return true;
  }
  if (strcmp(command, SC_CMD_TEST_LIST) == 0) {
    reply(response, size,
          s_ecu.production ? "SC_OK TEST_LIST count=0 names="
          : s_ecu.clocks
              ? "SC_OK TEST_LIST count=5 names=charge,oil,rpm,speed,buzzer"
              : "SC_OK TEST_LIST count=2 names=pot,cyclic");
  } else if (s_ecu.clocks && strncmp(command, SC_CMD_TEST_INFO " ", 13u) == 0 &&
             has_test(command + 13)) {
    /* The step time belongs to every test and is listed under each. */
    (void)snprintf(response, size,
                   "SC_OK TEST_INFO name=%s seq=1 params=step_ms",
                   command + 13);
  } else if (s_ecu.clocks &&
             strcmp(command, SC_CMD_TEST_PARAM " step_ms") == 0) {
    (void)snprintf(response, size,
                   "SC_OK TEST_PARAM id=step_ms test=all value=%ld min=1200 "
                   "max=10000 default=2000 unit=ms",
                   (long)s_ecu.step_ms);
  } else if (strcmp(command, SC_CMD_TEST_INFO " cyclic") == 0) {
    reply(response, size,
          "SC_OK TEST_INFO name=cyclic seq=1 "
          "params=cyclic_passes,cyclic_cycles");
  } else if (strcmp(command, SC_CMD_TEST_INFO " pot") == 0) {
    /* Parameters left out: the catalog must take a test without any. */
    reply(response, size, "SC_OK TEST_INFO name=pot seq=0 params=");
  } else if (strcmp(command, SC_CMD_TEST_PARAM " cyclic_passes") == 0) {
    (void)snprintf(response, size,
                   "SC_OK TEST_PARAM id=cyclic_passes test=cyclic value=%ld "
                   "min=1 max=100 default=4 unit=count",
                   (long)s_ecu.cyclic_passes);
  } else if (strcmp(command, SC_CMD_TEST_PARAM " cyclic_cycles") == 0) {
    reply(response, size,
          "SC_OK TEST_PARAM id=cyclic_cycles test=cyclic value=6 min=1 "
          "max=50 default=6 unit=count");
  } else if (strcmp(command, SC_CMD_TEST_STATUS) == 0) {
    reply(response, size, s_ecu.status_reply);
  } else if (strncmp(command, SC_CMD_TEST_SET " ", 12u) == 0) {
    if (!gate(response, size)) {
      return true;
    }
    char id[32] = {0};
    long value = 0;
    const char *known = s_ecu.clocks ? "step_ms" : "cyclic_passes";
    const long min = s_ecu.clocks ? 1200 : 1;
    const long max = s_ecu.clocks ? 10000 : 100;
    if (sscanf(command + 12, "%31s %ld", id, &value) != 2 ||
        strcmp(id, known) != 0) {
      (void)snprintf(response, size, "SC_INVALID_PARAM_ID id=%s", id);
    } else if (value < min || value > max) {
      (void)snprintf(response, size,
                     "SC_BAD_REQUEST out_of_range id=%s min=%ld max=%ld", id,
                     min, max);
    } else {
      *(s_ecu.clocks ? &s_ecu.step_ms : &s_ecu.cyclic_passes) = (int32_t)value;
      s_ecu.sets++;
      (void)snprintf(s_ecu.last_set, sizeof(s_ecu.last_set), "%s %ld", id,
                     value);
      (void)snprintf(response, size, "SC_OK TEST_SET id=%s value=%ld", id,
                     value);
    }
  } else if (strncmp(command, SC_CMD_TEST_RUN " ", 12u) == 0) {
    const char *name = command + 12;
    if (!gate(response, size)) {
      return true;
    }
    if (!has_test(name) && strcmp(name, SC_TEST_SEQUENCE) != 0) {
      (void)snprintf(response, size, "SC_BAD_REQUEST unknown_test name=%s",
                     name);
    } else if (s_ecu.engine_running) {
      reply(response, size, SC_REPLY_NOT_READY_ENGINE_RUNNING);
    } else if (take_request(response, size)) {
      (void)snprintf(s_ecu.last_run, sizeof(s_ecu.last_run), "%s", name);
      (void)snprintf(response, size, "SC_OK TEST_RUN name=%s", name);
    }
  } else if (strcmp(command, SC_CMD_TEST_STOP) == 0) {
    if (gate(response, size) && take_request(response, size)) {
      s_ecu.stops++;
      reply(response, size, SC_REPLY_TEST_STOP);
    }
  } else if (strcmp(command, SC_CMD_TEST_SKIP) == 0) {
    if (gate(response, size) && take_request(response, size)) {
      s_ecu.skips++;
      reply(response, size, SC_REPLY_TEST_SKIP);
    }
  } else {
    reply(response, size, SC_STATUS_UNKNOWN_CMD);
  }
  return true;
}

const ScTransportOps k_mock_ecu_ops = {
    .list_candidates = mock_list,
    .resolve_device_path = mock_resolve,
    .send_hello = mock_hello,
    .send_sc_command = mock_command,
};

size_t sc_mock_ecu_module_index(void) { return s_ecu.clocks ? 1u : 0u; }

/** @brief Core with the mock detected at its module index. */
bool sc_mock_ecu_detected_core(ScCore *core) {
  sc_core_init(core);
  ScTransport transport;
  sc_transport_init_custom(&transport, &k_mock_ecu_ops, NULL);
  sc_core_set_transport(core, &transport);
  char log[2048] = {0};
  sc_core_detect_modules(core, log, sizeof(log));
  const ScModuleStatus *module =
      sc_core_module_status(core, sc_mock_ecu_module_index());
  return module != NULL && module->detected;
}
