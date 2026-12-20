#include "sc_transport.h"
#include "../config.h"
#include "sc_module_table.h"
#include "sc_text.h"
#include "sc_time.h"
#include "sc_transport_timeout.h"

#include "sc_protocol.h"
#include <hal/serial/hal_serial_frame.h>
#include <jb/filesystem.h>
#include <jb/serial.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

/* ── Diagnostic logging ──────────────────────────────────────────────
 * Mirrors the [sc_flash] tracer in sc_flash.c so the operator can see
 * the auth -> reboot -> bootsel chain end-to-end without rebuilding.
 *
 * - `transport_log` is always-on, used for one-time/high-signal events:
 *   open, close, cache hit/miss/invalidate, retry-loop attempts.
 * - `transport_log_v` prints noisy per-frame trace (every send/recv
 *   chunk) and is gated by the compile-time `SC_DEBUG_DEEP` macro
 *   defined in src/config.h. */

static void transport_log(const char *fmt, ...) {
  va_list ap;
  (void)fputs("[sc_transport] ", stderr);
  va_start(ap, fmt);
  (void)vfprintf(stderr, fmt, ap);
  va_end(ap);
  (void)fputc('\n', stderr);
  (void)fflush(stderr);
}

#ifdef SC_DEBUG_DEEP
static void transport_log_v(const char *fmt, ...) {
  va_list ap;
  (void)fputs("[sc_transport] ", stderr);
  va_start(ap, fmt);
  (void)vfprintf(stderr, fmt, ap);
  va_end(ap);
  (void)fputc('\n', stderr);
  (void)fflush(stderr);
}
#else
#define transport_log_v(...) ((void)0)
#endif

typedef struct ScCachedPortEntry {
  jb_serial_t *port;
  uint16_t next_seq;
  char device_path[SC_TRANSPORT_PATH_MAX];
} ScCachedPortEntry;

static ScCachedPortEntry s_cached_ports[SC_TRANSPORT_MAX_CACHED_PORTS];

#ifdef _WIN32
static SRWLOCK s_port_lock = SRWLOCK_INIT;
#else
static pthread_mutex_t s_port_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static void lock_ports(void) {
#ifdef _WIN32
  AcquireSRWLockExclusive(&s_port_lock);
#else
  (void)pthread_mutex_lock(&s_port_lock);
#endif
}

static void unlock_ports(void) {
#ifdef _WIN32
  ReleaseSRWLockExclusive(&s_port_lock);
#else
  (void)pthread_mutex_unlock(&s_port_lock);
#endif
}

static void discard_input(jb_serial_t *port) {
  char block[256];
  size_t count = 0;
  /* Discard queued data without waiting for a continually transmitting peer. */
  for (size_t dropped = 0; dropped < 1024u * 1024u; dropped += count) {
    if (jb_serial_read(port, block, sizeof(block), 0, &count) != HAL_OK ||
        count == 0)
      break;
  }
}

static bool write_all(jb_serial_t *port, const char *data, size_t len,
                      uint32_t timeout_ms, char *error, size_t error_size) {
  const uint64_t started = sc_time_monotonic_ms();
  if (started == 0) {
    sc_text_set_error(error, error_size, "monotonic clock unavailable");
    return false;
  }
  const uint64_t deadline = started + timeout_ms;
  size_t written = 0;
  while (written < len) {
    const uint64_t now = sc_time_monotonic_ms();
    size_t count = 0;
    const hal_status_t status =
        now != 0 && now < deadline
            ? jb_serial_write(port, data + written, len - written,
                              (uint32_t)(deadline - now), &count)
            : HAL_ETIMEOUT;
    if (status != HAL_OK) {
      (void)snprintf(error, error_size, "write failed: %s",
                     hal_status_to_string(status));
      return false;
    }
    written += count;
  }
  return true;
}

static const char *trim_leading_spaces(const char *line) {
  if (line == NULL) {
    return NULL;
  }
  while (*line == ' ' || *line == '\t') {
    ++line;
  }
  return line;
}

