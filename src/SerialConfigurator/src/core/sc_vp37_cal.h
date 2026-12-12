#ifndef SC_VP37_CAL_H
#define SC_VP37_CAL_H

/**
 * @file sc_vp37_cal.h
 * @brief Host side of the ECU's VP37 start-up calibration (SC_VP37_CAL_*
 *        commands): its state, the installed stroke, the stored reference,
 *        and the two actions that delete the reference or calibrate again.
 *
 * The status needs no authentication. For either action, call
 * @ref sc_core_authenticate first, as for @ref sc_core_set_param.
 *
 * A forced calibration runs on the core that serves the configurator, so the
 * ECU stops answering for a few seconds after accepting it. Status reads in
 * that time fail on the transport; @ref sc_vp37_cal_wait rides them out.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Buffer for the result and source tokens of the status. */
#define SC_VP37_CAL_TOKEN_MAX 24u

typedef enum ScVp37CalState {
  /** The ECU measures the stroke, waits to repeat an attempt, or has a
   *  forced run that has not finished yet. */
  SC_VP37_CAL_CALIBRATING = 0,
  /** The pump runs with a calibrated stroke. */
  SC_VP37_CAL_READY,
  /** The calibration gave up; the actuator drive stays off. */
  SC_VP37_CAL_STOPPED
} ScVp37CalState;

typedef struct ScVp37CalStatus {
  /** False when the firmware has no SC_VP37_CAL_* commands; the other
   *  fields are then zero. */
  bool supported;
  ScVp37CalState state;
  /** Latest attempt: SC_VP37_CAL_RESULT_*, or a newer token as sent. */
  char result[SC_VP37_CAL_TOKEN_MAX];
  /** Attempts of the current run. */
  uint32_t attempts;
  /** Flash holds a reference for the next start. */
  bool stored;
  /** Origin of the stroke in use: SC_VP37_CAL_SOURCE_*. */
  char source[SC_VP37_CAL_TOKEN_MAX];
  /** The ECU reported the installed stroke below. */
  bool axis_valid;
  int32_t min_hz; /**< Bottom of the stroke, Hz below the baseline. */
  int32_t mid_hz; /**< Middle of the stroke, Hz below the baseline. */
  int32_t max_hz; /**< Top of the stroke, Hz below the baseline. */
  /** The ECU reported the reference below (learned or reused stroke). */
  bool reference_valid;
  int32_t rest_hz; /**< Adjustometer frequency of the reference at rest, Hz. */
  int32_t top_hz;  /**< Adjustometer frequency of the reference at full
                        stroke, Hz. */
  int32_t ft_x10;  /**< Fuel temperature of the reference, 0.1 degC. */
} ScVp37CalStatus;

typedef enum ScVp37CalActionStatus {
  SC_VP37_CAL_ACTION_OK = 0,
  SC_VP37_CAL_ACTION_ERR_NULL_ARG,
  SC_VP37_CAL_ACTION_ERR_TRANSPORT,
  SC_VP37_CAL_ACTION_ERR_NOT_AUTHORIZED,
  SC_VP37_CAL_ACTION_ERR_ENGINE_RUNNING,
  /** A calibration runs or waits to repeat, or a functional test runs. */
  SC_VP37_CAL_ACTION_ERR_BUSY,
  /** The flash write behind the request failed. */
  SC_VP37_CAL_ACTION_ERR_STORAGE_FAILED,
  /** The firmware has no such command. */
  SC_VP37_CAL_ACTION_ERR_UNSUPPORTED,
  SC_VP37_CAL_ACTION_ERR_UNEXPECTED_REPLY
} ScVp37CalActionStatus;

/** @brief Stable token for @p status, for logs and CLI output. */
const char *sc_vp37_cal_action_status_name(ScVp37CalActionStatus status);

/** @brief Wire token of @p state ("calibrating", "ready", "stopped"). */
const char *sc_vp37_cal_state_name(ScVp37CalState state);

/**
 * @brief Decode "SC_OK VP37_CAL ..." into @p out.
 *
 * @c supported is set on success. Unknown keys are skipped, so a newer
 * firmware may add some. The stroke and the reference count only when all
 * three of their values are present.
 *
 * @return False, with the reason in @p error, for another reply, a missing
 *         state, result or source, or a value that does not parse.
 */
bool sc_vp37_cal_parse_status(const ScCommandResult *result,
                              ScVp37CalStatus *out, char *error,
                              size_t error_size);

/**
 * @brief Read the calibration status through the core.
 *
 * A firmware without the command (SC_UNKNOWN_CMD) gives a successful read
 * with @c supported false. Returns false on a transport or reply error.
 */
bool sc_vp37_cal_get_status(ScCore *core, size_t module_index,
                            ScVp37CalStatus *out, char *error,
                            size_t error_size);

/**
 * @brief Delete the stored reference (SC_VP37_CAL_CLEAR).
 *
 * The pump keeps its current stroke, and the next start measures a new one.
 * The ECU returns BUSY while the shaft turns, the actuator drive is active,
 * or a calibration or functional test is in progress.
 */
ScVp37CalActionStatus sc_vp37_cal_clear(const ScTransport *transport,
                                        const char *device_path, char *error,
                                        size_t error_size);

/**
 * @brief Calibrate again now (SC_VP37_CAL_RUN).
 *
 * The ECU closes the stop valve to stop a running engine before the sweeps.
 * The shaft may still coast. If it is turning at the end of the attempt,
 * the ECU holds the valve closed and waits for 500 ms without a Hall edge
 * before repeating the measurement. OK queues the run. Follow it with
 * @ref sc_vp37_cal_wait. The ECU returns BUSY during a calibration, while
 * waiting for a retry, or during a functional test.
 */
ScVp37CalActionStatus sc_vp37_cal_run(const ScTransport *transport,
                                      const char *device_path, char *error,
                                      size_t error_size);

/**
 * @brief Poll the status until the state leaves @c calibrating.
 *
 * Polls every SC_VP37_CAL_POLL_INTERVAL_MS. A failed read counts as the ECU
 * still calibrating, because the calibration blocks its replies; the wait
 * fails only when @p timeout_ms passes without a settled status.
 *
 * @param core         Core with the module detected.
 * @param module_index Module to poll.
 * @param timeout_ms   Longest wait, from the call.
 * @param out          Last status read; valid when the function succeeds.
 * @param error        Reason on failure: the last read error, or the
 *                     timeout.
 * @param error_size   Size of @p error.
 * @return True once the state is @c ready or @c stopped.
 */
bool sc_vp37_cal_wait(ScCore *core, size_t module_index, uint32_t timeout_ms,
                      ScVp37CalStatus *out, char *error, size_t error_size);

#ifdef __cplusplus
}
#endif

#endif /* SC_VP37_CAL_H */
