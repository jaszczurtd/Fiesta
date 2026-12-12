#ifndef T_VP37_INTERNAL
#define T_VP37_INTERNAL

#include "../fiesta_unit_testing.h"
#include "vp37.h"
#include "vp37_tuning.h"

/* Shared between the translation units of the VP37 module and nothing else.
 * They all act on one VP37Pump: the control path runs on the control core and
 * owns the pump, the telemetry path on another core reads only the published
 * snapshot and the trace buffer. Nothing declared here crosses that boundary
 * except through vp37_snapshot.c; a file split is not a thread split.
 *
 *   vp37.c              lifecycle, demand, the control cycle
 *   vp37_snapshot.c     publication and lock-free copies of the pump
 *   vp37_adjustometer.c Adjustometer frames and the baseline wait
 *   vp37_feedback.c     Adjustometer position and calibration
 *   vp37_compensation.c supply and thermal multipliers, the shunt scan bridge
 *   vp37_control.c      feedforward, map trim, PID authority and hold
 *   vp37_tuning.c       bench-tunable gains, limits and switches
 *   vp37_telemetry.c    control sample, console lines, bench trace
 *   vp37_current.c      shunt capture and pulse analysis, no pump state
 *   vp37_current_control.c bounded current feedback and PWM command history
 */

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  VP37_DIAG_STOP_VALVE,
  VP37_DIAG_COMM_TIMEOUT,
  VP37_DIAG_INVALID_FEEDBACK,
  VP37_DIAG_DRIVE_FORBIDDEN,
  VP37_DIAG_PID_FAILURE
} VP37DiagnosticCode;

/** @brief Capture a diagnostic without calling the formatter or transport. */
void VP37_recordDiagnostic(VP37Pump *self, VP37DiagnosticCode code,
                           uint32_t value, uint32_t detail);

// ── vp37.c ──────────────────────────────────────────────────────────────────
bool VP37_demandAtRest(const VP37Pump *self);
/** @brief Forget conditional-integration motion history, keeping its switch. */
void VP37_resetMotionIntegralGate(VP37Pump *self);
/** @brief Whether feedback descended0.3pp from the current demand start. */
bool VP37_hasMeasuredDescent(const VP37Pump *self);
/** @brief Clear velocity history and the extra damping command. */
void VP37_resetSlowDamping(VP37Pump *self);
/** @brief Integral of the upper-stroke blend with respect to position.
 * @param self Calibrated pump supplying the full stroke bounds.
 * @param position Reference along the calibrated stroke, in Hz.
 * @param weight Optional output of the blend derivative, from0 at85% to1 at90%.
 * @return Continuous potential in Hz, zero below85%; invalid spans return0.
 */
float VP37_referencePotential(const VP37Pump *self, float position,
                              float *weight);
/** @brief Update the research velocity filter without filtering P or I.
 * @param self Control-core pump with current feedback and upper-D blend.
 * @param dt Seconds since the preceding position step; invalid values reset.
 * @return Extra nominal PWM, zero outside the enabled upper profile.
 */
float VP37_updateSlowDamping(VP37Pump *self, float dt);
/** @brief Step the PID with reference weighting and damping inside its limits.
 * @param self Control-core pump with nominal correction bounds and gains set.
 * @param dt Position-step duration in seconds.
 * @param deadband Integration deadband in Hz, including any hold decision.
 * @param previousDesired Preceding ramp reference in Hz; the present reference
 * when there is none, which shifts nothing.
 * @return The HAL PID status; terms change only on a successful step.
 */
hal_status_t VP37_stepDampedCorrection(VP37Pump *self, float dt, float deadband,
                                       int32_t previousDesired);
/** @brief Hold I while measured feedback moves toward a standing target.
 * @param self Pump owned by the control core.
 * @param settled Target and its ramp are unchanged this step.
 * @param dt Control-step duration in seconds.
 * @return Whether this step must retain the existing integral bias. */
bool VP37_motionIntegralHold(VP37Pump *self, bool settled, float dt);
/** @brief Clear the upper-target integration mode.
 * @param self Pump owned by the control core. */