bool sc_transport_candidate_out_of_scope(const char *path) {
  if (path == NULL) {
    return false;
  }
  /* Boards without a SerialConfigurator entry in modules.json (the
   * Adjustometer) do not speak the framed protocol. Skip them at candidate
   * enumeration time so we don't emit expected HELLO timeouts for them. */
  static const char *const k_hints[] = SC_OUT_OF_SCOPE_BY_ID_HINTS;
  for (const char *const *hint = k_hints; *hint != NULL; ++hint) {
    if (strstr(path, *hint) != NULL) {
      return true;
    }
  }
  return false;
}

/**
 * Read framed `$SC,...*crc` lines from @p port until either:
 *   - one decodes successfully AND its sequence number equals @p expected_seq
 *     (in which case its inner payload is copied into @p payload_out and
 *     true is returned), or
 *   - the deadline expires (false + timeout error).
 *
 * Lines that don't start with `$SC,` (e.g. stray debug prints) are silently
 * dropped, as are frames with bad CRC or wrong seq. This is the strict
 * begins-with parser that replaces the previous substring-based extractors.
 */
static bool read_framed_response_with_deadline(jb_serial_t *port,
                                               uint16_t expected_seq,
                                               int total_timeout_ms,
                                               char *payload_out,
                                               size_t payload_out_size,
                                               char *error, size_t error_size) {
  if (payload_out == NULL || payload_out_size == 0u) {
    sc_text_set_error(error, error_size,
                      "internal error: invalid response buffer");
    return false;
  }

  const uint64_t started = sc_time_monotonic_ms();
  if (started == 0) {
    sc_text_set_error(error, error_size, "monotonic clock unavailable");
    return false;
  }

  payload_out[0] = '\0';
  if (error != NULL && error_size > 0u) {
    error[0] = '\0';
  }

  char line[HAL_SERIAL_FRAME_LINE_MAX];
  size_t used = 0u;
  bool line_overflow = false;
  line[0] = '\0';

  size_t bytes_seen = 0u;
  size_t lines_seen = 0u;
  size_t non_sc_lines = 0u;
  size_t bad_sc_lines = 0u;
  size_t wrong_seq_frames = 0u;
  size_t repaired_missing_dollar = 0u;
  size_t overflow_lines = 0u;
  uint16_t first_wrong_seq = 0u;
  char first_non_sc_line[96];
  char first_bad_sc_line[96];
  first_non_sc_line[0] = '\0';
  first_bad_sc_line[0] = '\0';

  /* Fail-fast deadline. When the firmware has clearly already
   * answered (we saw a `$SC,<seq>,...` line for our seq, but its CRC
   * did not validate - typically a single-byte CDC drop in the
   * middle), waiting the full `total_timeout_ms` for a redo just
   * burns wall-clock; the firmware does NOT retransmit the same
   * frame on its own. Cap the wait to a short grace window so the
   * caller can reopen the port and retry sooner. -1 means "no
   * fail-fast active". */
  long fail_fast_deadline_ms = -1;
  static const long FAIL_FAST_GRACE_MS = 60;

  while (1) {
    const uint64_t now = sc_time_monotonic_ms();
    if (now == 0) {
      sc_text_set_error(error, error_size, "monotonic clock unavailable");
      return false;
    }
    if (now - started >= (uint64_t)total_timeout_ms) {
      break;
    }
    const long elapsed_ms = (long)(now - started);
    if (fail_fast_deadline_ms >= 0 && elapsed_ms >= fail_fast_deadline_ms) {
      break;
    }

    long left_ms_long = total_timeout_ms - elapsed_ms;
    if (fail_fast_deadline_ms >= 0) {
      const long left_ff = fail_fast_deadline_ms - elapsed_ms;
      if (left_ff < left_ms_long)
        left_ms_long = left_ff;
    }
    char chunk[64];
    size_t received = 0;
    const hal_status_t status = jb_serial_read(
        port, chunk, sizeof(chunk), (uint32_t)left_ms_long, &received);
    if (status == HAL_ETIMEOUT || status == HAL_EAGAIN) {
      continue;
    }
    if (status != HAL_OK) {
      (void)snprintf(error, error_size, "read failed: %s",
                     hal_status_to_string(status));
      return false;
    }

    bytes_seen += received;
    for (size_t i = 0; i < received; ++i) {
      const char c = chunk[i];
      if (c == '\r') {
        continue;
      }

      if (c == '\n') {
        lines_seen++;
        if (line_overflow) {
          overflow_lines++;
        } else if (used > 0u) {
          line[used] = '\0';
          const char *trimmed = trim_leading_spaces(line);
          const char *framed = NULL;
          bool repaired_prefix = false;
          char repaired_line[HAL_SERIAL_FRAME_LINE_MAX + 2u];
          /* Strict prefix match - only true frames are even
           * considered (this replaces the previous strstr-based
           * substring search that was vulnerable to false matches
           * inside debug log lines). */
          if (strncmp(trimmed, HAL_SERIAL_FRAME_PREFIX,
                      HAL_SERIAL_FRAME_PREFIX_LEN) == 0) {
            framed = trimmed;
          } else if (strncmp(trimmed, "SC,", 3u) == 0) {
            /* Field logs from real hardware occasionally show a
             * one-byte drop at frame start (`SC,...` instead of
             * `$SC,...`). Recover by re-prepending `$` and then
             * validating the frame normally (CRC + seq). */
            const size_t tl = strlen(trimmed);
            if (tl + 2u <= sizeof(repaired_line)) {
              repaired_line[0] = '$';
              (void)snprintf(repaired_line + 1u, sizeof(repaired_line) - 1u,
                             "%s", trimmed);
              framed = repaired_line;
              repaired_prefix = true;
            }
          }

          if (framed != NULL) {
            uint16_t got_seq = 0u;
            char inner[SC_TRANSPORT_RESPONSE_MAX];
            if (hal_serial_frame_decode(framed, &got_seq, inner,
                                        sizeof(inner))) {
              if (repaired_prefix) {
                repaired_missing_dollar++;
                transport_log("frame repaired (missing '$') seq=%u",
                              (unsigned)got_seq);
              }
              if (got_seq == expected_seq) {
                (void)snprintf(payload_out, payload_out_size, "%s", inner);
                return true;
              }
              /* Stale/late reply for a previous request ->
               * keep waiting. */
              wrong_seq_frames++;
              if (first_wrong_seq == 0u) {
                first_wrong_seq = got_seq;
              }
              transport_log_v(
                  "drop frame: wrong seq got=%u want=%u line='%.80s'",
                  (unsigned)got_seq, (unsigned)expected_seq, framed);
            } else {
              bad_sc_lines++;
              if (first_bad_sc_line[0] == '\0') {
                (void)snprintf(first_bad_sc_line, sizeof(first_bad_sc_line),
                               "%.80s", framed);
              }
              transport_log_v("drop frame: decode failed line='%.80s'", framed);
              /* Arm fail-fast on the first corrupt frame.
               * Subsequent corruptions only ever shrink
               * the window further (never extend it). */
              if (fail_fast_deadline_ms < 0) {
                fail_fast_deadline_ms = elapsed_ms + FAIL_FAST_GRACE_MS;
              }
            }
          } else {
            non_sc_lines++;
            if (first_non_sc_line[0] == '\0') {
              (void)snprintf(first_non_sc_line, sizeof(first_non_sc_line),
                             "%.80s", trimmed);
            }
            transport_log_v("drop line: non-SC '%.80s'", trimmed);
          }
        }

        used = 0u;
        line_overflow = false;
        line[0] = '\0';
        continue;
      }

      if (line_overflow) {
        continue;
      }

      if (used + 1u < sizeof(line)) {
        line[used++] = c;
      } else {
        line_overflow = true;
      }
    }
  }

  if (first_non_sc_line[0] != '\0') {
    transport_log("timeout diag seq=%u: first non-SC line='%.80s'",
                  (unsigned)expected_seq, first_non_sc_line);
  }
  if (first_bad_sc_line[0] != '\0') {
    transport_log("timeout diag seq=%u: first bad SC frame='%.80s'",
                  (unsigned)expected_seq, first_bad_sc_line);
  }
  (void)snprintf(error, error_size,
                 "timeout waiting for framed response (seq=%u, bytes=%zu, "
                 "lines=%zu, non_sc=%zu, bad_sc=%zu, wrong_seq=%zu, "
                 "repaired=%zu, overflow=%zu, first_wrong_seq=%u)",
                 (unsigned)expected_seq, bytes_seen, lines_seen, non_sc_lines,
                 bad_sc_lines, wrong_seq_frames, repaired_missing_dollar,
                 overflow_lines, (unsigned)first_wrong_seq);
  return false;
}

