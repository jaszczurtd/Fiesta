#pragma once
// A calibrated pump ready for VP37_process(), set up against whichever board
// services the including fixture provides. Shared by the module fixture and
// the ECU one, so the pump defaults exist once.
#include "../vp37_internal.h"
#include <string.h>

/** Baseline frequency the test frames carry [Hz]; any locked value works. */
#define VP37_TEST_BASELINE_HZ 400000U

/** @brief Fresh feedback for tests that supply only position and auxiliary
 * data. The frame measures @p position the way the VP37 module reads it,
 * baseline minus filtered frequency, and carries the same number in pulseHz,
 * the field the reader tests decode. */
static inline adjustometer_feedback_t vp37TestFeedback(int16_t position,
                                                       uint8_t voltage,
                                                       int16_t fuelTemp,
                                                       uint8_t status) {
  static uint32_t number = 0U;
  adjustometer_feedback_t sample = {0};
  sample.pulseHz = position;
  sample.baselineHz = VP37_TEST_BASELINE_HZ;
  sample.filteredHz = (uint32_t)((int32_t)VP37_TEST_BASELINE_HZ - position);
  sample.voltage = voltage;
  sample.fuelTemp = fuelTemp;
  sample.status = status;
  sample.number = ++number;
  sample.measuredUs = hal_micros();
  return sample;
}

static inline void vp37SetupCalibratedPump(VP37Pump *pump,
                                           const VP37Callbacks *callbacks) {
  memset(pump, 0, sizeof(*pump));
  (void)VP37_setCallbacks(pump, callbacks);
  pump->pid.controller = hal_pid_controller_create();
  pump->vp37Initialized = true;
  pump->feedback.calibrationDone = true;
  pump->feedback.calibratedMin = 100;
  pump->feedback.calibratedMax = 9100;
  pump->feedback.adjustMin = pump->feedback.calibratedMin;
  pump->feedback.adjustMax = pump->feedback.calibratedMax;
  // Readings convert one to one: the installed ends on the sensor scale of
  // the test frames are the stroke the tests address.
  // No demand and no ramp yet; the flags of the zeroed pump say so.
  pump->demand.requestedPercent = -1.0f;
  // The tests address the whole calibrated travel; the limit has its own.
  pump->demand.physicalLimitPercent = (float)VP37_PERCENT_MAX;
  pump->demand.topArrivalDecel = VP37_TOP_ARRIVAL_DECEL_PERCENT_PER_S2;
  pump->feedforward.motionRateCap = VP37_PWM_FF_MOTION_RATE_CAP_PERCENT_PER_S;
  pump->pidTimeUpdate = VP37_PID_TIME_UPDATE;
  pump->pid.researchReferenceWeight = 1.0f;
  pump->pid.descentIntegralRetainedShare = VP37_DESCENT_INTEGRAL_RETAINED_SHARE;
  pump->pid.topKd = VP37_PID_TOP_KD;
  pump->pid.integralHoldConfirmMs = VP37_INTEGRAL_HOLD_CONFIRM_MS;
  pump->pid.integralHoldMeanEnterHz = VP37_INTEGRAL_HOLD_MEAN_ENTER_HZ;
  pump->feedforward.motionBoostUp = VP37_PWM_FF_MOTION_BOOST;
  pump->feedforward.motionBoostDown = VP37_PWM_FF_DESCENT_BOOST;
  pump->thermal.temperatureCorrection = 1.0f;
  pump->thermal.temperatureCompensationWeight = 1.0f;
  pump->thermal.driveResistance = VP37_DRIVE_REFERENCE_OHMS;
  pump->thermal.driveCorrection = 1.0f;
  pump->supply.heldVolts = VP37_NOMINAL_VOLTAGE;
  pump->supply.ready = false;
  pump->feedback.lastStatus = ADJ_STATUS_OK;
  VP37_setVP37PID(pump, VP37_PID_KP, VP37_PID_KI, VP37_PID_KD, false);
  hal_pid_controller_set_tf(pump->pid.controller, VP37_PID_TF);
  hal_pid_controller_set_max_integral(pump->pid.controller,
                                      VP37_PID_MAX_INTEGRAL);
}
