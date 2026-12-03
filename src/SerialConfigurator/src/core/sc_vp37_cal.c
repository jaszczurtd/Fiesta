/**
 * @file sc_vp37_cal.c
 * @brief Host side of the ECU's VP37 start-up calibration (SC_VP37_CAL_*).
 *
 * The status read goes through the core's command dispatcher, like the other
 * read-only endpoints. The actions go straight to the transport on the
 * device path, like the parameter writes, because they share the session
 * that sc_core_authenticate opened on the same cached port.
 */

#include "sc_vp37_cal.h"

#include <stdio.h>
#include <string.h>

#include "../config.h"
#include "sc_protocol.h"
#include "sc_text.h"
#include "sc_time.h"
#include "sc_transport.h"

/* ── Status ─────────────────────────────────────────────────────────────── */

const char *sc_vp37_cal_state_name(ScVp37CalState state) {
  switch (state) {
  case SC_VP37_CAL_CALIBRATING:
    return SC_VP37_CAL_STATE_CALIBRATING;
  case SC_VP37_CAL_READY:
    return SC_VP37_CAL_STATE_READY;
  case SC_VP37_CAL_STOPPED:
    return SC_VP37_CAL_STATE_STOPPED;
  default:
    return "unknown";
  }
}

static bool parse_state(const char *text, ScVp37CalState *out) {
  static const ScVp37CalState k_states[] = {
      SC_VP37_CAL_CALIBRATING, SC_VP37_CAL_READY, SC_VP37_CAL_STOPPED};
  for (size_t i = 0u; i < sizeof(k_states) / sizeof(k_states[0]); ++i) {
    if (strcmp(text, sc_vp37_cal_state_name(k_states[i])) == 0) {
      *out = k_states[i];
      return true;
    }
  }
  return false;
}

static bool parse_i32(const char *text, int32_t *out) {
  int64_t value = 0;
  if (!sc_text_parse_i64(text, &value) || value < INT32_MIN ||
      value > INT32_MAX) {
    return false;
  }
  *out = (int32_t)value;
  return true;
}

static bool parse_u32(const char *text, uint32_t *out) {
  int64_t value = 0;
  if (!sc_text_parse_i64(text, &value) || value < 0 ||
      value > (int64_t)UINT32_MAX) {
    return false;
  }
  *out = (uint32_t)value;
  return true;
}

/* Keys that must or may come together, as bits of the seen mask. */
enum {
  SEEN_STATE = 1u << 0,
  SEEN_RESULT = 1u << 1,
  SEEN_SOURCE = 1u << 2,
  SEEN_MIN = 1u << 3,
  SEEN_MID = 1u << 4,
  SEEN_MAX = 1u << 5,
  SEEN_REST = 1u << 6,
  SEEN_TOP = 1u << 7,
  SEEN_FT = 1u << 8,
};

static void parse_fail(char *error, size_t error_size, const char *token) {
  char message[128];
  (void)snprintf(message, sizeof(message), "vp37 cal status: bad token '%.64s'",
                 token);
  sc_text_set_error(error, error_size, message);
}

/** @brief Apply one "key=value" pair; false when its value does not parse. */
static bool apply_pair(ScVp37CalStatus *out, const char *key, const char *value,
                       unsigned *seen) {
  const struct {
    const char *key;
    unsigned seen;
    int32_t *slot;
  } k_signed[] = {
      {SC_VP37_CAL_KEY_MIN, SEEN_MIN, &out->min_hz},
      {SC_VP37_CAL_KEY_MID, SEEN_MID, &out->mid_hz},
      {SC_VP37_CAL_KEY_MAX, SEEN_MAX, &out->max_hz},
      {SC_VP37_CAL_KEY_REST, SEEN_REST, &out->rest_hz},
      {SC_VP37_CAL_KEY_TOP, SEEN_TOP, &out->top_hz},
      {SC_VP37_CAL_KEY_FT_X10, SEEN_FT, &out->ft_x10},
  };
  if (strcmp(key, SC_VP37_CAL_KEY_STATE) == 0) {
    *seen |= SEEN_STATE;
    return parse_state(value, &out->state);
  }
  if (strcmp(key, SC_VP37_CAL_KEY_RESULT) == 0) {
    *seen |= SEEN_RESULT;
    sc_text_copy(out->result, sizeof(out->result), value);
    return true;
  }
  if (strcmp(key, SC_VP37_CAL_KEY_SOURCE) == 0) {
    *seen |= SEEN_SOURCE;
    sc_text_copy(out->source, sizeof(out->source), value);
    return true;
  }
  if (strcmp(key, SC_VP37_CAL_KEY_ATTEMPTS) == 0) {
    return parse_u32(value, &out->attempts);
  }
  if (strcmp(key, SC_VP37_CAL_KEY_STORED) == 0) {
    out->stored = strcmp(value, "1") == 0;
    return out->stored || strcmp(value, "0") == 0;
  }
  for (size_t i = 0u; i < sizeof(k_signed) / sizeof(k_signed[0]); ++i) {
    if (strcmp(key, k_signed[i].key) == 0) {
      *seen |= k_signed[i].seen;
      return parse_i32(value, k_signed[i].slot);
    }
  }
  return true; /* A key of a newer firmware. */
}