static bool open_and_configure_port(const char *device_path, jb_serial_t **port,
                                    char *error, size_t error_size) {
  hal_status_t status = jb_serial_open(device_path, 115200u, port);
  if (status == HAL_OK) {
#ifdef _WIN32
    /* USB CDC firmware treats asserted DTR as an open host connection. */
    status = jb_serial_set_lines(*port, true, false);
#else
    status = jb_serial_set_hangup(*port, false);
#endif
    if (status == HAL_OK) {
      transport_log("open('%s') ok", device_path);
      sc_time_sleep_ms(SC_TRANSPORT_OPEN_SETTLE_MS);
      return true;
    }
    jb_serial_close(*port);
    *port = NULL;
  }
  (void)snprintf(error, error_size, "open(%.120s) failed: %s", device_path,
                 hal_status_to_string(status));
  return false;
}

static bool response_has_prefix(const char *response, const char *prefix) {
  if (response == 0 || prefix == 0) {
    return false;
  }

  return strncmp(response, prefix, strlen(prefix)) == 0;
}

static void close_cached_port_slot(size_t slot) {
  if (slot >= SC_TRANSPORT_MAX_CACHED_PORTS) {
    return;
  }

  if (s_cached_ports[slot].port != NULL) {
    transport_log("cache slot=%zu close path='%s'", slot,
                  s_cached_ports[slot].device_path);
    jb_serial_close(s_cached_ports[slot].port);
  }
  s_cached_ports[slot] = (ScCachedPortEntry){0};
}