void VP37_resetUpperHolding(VP37Pump *self);
/** @brief Select the integration mode at stationary upper targets.
 * @param self Pump owned by the control core.
 * @param settled The target and its demand ramp have both stopped.
 * @param dt Current step duration [s].
 * @param deadband Normal integration band [stroke units].
 * @return Effective band; stationary upper targets may narrow it. Moving
 * targets, lower positions, invalid feedback and research profiles retain the
 * input. */
float VP37_prepareUpperHolding(VP37Pump *self, bool settled, float dt,
                               float deadband);

// ── vp37_feedback.c ─────────────────────────────────────────────────────────
/** @brief Position a reading measures on the sensor scale: the baseline minus
 * the filtered value, signed, without the Adjustometer's magnitude and zero
 * hold.
 * @param reading Non-NULL reading from the fast frame. */
static inline int32_t
VP37_readingPosition(const adjustometer_reading_t *reading) {
  return (int32_t)reading->baselineHz - (int32_t)reading->signalHz;
}
/** @brief Whether a reading measures a position at all: its frequency and
 * baseline mean nothing during signal loss or before the baseline locks.
 * @param reading Non-NULL reading from the fast frame. */
static inline bool
VP37_readingHasPosition(const adjustometer_reading_t *reading) {
  return (reading->status &
          (ADJ_STATUS_SIGNAL_LOST | ADJ_STATUS_BASELINE_PENDING)) == 0U;
}
bool VP37_updateAdjustometerPosition(VP37Pump *self);
#define VP37_CALIBRATION_ATTEMPTS 3U
struct VP37CalibrationReference {
  int32_t restHz;
  int32_t topHz;
  int16_t fuelTempDeciC;
};
uint16_t VP37_normalizePosition(int32_t position, int32_t min, int32_t max);
bool VP37_startupCalibration(VP37Pump *self,
                             const VP37CalibrationStorage *storage);
/** @brief Bottom of the stroke in effect on the sensor scale. */
static inline int32_t VP37_sensorMin(const VP37Feedback *feedback) {
  return feedback->calibratedMin;
}

/** @brief Top of the stroke in effect on the sensor scale. */
static inline int32_t VP37_sensorMax(const VP37Feedback *feedback) {
  return feedback->calibratedMax;
}

/**
 * @brief Convert a reading on the sensor scale into stroke units.
 * @param feedback Feedback with the ends in effect on both scales.
 * @param sensor Reading [sensor units].
 * @return The position [stroke units], rounded; adjustMin without a stroke.
 */
int32_t VP37_strokePosition(const VP37Feedback *feedback, int32_t sensor);
#if VP37_TELEMETRY_ENABLED
/** @brief Measure the upper endpoint without committing a new calibration.
 * @param self Calibrated control-core pump, released at zero demand and I=0.
 * @param maximum Non-NULL output, changed only on successful settling.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_ESTATE unless released and allowed,
 * or HAL_ETIMEOUT when valid settling is not obtained within one second.
 * @note Drives the calibration PWM for 200..1000 ms, logs each feedback frame,
 * then writes zero on every started-probe exit. PID/calibration are retained;
 * control clocks restart after the intentional pause. Bench diagnostics only;
 * it neither reads nor switches the stop valve.
 */
hal_status_t VP37_probeCalibrationMaximum(VP37Pump *self, int32_t *maximum);
#endif

// ── vp37_adjustometer.c ─────────────────────────────────────────────────────
/** @brief Poll the Adjustometer until its baseline is ready, feeding the
 * watchdog; false after VP37_ADJUSTOMETER_BASELINE_WAIT_MS. */
bool VP37_waitForAdjustometerBaseline(VP37Pump *self);

// ── vp37_compensation.c ─────────────────────────────────────────────────────
/** @brief Copy a completed ADC block, even between position steps.
 * @param self Non-NULL pump owned by core 1.
 * @return Scan poll status; updates acquisition counters without reduction. */