bool sc_vp37_cal_parse_status(const ScCommandResult *result,
                              ScVp37CalStatus *out, char *error,
                              size_t error_size) {
  if (out == NULL) {
    sc_text_set_error(error, error_size, "null argument");
    return false;
  }
  memset(out, 0, sizeof(*out));
  if (result == NULL) {
    sc_text_set_error(error, error_size, "missing reply");
    return false;
  }
  if (result->status != SC_COMMAND_STATUS_OK ||
      strcmp(result->topic, SC_REPLY_TAG_VP37_CAL) != 0) {
    char message[256];
    (void)snprintf(message, sizeof(message), "expected %s %s, got: %.160s",
                   SC_STATUS_OK, SC_REPLY_TAG_VP37_CAL, result->response);
    sc_text_set_error(error, error_size, message);
    return false;
  }
  unsigned seen = 0u;
  const char *cursor = result->details;
  char token[SC_HELLO_RESPONSE_MAX];
  while (sc_text_next_token(&cursor, token, sizeof(token))) {
    char *equals = strchr(token, '=');
    if (equals == NULL || equals == token || equals[1] == '\0') {
      parse_fail(error, error_size, token);
      return false;
    }
    *equals = '\0';
    if (!apply_pair(out, token, equals + 1, &seen)) {
      *equals = '=';
      parse_fail(error, error_size, token);
      return false;
    }
  }
  const unsigned required = SEEN_STATE | SEEN_RESULT | SEEN_SOURCE;
  if ((seen & required) != required) {
    sc_text_set_error(error, error_size,
                      "vp37 cal status: missing state, result or source");
    return false;
  }
  const unsigned axis = SEEN_MIN | SEEN_MID | SEEN_MAX;
  const unsigned reference = SEEN_REST | SEEN_TOP | SEEN_FT;
  out->axis_valid = (seen & axis) == axis;
  out->reference_valid = (seen & reference) == reference;
  out->supported = true;
  return true;
}

bool sc_vp37_cal_get_status(ScCore *core, size_t module_index,
                            ScVp37CalStatus *out, char *error,
                            size_t error_size) {
  if (out == NULL) {
    sc_text_set_error(error, error_size, "null argument");
    return false;
  }
  memset(out, 0, sizeof(*out));
  char log[SC_RUNTIME_COMMAND_LOG_MAX];
  log[0] = '\0';
  ScCommandResult result;
  if (!sc_core_send_sc_command(core, module_index, SC_CMD_VP37_CAL_STATUS,
                               &result, log, sizeof(log))) {
    sc_text_set_error(error, error_size,
                      log[0] != '\0' ? log : SC_CMD_VP37_CAL_STATUS);
    return false;
  }
  if (result.status == SC_COMMAND_STATUS_UNKNOWN_CMD) {
    return true; /* Firmware without the commands. */
  }
  return sc_vp37_cal_parse_status(&result, out, error, error_size);
}

bool sc_vp37_cal_wait(ScCore *core, size_t module_index, uint32_t timeout_ms,
                      ScVp37CalStatus *out, char *error, size_t error_size) {
  if (core == NULL || out == NULL) {
    sc_text_set_error(error, error_size, "null argument");
    return false;
  }
  const uint64_t started = sc_time_monotonic_ms();
  char last_error[256];
  sc_text_copy(last_error, sizeof(last_error), "no status read");
  for (;;) {
    ScVp37CalStatus status;
    char read_error[256];
    read_error[0] = '\0';
    if (sc_vp37_cal_get_status(core, module_index, &status, read_error,
                               sizeof(read_error))) {
      if (!status.supported) {
        *out = status;
        sc_text_set_error(error, error_size,
                          "the firmware does not report the calibration");
        return false;
      }
      if (status.state != SC_VP37_CAL_CALIBRATING) {
        *out = status;
        return true;
      }
      sc_text_copy(last_error, sizeof(last_error), "still calibrating");
    } else {
      sc_text_copy(last_error, sizeof(last_error), read_error);
    }
    if (sc_time_monotonic_ms() - started >= (uint64_t)timeout_ms) {
      char message[400];
      (void)snprintf(message, sizeof(message),
                     "no settled calibration within %lu ms: %.256s",
                     (unsigned long)timeout_ms, last_error);
      sc_text_set_error(error, error_size, message);
      return false;
    }
    sc_time_sleep_ms(SC_VP37_CAL_POLL_INTERVAL_MS);
  }
}