/**
 * Reconcile cached ports against the current candidate list: close any
 * slot whose device path is no longer present (module unplugged or
 * renumbered), keep the rest. This preserves warm-cache fast-path
 * detection across repeated `list_candidates()` calls without leaking
 * stale handles for genuinely-disconnected devices.
 */
static void
reconcile_cached_ports_with_list(const ScTransportCandidateList *list) {
  if (list == NULL) {
    return;
  }
  for (size_t i = 0u; i < SC_TRANSPORT_MAX_CACHED_PORTS; ++i) {
    if (s_cached_ports[i].port == NULL) {
      continue;
    }
    bool still_present = false;
    for (size_t j = 0u; j < list->count; ++j) {
      if (strcmp(s_cached_ports[i].device_path, list->paths[j]) == 0) {
        still_present = true;
        break;
      }
    }
    if (!still_present) {
      transport_log("reconcile: dropping cached slot=%zu path='%s'", i,
                    s_cached_ports[i].device_path);
      close_cached_port_slot(i);
    }
  }
}

static int find_cached_port_slot(const char *device_path) {
  if (device_path == 0 || device_path[0] == '\0') {
    return -1;
  }

  for (size_t i = 0u; i < SC_TRANSPORT_MAX_CACHED_PORTS; ++i) {
    if (s_cached_ports[i].port == NULL) {
      continue;
    }

    if (strcmp(s_cached_ports[i].device_path, device_path) == 0) {
      return (int)i;
    }
  }

  return -1;
}

static int find_free_cached_port_slot(void) {
  for (size_t i = 0u; i < SC_TRANSPORT_MAX_CACHED_PORTS; ++i) {
    if (s_cached_ports[i].port == NULL) {
      return (int)i;
    }
  }

  return -1;
}

static void invalidate_cached_port(const char *device_path) {
  const int slot = find_cached_port_slot(device_path);
  if (slot >= 0) {
    transport_log("invalidate path='%s' (slot=%d)", device_path, slot);
    close_cached_port_slot((size_t)slot);
  } else {
    transport_log_v("invalidate path='%s' - no cached slot", device_path);
  }
}