hal_status_t VP37_acquireCurrentScan(VP37Pump *self);
void VP37_updateVoltageCorrection(VP37Pump *self, float dt);
/** @brief The ECU supply from its own divider [V], 0 when the conversion
 * fails. Reads the divider once; any core that owns the pump may call it. */
float VP37_readLocalSupplyVolts(void);
/** @brief Whether a valid fuel reading may affect the existing control model.
 * Zero and negative Celsius remain outside its admitted range, independently
 * of sensor validity. This does not qualify cold actuator operation. */
bool VP37_temperatureControlAvailable(float fuelTempC, uint8_t status);
void VP37_updateTemperatureCorrection(VP37Pump *self, float dt);
void VP37_updateDriveCorrection(VP37Pump *self, float dt);
void VP37_updateThermalScale(VP37Pump *self, float dt, bool hold);

/** @brief The thermal multiplier's source in force: the measured drive
 * resistance once it is used, the fuel-temperature model before; both stay
 * within VP37_TEMPERATURE_FACTOR_MIN..MAX. */
static inline float VP37_thermalSource(const VP37Pump *self) {
  return self->thermal.driveCompensationUsed
             ? self->thermal.driveCorrection
             : self->thermal.temperatureCorrection;
}

// ── vp37_current_control.c ─────────────────────────────────────────────────
/** @brief Clear current feedback/history while preserving its enable switch.
 * @param self Non-NULL pump owned by the control core. */
void VP37_resetCurrentControl(VP37Pump *self);
/** @brief Update bounded current correction from a matching past PWM period.
 * @param self Non-NULL pump owned by the control core.
 * @param dt Elapsed control time [s]; invalid/long steps clear feedback.
 * @note Call before computing position-PID output limits. Invalid observations
 * release correction with a bounded slope; rest clears it immediately. */
void VP37_updateCurrentControl(VP37Pump *self, float dt);
/** @brief Match the latest healthy current capture to its latched command.
 * @param self Non-NULL pump owned by the control core.
 * @param nowUs Current local microsecond timestamp.
 * @return Matched command, or NULL for stale, invalid or ambiguous
 * observations.
 * @note The pointer remains valid until the next capture or history change. */
const VP37CurrentCommand *VP37_matchCurrentSample(const VP37Pump *self,
                                                  uint32_t nowUs);
/** @brief Check that the present drive still belongs to its quiet window.
 * @param self Non-NULL pump owned by the control core.
 * @param nowUs Current local microsecond timestamp.
 * @return True after a continuous quiet command, position and supply interval.
 */
bool VP37_driveIsSettled(const VP37Pump *self, uint32_t nowUs);
/** @brief Record the position command that the next PWM period may apply.
 * @param self Non-NULL pump owned by the control core.
 * @param nominalPWM FF+position PID in nominal PWM counts, before current trim.
 * @param deliveredPWM Actual duty after all multipliers and limits.
 * @param writtenUs Local timestamp immediately before writing PWM [us]. */
void VP37_recordCurrentCommand(VP37Pump *self, float nominalPWM,
                               int32_t deliveredPWM, uint32_t writtenUs);

// ── vp37_control.c ──────────────────────────────────────────────────────────
float VP37_feedForward(VP37Pump *self, int32_t position);
float VP37_integralLimit(const VP37Pump *self);
float VP37_integralDeadband(const VP37Pump *self);
/**
 * @brief Apply the derivative gain for this target without clearing PID
 * history.
 * @param self Non-NULL controller with a calibrated stroke; pidDtUs supplies
 * the elapsed control time in microseconds.
 * @param targetSettled True when the target is stationary and its ramp has
 * ended.
 * @note Activation follows the settled state through a 50 ms low-pass filter,
 * so a renewed ramp fades the added damping without clearing its history.
 * The position weight rises across 85..90% of slewed demand. At or below 85%,
 * at rest, or with the addition disabled, the blend clears immediately and
 * only the configured base gain remains in force.
 */