/* ── Authenticated actions ──────────────────────────────────────────────── */

const char *sc_vp37_cal_action_status_name(ScVp37CalActionStatus status) {
  switch (status) {
  case SC_VP37_CAL_ACTION_OK:
    return "ok";
  case SC_VP37_CAL_ACTION_ERR_NULL_ARG:
    return "null_arg";
  case SC_VP37_CAL_ACTION_ERR_TRANSPORT:
    return "transport";
  case SC_VP37_CAL_ACTION_ERR_NOT_AUTHORIZED:
    return "not_authorized";
  case SC_VP37_CAL_ACTION_ERR_ENGINE_RUNNING:
    return "engine_running";
  case SC_VP37_CAL_ACTION_ERR_BUSY:
    return "busy";
  case SC_VP37_CAL_ACTION_ERR_STORAGE_FAILED:
    return "storage_failed";
  case SC_VP37_CAL_ACTION_ERR_UNSUPPORTED:
    return "unsupported";
  case SC_VP37_CAL_ACTION_ERR_UNEXPECTED_REPLY:
    return "unexpected_reply";
  default:
    return "unknown";
  }
}

/** @brief Map a reply to an action status; OK only for exactly @p ok_reply. */
static ScVp37CalActionStatus classify_reply(const char *reply,
                                            const char *ok_reply) {
  if (sc_text_starts_with_token(reply, ok_reply)) {
    return SC_VP37_CAL_ACTION_OK;
  }
  if (sc_text_starts_with_token(reply, SC_REPLY_NOT_READY_ENGINE_RUNNING)) {
    return SC_VP37_CAL_ACTION_ERR_ENGINE_RUNNING;
  }
  if (sc_text_starts_with_token(reply, SC_REPLY_NOT_READY_BUSY)) {
    return SC_VP37_CAL_ACTION_ERR_BUSY;
  }
  if (sc_text_starts_with_token(reply, SC_REPLY_NOT_READY_STORAGE_FAILED)) {
    return SC_VP37_CAL_ACTION_ERR_STORAGE_FAILED;
  }
  if (sc_text_starts_with_token(reply, SC_STATUS_NOT_AUTHORIZED)) {
    return SC_VP37_CAL_ACTION_ERR_NOT_AUTHORIZED;
  }
  if (sc_text_starts_with_token(reply, SC_STATUS_UNKNOWN_CMD)) {
    return SC_VP37_CAL_ACTION_ERR_UNSUPPORTED;
  }
  return SC_VP37_CAL_ACTION_ERR_UNEXPECTED_REPLY;
}

/**
 * @brief Send one authenticated calibration command and classify the reply.
 *
 * Unlike a test request, BUSY is not repeated: it names a calibration or a
 * test in progress, which a few milliseconds do not change.
 */
static ScVp37CalActionStatus send_action(const ScTransport *transport,
                                         const char *device_path,
                                         const char *command,
                                         const char *ok_reply, char *error,
                                         size_t error_size) {
  if (transport == NULL || transport->ops == NULL ||
      transport->ops->send_sc_command == NULL || device_path == NULL) {
    sc_text_set_error(error, error_size, "null argument");
    return SC_VP37_CAL_ACTION_ERR_NULL_ARG;
  }
  char reply[SC_HELLO_RESPONSE_MAX];
  reply[0] = '\0';
  char tx_error[256];
  tx_error[0] = '\0';
  if (!sc_transport_send_sc_command(transport, device_path, command, reply,
                                    sizeof(reply), tx_error,
                                    sizeof(tx_error))) {
    char message[256];
    (void)snprintf(message, sizeof(message), "%.64s transport failed: %.160s",
                   command, tx_error);
    sc_text_set_error(error, error_size, message);
    return SC_VP37_CAL_ACTION_ERR_TRANSPORT;
  }
  const ScVp37CalActionStatus status = classify_reply(reply, ok_reply);
  if (status != SC_VP37_CAL_ACTION_OK) {
    char message[256];
    (void)snprintf(message, sizeof(message), "firmware: %.200s", reply);
    sc_text_set_error(error, error_size, message);
  }
  return status;
}

ScVp37CalActionStatus sc_vp37_cal_clear(const ScTransport *transport,
                                        const char *device_path, char *error,
                                        size_t error_size) {
  return send_action(transport, device_path, SC_CMD_VP37_CAL_CLEAR,
                     SC_REPLY_VP37_CAL_CLEAR, error, error_size);
}

ScVp37CalActionStatus sc_vp37_cal_run(const ScTransport *transport,
                                      const char *device_path, char *error,
                                      size_t error_size) {
  return send_action(transport, device_path, SC_CMD_VP37_CAL_RUN,
                     SC_REPLY_VP37_CAL_RUN, error, error_size);
}