static bool acquire_cached_port(const char *device_path, jb_serial_t **port,
                                size_t *slot_out, char *error,
                                size_t error_size) {
  int slot = find_cached_port_slot(device_path);
  if (slot >= 0) {
    transport_log_v("cache hit slot=%d path='%s'", slot, device_path);
    *port = s_cached_ports[slot].port;
    *slot_out = (size_t)slot;
    return true;
  }

  if (!open_and_configure_port(device_path, port, error, error_size)) {
    return false;
  }

  slot = find_free_cached_port_slot();
  if (slot < 0) {
    transport_log("cache full - evicting slot 0 path='%s'",
                  s_cached_ports[0].device_path);
    close_cached_port_slot(0u);
    slot = 0;
  }

  s_cached_ports[slot].port = *port;
  s_cached_ports[slot].next_seq = 1u;
  sc_text_copy(s_cached_ports[slot].device_path,
               sizeof(s_cached_ports[slot].device_path), device_path);
  transport_log("cache install slot=%d path='%s'", slot, device_path);
  *slot_out = (size_t)slot;
  return true;
}

static uint16_t allocate_next_seq(size_t slot) {
  if (slot >= SC_TRANSPORT_MAX_CACHED_PORTS) {
    return 1u;
  }
  uint16_t seq = s_cached_ports[slot].next_seq;
  if (seq == 0u) {
    seq = 1u;
  }
  /* Wrap from 0xFFFF back to 1 (skip 0 to keep "0" reserved as "unset"). */
  s_cached_ports[slot].next_seq =
      (uint16_t)((seq == 0xFFFFu) ? 1u : (seq + 1u));
  return seq;
}

/**
 * Send a single framed request and wait for the matching framed response.
 */
static bool framed_exchange(jb_serial_t *port, uint16_t seq, const char *inner,
                            int timeout_ms, char *response,
                            size_t response_size, char *error,
                            size_t error_size) {
  char framed_line[HAL_SERIAL_FRAME_LINE_MAX + 2u];
  size_t framed_len = 0u;
  if (!hal_serial_frame_encode(seq, inner, framed_line,
                               sizeof(framed_line) - 1u, &framed_len)) {
    sc_text_set_error(error, error_size, "failed to encode SC frame");
    return false;
  }
  framed_line[framed_len] = '\n';
  framed_line[framed_len + 1u] = '\0';

  discard_input(port);

  if (!write_all(port, framed_line, framed_len + 1u, (uint32_t)timeout_ms,
                 error, error_size)) {
    return false;
  }

  return read_framed_response_with_deadline(port, seq, timeout_ms, response,
                                            response_size, error, error_size);
}

static bool send_hello_bootstrap(jb_serial_t *port, size_t cache_slot,
                                 int timeout_ms, char *error,
                                 size_t error_size) {
  char hello_response[SC_TRANSPORT_RESPONSE_MAX];
  hello_response[0] = '\0';

  const uint16_t seq = allocate_next_seq(cache_slot);
  if (!framed_exchange(port, seq, "HELLO", timeout_ms, hello_response,
                       sizeof(hello_response), error, error_size)) {
    return false;
  }

  if (!response_has_prefix(hello_response, SC_REPLY_HELLO_HEAD)) {
    (void)snprintf(error, error_size, "HELLO bootstrap rejected: %.180s",
                   hello_response);
    return false;
  }

  return true;
}

static bool send_sc_command_on_port(jb_serial_t *port, size_t cache_slot,
                                    const char *command_inner, int timeout_ms,
                                    char *response, size_t response_size,
                                    char *error, size_t error_size) {
  const uint16_t seq = allocate_next_seq(cache_slot);
  return framed_exchange(port, seq, command_inner, timeout_ms, response,
                         response_size, error, error_size);
}

/* Preserve the sorted prefix of the list when there are more candidates than
 * the caller can hold. Filesystem and USB enumeration order can vary. */