void VP37_updateDerivativeGain(VP37Pump *self, bool targetSettled);
void VP37_updateIntegralHold(VP37Pump *self, bool targetSettled);
void VP37_transferIntegralToMapTrim(VP37Pump *self);
/**
 * @brief Record the correction of a settled hold for the next release.
 * @param self VP37 controller instance to update.
 * @param targetStanding The target stands: a lone rising step, or one that
 * has not changed for VP37_TARGET_STABLE_MS.
 * @param targetSettled The target stands and the slewed demand has reached it.
 * @param dt Control period [s].
 * @note Runs after the command is composed. Only a hold settled for
 * VP37_RELEASE_TRIM_SETTLE_S with a free command counts. The first such hold
 * since rest, or an earlier target that does not stand, ends the approach from
 * rest: it asks the next correction step to move the trim into the integral,
 * keeping the drive, so later moves carry the correction the way the integral
 * does. From then on the drive does not read the knots, so the end of each
 * recorded hold moves the knots around it part of the way towards it.
 */
void VP37_noteReleaseTrimHold(VP37Pump *self, bool targetStanding,
                              bool targetSettled, float dt);
/**
 * @brief Let the release trim follow the position again.
 * @param self VP37 controller instance to update.
 * @note For the release at rest and for a reset of the correction, which
 * drops whatever trim the integral had taken over.
 */
void VP37_restoreReleaseTrim(VP37Pump *self);
/**
 * @brief Release at rest: let the trim follow the position again and learn a
 * hold that is still recorded.
 * @param self VP37 controller instance to update.
 * @note Runs with the drive off and the integral cleared, so the next approach
 * starts with part of each hold's correction in its feedforward and the
 * command never jumps while driving. A hold is still recorded here only when
 * its trim never moved into the integral, such as one whose correction stayed
 * saturated.
 */
void VP37_commitReleaseTrim(VP37Pump *self);

// ── vp37_snapshot.c ─────────────────────────────────────────────────────────
/** @brief Publish the pump; control core only, at the end of a step. */
void VP37_publish(VP37Pump *self);
/** @brief Publish a stop made outside the step, once; control core only. */
void VP37_publishStop(VP37Pump *self);
#if VP37_TELEMETRY_ENABLED
/** @brief The telemetry of the last publication as the control core built
 * it; control core only. */
const VP37Telemetry *VP37_publishedTelemetry(void);
#endif

// ── vp37_telemetry.c ────────────────────────────────────────────────────────
#if VP37_TELEMETRY_ENABLED
/** @brief Append the published step to a running trace; control core. */
void VP37_traceRecord(const VP37Pump *self);
/** @brief Complete a running trace without a sample; control core. */
void VP37_traceStop(void);
/** @brief Reserve the idle trace buffer before calibration; control core.
 * @return HAL_OK, or HAL_EBUSY if an earlier capture is still owned. */
hal_status_t VP37_calibrationTraceBegin(bool startupCheck);

hal_status_t VP37_calibrationTraceAppend(void);
/** @brief Retain a non-NULL estimator input and applied PWM; control core. */
void VP37_calibrationTraceRecord(const adjustometer_reading_t *reading,
                                 uint16_t pwm, VP37CalibrationPhase phase);
/** @brief Save the measured MIN/MAX before checking the return window. */
void VP37_calibrationTraceMeasure(const VP37Pump *self, bool minSettled,
                                  bool maxSettled);
/** @brief Publish the window and installed axis from a non-NULL pump. */
void VP37_calibrationTraceEnd(const VP37Pump *self, bool restSettled,
                              int32_t restPosition);
/** @brief Publish a probe capture after PWM is zero; control core.
 * @param self Non-NULL pump whose calibration remains unchanged.
 * @param pwm Applied probe command.
 * @param settled Whether the probe qualified a stable endpoint.
 * @param maximum Measured endpoint [sensor units], meaningful only when
 * settled. */
void VP37_calibrationProbeEnd(const VP37Pump *self, uint16_t pwm, bool settled,
                              int32_t maximum);
#endif

#ifdef __cplusplus
}
#endif

#endif