static void insert_candidate(ScTransportCandidateList *list, const char *path) {
  size_t slot = 0;
  while (slot < list->count && strcmp(list->paths[slot], path) < 0) {
    ++slot;
  }
  if (slot < list->count && strcmp(list->paths[slot], path) == 0) {
    return;
  }
  if (list->count < SC_TRANSPORT_MAX_CANDIDATES) {
    ++list->count;
  } else {
    list->truncated = true;
    if (slot == list->count) {
      return;
    }
  }
  if (slot + 1 < list->count) {
    memmove(list->paths[slot + 1], list->paths[slot],
            (list->count - slot - 1) * sizeof(list->paths[0]));
  }
  sc_text_copy(list->paths[slot], sizeof(list->paths[slot]), path);
}

#ifdef _WIN32
static hal_status_t collect_candidate(void *context,
                                      const jb_serial_port_info_t *port) {
  const char *product = port->bus_description;
  if (!port->has_vid || !port->has_pid || port->device == NULL ||
      port->device[0] == '\0' || product == NULL ||
      strncmp(product, "Fiesta ", sizeof("Fiesta ") - 1) != 0 ||
      strlen(product) >= SC_TRANSPORT_PATH_MAX ||
      strlen(port->device) >= SC_TRANSPORT_PATH_MAX) {
    return HAL_OK;
  }
  char by_id_hint[SC_TRANSPORT_PATH_MAX];
  sc_text_copy(by_id_hint, sizeof(by_id_hint), product);
  for (char *p = by_id_hint; *p != '\0'; ++p) {
    if (*p == ' ') {
      *p = '_';
    }
  }
  if (!sc_transport_candidate_out_of_scope(by_id_hint)) {
    insert_candidate(context, port->device);
  }
  return HAL_OK;
}
#else
static hal_status_t collect_candidate(void *context, const char *name,
                                      const jb_fs_info_t *info) {
  if (info->kind != JB_FS_LINK ||
      strncmp(name, SC_TRANSPORT_BY_ID_PREFIX,
              sizeof(SC_TRANSPORT_BY_ID_PREFIX) - 1) != 0 ||
      sc_transport_candidate_out_of_scope(name)) {
    return HAL_OK;
  }
  char path[SC_TRANSPORT_PATH_MAX];
  size_t required = 0;
  const hal_status_t status = jb_fs_path_join(
      SC_TRANSPORT_BY_ID_DIRECTORY, name, path, sizeof(path), &required);
  if (status == HAL_OK) {
    insert_candidate(context, path);
  }
  return status;
}
#endif

static bool default_list_candidates(void *context,
                                    ScTransportCandidateList *list, char *error,
                                    size_t error_size) {
  (void)context;
  if (list == 0) {
    sc_text_set_error(error, error_size,
                      "internal error: candidate list is NULL");
    return false;
  }

  memset(list, 0, sizeof(*list));
#ifdef _WIN32
  const hal_status_t status = jb_serial_visit(collect_candidate, list);
#else
  hal_status_t status =
      jb_fs_list_utf8(SC_TRANSPORT_BY_ID_DIRECTORY, collect_candidate, list);
  if (status == HAL_ENOENT) {
    status = HAL_OK;
  }
#endif
  if (status != HAL_OK) {
    (void)snprintf(error, error_size, "device scan failed: %s",
                   hal_status_to_string(status));
    return false;
  }
  reconcile_cached_ports_with_list(list);
  return true;
}

static bool default_resolve_device_path(void *context,
                                        const char *candidate_path,
                                        char *device_path,
                                        size_t device_path_size, char *error,
                                        size_t error_size) {
  (void)context;
  (void)error;
  (void)error_size;

  if (candidate_path == 0 || device_path == 0 || device_path_size == 0u) {
    sc_text_set_error(error, error_size,
                      "internal error: invalid path arguments");
    return false;
  }

  sc_text_copy(device_path, device_path_size, candidate_path);
  return true;
}

static bool default_send_hello(void *context, const char *device_path,
                               char *response, size_t response_size,
                               char *error, size_t error_size) {
  (void)context;
  if (device_path == NULL || response == NULL || response_size == 0u) {
    sc_text_set_error(error, error_size,
                      "internal error: invalid HELLO arguments");
    return false;
  }

  char last_error[256];
  last_error[0] = '\0';

  transport_log_v("HELLO begin path='%s'", device_path);
  for (int attempt = 0; attempt < SC_TRANSPORT_HELLO_ATTEMPTS; ++attempt) {
    jb_serial_t *port = NULL;
    size_t slot = 0u;
    bool success = false;

    do {
      if (!acquire_cached_port(device_path, &port, &slot, last_error,
                               sizeof(last_error))) {
        break;
      }

      const int timeout_ms = (attempt == 0) ? SC_TRANSPORT_PRIMARY_TIMEOUT_MS
                                            : SC_TRANSPORT_RETRY_TIMEOUT_MS;

      const uint16_t seq = allocate_next_seq(slot);
      if (!framed_exchange(port, seq, "HELLO", timeout_ms, response,
                           response_size, last_error, sizeof(last_error))) {
        break;
      }

      success = true;
    } while (0);

    if (success) {
      transport_log("HELLO ok path='%s' attempt=%d reply='%.80s'", device_path,
                    attempt + 1, response);
      return true;
    }

    transport_log("HELLO attempt %d/%d failed path='%s': %s", attempt + 1,
                  SC_TRANSPORT_HELLO_ATTEMPTS, device_path, last_error);
    invalidate_cached_port(device_path);

    if (attempt + 1 < SC_TRANSPORT_HELLO_ATTEMPTS) {
      sc_time_sleep_ms(SC_TRANSPORT_RETRY_PAUSE_MS);
    }
  }

  transport_log("HELLO exhausted path='%s': %s", device_path, last_error);
  sc_text_copy(error, error_size, last_error);
  return false;
}

static bool default_send_sc_command(void *context, const char *device_path,
                                    const char *command, char *response,
                                    size_t response_size, char *error,
                                    size_t error_size) {
  (void)context;
  if (device_path == NULL || command == NULL || response == NULL ||
      response_size == 0u) {
    sc_text_set_error(error, error_size,
                      "internal error: invalid SC command arguments");
    return false;
  }

  /* Strip a trailing newline if the caller supplied one - framing adds its
   * own terminator and disallows raw '\n' inside the payload. */
  char inner[HAL_SERIAL_FRAME_PAYLOAD_MAX];
  size_t cmd_len = strlen(command);
  while (cmd_len > 0u &&
         (command[cmd_len - 1u] == '\n' || command[cmd_len - 1u] == '\r')) {
    --cmd_len;
  }
  if (cmd_len == 0u) {
    sc_text_set_error(error, error_size, "SC command cannot be empty");
    return false;
  }
  if (cmd_len + 1u > sizeof(inner)) {
    sc_text_set_error(error, error_size, "SC command is too long");
    return false;
  }
  memcpy(inner, command, cmd_len);
  inner[cmd_len] = '\0';

  char last_error[256];
  last_error[0] = '\0';

  transport_log_v("SC '%s' begin path='%s'", inner, device_path);
  for (int attempt = 0; attempt < SC_TRANSPORT_SC_ATTEMPTS; ++attempt) {
    jb_serial_t *port = NULL;
    size_t slot = 0u;
    bool success = false;
    const int timeout_ms = sc_transport_command_timeout_ms(inner, attempt);

    do {
      if (!acquire_cached_port(device_path, &port, &slot, last_error,
                               sizeof(last_error))) {
        break;
      }

      if (!send_sc_command_on_port(port, slot, inner, timeout_ms, response,
                                   response_size, last_error,
                                   sizeof(last_error))) {
        break;
      }

      if (!sc_transport_reply_requires_hello(response)) {
        success = true;
        break;
      }

      transport_log("SC '%s' got HELLO_REQUIRED on '%s'", inner, device_path);
      /* A reset can clear the device session while the port stays open. */
      if (!send_hello_bootstrap(port, slot, timeout_ms, last_error,
                                sizeof(last_error))) {
        break;
      }

      if (!send_sc_command_on_port(port, slot, inner, timeout_ms, response,
                                   response_size, last_error,
                                   sizeof(last_error))) {
        break;
      }

      success = true;
    } while (0);

    if (success) {
      if (attempt > 0) {
        transport_log("SC '%s' recovered path='%s' attempt=%d reply='%.80s'",
                      inner, device_path, attempt + 1, response);
      } else {
        transport_log_v("SC '%s' ok path='%s' attempt=%d reply='%.80s'", inner,
                        device_path, attempt + 1, response);
      }
      return true;
    }

    transport_log("SC '%s' attempt %d/%d failed path='%s': %s", inner,
                  attempt + 1, SC_TRANSPORT_SC_ATTEMPTS, device_path,
                  last_error);
    invalidate_cached_port(device_path);

    if (attempt + 1 < SC_TRANSPORT_SC_ATTEMPTS) {
      sc_time_sleep_ms(SC_TRANSPORT_RETRY_PAUSE_MS);
    }
  }

  transport_log("SC '%s' exhausted path='%s': %s", inner, device_path,
                last_error);
  sc_text_copy(error, error_size, last_error);
  return false;
}

static const ScTransportOps k_default_ops = {
    .list_candidates = default_list_candidates,
    .resolve_device_path = default_resolve_device_path,
    .send_hello = default_send_hello,
    .send_sc_command = default_send_sc_command,
};

void sc_transport_init_default(ScTransport *transport) {
  if (transport == 0) {
    return;
  }

  transport->ops = &k_default_ops;
  transport->context = 0;
}

void sc_transport_init_custom(ScTransport *transport, const ScTransportOps *ops,
                              void *context) {
  if (transport == 0) {
    return;
  }

  if (ops == 0) {
    sc_transport_init_default(transport);
    return;
  }

  transport->ops = ops;
  transport->context = context;
}

bool sc_transport_list_candidates(const ScTransport *transport,
                                  ScTransportCandidateList *list, char *error,
                                  size_t error_size) {
  if (transport == 0 || transport->ops == 0 ||
      transport->ops->list_candidates == 0) {
    sc_text_set_error(error, error_size,
                      "transport list_candidates operation is unavailable");
    return false;
  }

  const bool uses_default = transport->ops == &k_default_ops;
  if (uses_default)
    lock_ports();
  const bool result = transport->ops->list_candidates(transport->context, list,
                                                      error, error_size);
  if (uses_default)
    unlock_ports();
  return result;
}

bool sc_transport_resolve_device_path(const ScTransport *transport,
                                      const char *candidate_path,
                                      char *device_path,
                                      size_t device_path_size, char *error,
                                      size_t error_size) {
  if (transport == 0 || transport->ops == 0 ||
      transport->ops->resolve_device_path == 0) {
    sc_text_set_error(error, error_size,
                      "transport resolve_device_path operation is unavailable");
    return false;
  }

  return transport->ops->resolve_device_path(transport->context, candidate_path,
                                             device_path, device_path_size,
                                             error, error_size);
}

bool sc_transport_send_hello(const ScTransport *transport,
                             const char *device_path, char *response,
                             size_t response_size, char *error,
                             size_t error_size) {
  if (transport == 0 || transport->ops == 0 ||
      transport->ops->send_hello == 0) {
    sc_text_set_error(error, error_size,
                      "transport send_hello operation is unavailable");
    return false;
  }

  const bool uses_default = transport->ops == &k_default_ops;
  if (uses_default)
    lock_ports();
  const bool result =
      transport->ops->send_hello(transport->context, device_path, response,
                                 response_size, error, error_size);
  if (uses_default)
    unlock_ports();
  return result;
}

bool sc_transport_send_sc_command(const ScTransport *transport,
                                  const char *device_path, const char *command,
                                  char *response, size_t response_size,
                                  char *error, size_t error_size) {
  if (transport == 0 || transport->ops == 0 ||
      transport->ops->send_sc_command == 0) {
    sc_text_set_error(error, error_size,
                      "transport send_sc_command operation is unavailable");
    return false;
  }

  const bool uses_default = transport->ops == &k_default_ops;
  if (uses_default)
    lock_ports();
  const bool result = transport->ops->send_sc_command(
      transport->context, device_path, command, response, response_size, error,
      error_size);
  if (uses_default)
    unlock_ports();
  return result;
}
