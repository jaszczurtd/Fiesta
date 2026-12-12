// VP37 injection pump: lifecycle, demand and the control cycle. The cycle
// runs on the control core, calls into the other units of the module in the
// order the command is built: feedback, feedforward, the multipliers, the
// correction loop, the output, and ends by publishing the pump.

#include "vp37_internal.h"

#include "../vp37_drive_config.h"
#include <math.h>
#include <string.h>

/** @brief What one control step carries between its stages. */
typedef struct {
  float dt;                  /**< Control period [s]. */
  bool stationaryTarget;     /**< A single step, or a tracked target that has
                                stood for VP37_TARGET_STABLE_MS. */
  bool previousDesiredValid; /**< The ramp had a position before this step. */
  int32_t previousDesired;   /**< Desired position before this step [Hz];
                                meaningful with previousDesiredValid. */
  float previousPosition;    /**< Slewed position before this step. */
  float ki;                  /**< Integral gain in force this step. */
  float outputScale;         /**< Supply multiplier times thermal multiplier. */
} VP37Cycle;

static void VP37_positionCycle(VP37Pump *self);
static void VP37_beginCycle(const VP37Pump *self, VP37Cycle *cycle);
static void VP37_rampDemand(VP37Pump *self, const VP37Cycle *cycle);
static void VP37_blendMotion(VP37Pump *self, const VP37Cycle *cycle);
static void VP37_updateAuthority(VP37Pump *self, VP37Cycle *cycle);
static void VP37_updateMultipliers(VP37Pump *self, VP37Cycle *cycle);
static int32_t VP37_demandTop(const VP37Pump *self);
static bool VP37_releaseAtRest(VP37Pump *self);
static void VP37_boundCorrection(VP37Pump *self, const VP37Cycle *cycle);
static bool VP37_stepCorrection(VP37Pump *self, const VP37Cycle *cycle);
static void VP37_composeCommand(VP37Pump *self, const VP37Cycle *cycle);
static void VP37_writeQuantityPWM(VP37Pump *self, int32_t pwm);
TESTABLE_STATIC int32_t VP37_latchLockStep(VP37LatchLock *lock,
                                           uint32_t stepStartUs,
                                           uint32_t periodUs, bool latchFresh,
                                           uint32_t latchUs);
TESTABLE_STATIC uint32_t VP37_latchLockWantedLead(const VP37LatchLock *lock,
                                                  uint32_t periodUs);
TESTABLE_STATIC void VP37_latchLockNoteWrite(VP37LatchLock *lock,
                                             uint32_t writeOffsetUs);

static bool VP37_alwaysAllowDrive(void) { return true; }
static void VP37_noWatchdog(void) {}
static const char *VP37_noTestName(void) { return NULL; }
static uint32_t VP37_noCyclicDelay(void) { return 0U; }

hal_status_t VP37_setCallbacks(VP37Pump *self, const VP37Callbacks *callbacks) {
  hal_status_t status = HAL_EINVAL;
  if ((self != NULL) && (callbacks != NULL) &&
      (callbacks->writeQuantityPwm != NULL) &&
      (callbacks->writeTimingPwm != NULL) &&
      (callbacks->setStopValveOpen != NULL) &&
      (callbacks->stopValveOpen != NULL) &&
      (callbacks->adjustometerTransfer != NULL)) {
    if (self->vp37Initialized || self->servicesFixed) {
      status = HAL_ESTATE;
    } else {
      self->callbacks = *callbacks;
      if (self->callbacks.driveAllowed == NULL) {
        self->callbacks.driveAllowed = VP37_alwaysAllowDrive;
      }
      if (self->callbacks.feedWatchdog == NULL) {
        self->callbacks.feedWatchdog = VP37_noWatchdog;
      }
      if (self->callbacks.activeTestName == NULL) {
        self->callbacks.activeTestName = VP37_noTestName;
      }
      if (self->callbacks.cyclicDelayMs == NULL) {
        self->callbacks.cyclicDelayMs = VP37_noCyclicDelay;
      }
      status = HAL_OK;
    }
  }
  return status;
}

/** @brief Whether VP37_setCallbacks() has run; the entry points that reach
 * the hardware check it, the control step runs only after VP37_init(). */
static bool VP37_hasCallbacks(const VP37Pump *self) {
  return self->callbacks.writeQuantityPwm != NULL;
}

const char *VP37_initStatusName(VP37InitStatus status) {
  const char *name;
  switch (status) {
  case VP37_INIT_OK:
    name = "ok";
    break;
  case VP37_INIT_ALREADY_INITIALIZED:
    name = "already running";
    break;
  case VP37_INIT_BASELINE_NOT_READY:
    name = "no baseline";
    break;
  case VP37_INIT_PID_CREATE_FAILED:
    name = "pid failed";
    break;
  case VP37_INIT_CALIBRATION_FAILED:
    name = "cal failed";
    break;
  case VP37_INIT_OUTPUT_UNAVAILABLE:
    name = "no output";
    break;
  case VP37_INIT_CALIBRATION_INTERRUPTED:
    name = "cal interrupted";
    break;
  default:
    name = "unknown";
    break;
  }
  return name;
}

bool VP37_checkDriveHandover(VP37Pump *self, uint32_t baselineHz) {
  return (self != NULL) && VP37_hasCallbacks(self) &&
         VP37_updateAdjustometerPosition(self) && self->feedback.fresh &&
         VP37_readingHasPosition(&self->adjustometer.last) &&
         VP37_calibrationSupplyValid() &&
         (self->adjustometer.last.baselineHz == baselineHz) &&
         self->callbacks.driveAllowed();
}

VP37InitStatus VP37_init(VP37Pump *self) {
  return VP37_initWithCalibration(self, NULL);
}

VP37InitStatus VP37_initWithCalibration(VP37Pump *self,
                                        const VP37CalibrationStorage *storage) {
  if (self == NULL) {
    return VP37_INIT_OUTPUT_UNAVAILABLE;
  }
  if (self->vp37Initialized) {
    return VP37_INIT_ALREADY_INITIALIZED;
  }
  if (!VP37_hasCallbacks(self)) {
    return VP37_INIT_OUTPUT_UNAVAILABLE;
  }
  self->servicesFixed = true;
  const bool controlsValve = (storage == NULL) || storage->closesStopValve;

  if (storage != NULL) {
    self->feedback.calibrationDone = false;
    self->callbacks.writeQuantityPwm(0);
    self->callbacks.writeTimingPwm(0);
  }
  if (controlsValve) {
    // The pump delivers no fuel while the calibration moves the actuator.
    self->callbacks.setStopValveOpen(false);
  }
  if (!VP37_waitForAdjustometerBaseline(self)) {
    derr_limited("VP37 init baseline",
                 "VP37 adjustometer baseline not ready, cannot initialize");
    return VP37_INIT_BASELINE_NOT_READY;
  }

  self->pid.researchFreezeMask = 0U;
  self->pid.researchMotionIntegralGate = false;
  self->pid.researchSlowDamping = false;
  self->pid.researchRampDamping = false;
  self->pid.researchUpperDeadband = false;
  self->pid.researchRampBraking = false;
  self->pid.researchDescentIntegralUnwind = false;
  self->pid.descentIntegralRetainedShare = VP37_DESCENT_INTEGRAL_RETAINED_SHARE;
  self->pid.researchReferenceWeight = 1.0f;
  VP37_resetMotionIntegralGate(self);
  VP37_resetUpperHolding(self);
  VP37_resetSlowDamping(self);
  self->pid.fullRangePrototype = false;
  self->pid.septemberReference = false;
  self->demand.requestedPercent = -1;
  self->demand.physicalLimitPercent = (float)VP37_PHYSICAL_LIMIT_PERCENT;
  self->demand.topArrivalDecel = VP37_TOP_ARRIVAL_DECEL_PERCENT_PER_S2;
  self->currentControl.enabled = true;
  VP37_resetCurrentControl(self);
  self->feedback.calibrationDone = false;
  // Positions are signed: validity flags, not values, say what is missing.
  self->demand.target = 0;
  self->demand.targetValid = false;
  self->demand.desired = 0;
  self->demand.desiredPosition = 0.0f;
  self->demand.desiredValid = false;
  self->feedback.position = 0;
  self->feedback.sensorPosition = 0;
  self->feedback.positionValid = false;
  self->feedback.commLostSince = 0;
  self->feedback.commFailed = false;
  self->feedback.acceptedUs = 0U;
  self->feedback.acceptedValid = false;
  self->pid.error = 0;
  self->feedforward.pwm = VP37_PWM_FF_AT_MIN;
  self->feedforward.riseBlend = 0.0f;
  self->feedforward.fallBlend = 0.0f;
  self->feedforward.motion = 0.0f;
  self->pid.correction = 0.0f;
  self->pid.positiveLimit = VP37_PID_CORR_LIMIT_POSITIVE_COLD;
  self->output.pwmValue = VP37_PWM_MIN;
  self->supply.correction = 1.0f;
  self->supply.inputVolts = VP37_NOMINAL_VOLTAGE;
  self->supply.heldVolts = VP37_NOMINAL_VOLTAGE;
  self->supply.ready = false;
  self->supply.frozen = false;
  self->output.lastPWMval = -1;
  self->output.finalPWM = VP37_PWM_MIN;
  self->supply.localVolts = 0.0f;
  self->supply.overRange = false;
  self->supply.faults = 0U;
  self->pidTimeUpdate = VP37_PID_TIME_UPDATE;
  self->pid.tf = VP37_PID_TF;
  self->pid.topKd = VP37_PID_TOP_KD;
  self->pid.topDBlend = 0.0f;
  self->feedback.lastStatus = ADJ_STATUS_SIGNAL_LOST;
  self->pid.saturatedHigh = false;
  self->pid.integralHold = false;
  self->pid.integralHoldEnterPending = false;
  self->pid.integralHoldConfirmMs = VP37_INTEGRAL_HOLD_CONFIRM_MS;
  self->pid.integralHoldReleasePending = false;
  self->pid.integralHoldReleaseStartedMs = 0U;
  self->pid.integralHoldMeanError = 0.0f;
  self->pid.integralHoldOffsetMs = VP37_INTEGRAL_HOLD_OFFSET_MS;
  self->pid.integralHoldMeanEnterHz = VP37_INTEGRAL_HOLD_MEAN_ENTER_HZ;
  self->pid.integralHoldOffsetPending = false;
  self->pid.integralHoldOffsetStartedMs = 0U;
  self->controlStarted = false;
  self->pidStarted = false;
  self->pidDtUs = 0U;
  self->controlSequence = 0U;
  self->controlDtUs = 0U;
  self->controlDueUs = 0U;
  self->controlLateUs = 0U;
  self->controlLateWindowUs = 0U;
  self->controlLateMaxUs = 0U;
  self->controlOverruns = 0U;
  (void)memset(&self->latchLock, 0, sizeof(self->latchLock));
  self->controlExecUs = 0U;
  self->pid.terms = (hal_pid_terms_t){0};
  self->pid.softFloorActive = false;
  self->output.pwmLimited = false;
  self->demand.atRest = false;
  self->thermal.temperatureCorrection = 1.0f;
  self->thermal.temperatureCompensationWeight = 1.0f;
  self->thermal.observationEnabled = true;
  self->supply.cycleEnabled = true;
  self->supply.cycleUsed = false;
  self->supply.cycleValid = false;
  self->supply.cycleAgeUs = 0U;
  self->supply.predictionSampleUs = 0U;
  self->supply.predictionSampleVolts = 0.0f;
  self->supply.voltageSlope = 0.0f;
  self->supply.predictionVolts = 0.0f;
  self->supply.predictionReady = false;
  self->thermal.temperatureReady = false;
  self->thermal.cycleValid = false;
  self->thermal.cycleSettled = false;
  self->thermal.cycleAmps = 0.0f;
  self->thermal.cycleVolts = 0.0f;
  self->thermal.cyclePwm = 0;
  self->thermal.cycleDrive = 0;
  self->thermal.cycleUs = 0U;
  (void)memset(&self->scan.cycleResult, 0, sizeof(self->scan.cycleResult));
  self->scan.cycleResultStatus = HAL_NONE;
  self->scan.cycleResultSequence = 0U;
  self->scan.lastSequence = 0U;
  self->scan.blocks = 0U;
  self->scan.collectUs = 0U;
  self->scan.reducedUs = 0U;
  self->scan.gaps = 0U;
  self->scan.frameNs = 0U;
  self->scan.running = false;
  self->thermal.driveResistance = VP37_DRIVE_REFERENCE_OHMS;
  self->thermal.driveObservationOhms = 0.0f;
  self->thermal.driveLearning = false;
  self->thermal.driveLearnedSamples = 0U;
  self->thermal.driveCorrection = 1.0f;
  self->thermal.driveSamples = 0U;
  self->thermal.driveUpdatedMs = 0U;
  self->thermal.driveObservedMs = 0U;
  self->thermal.driveFirstSampleMs = 0U;
  self->thermal.driveLastCycleUs = 0U;
  self->thermal.driveCycleSeen = false;
  self->thermal.driveVoltageReference = 0.0f;
  self->thermal.driveVoltageChangedMs = 0U;
  self->thermal.driveVoltageReady = false;
  self->thermal.driveVoltageSettled = false;
  self->thermal.driveResistanceReady = false;
  self->thermal.driveCompensationEnabled = true;
  self->thermal.driveCompensationUsed = false;
  self->thermal.scale = 1.0f;
  self->thermal.scaleReady = false;
  self->thermal.scaleHoldEnabled = VP37_THERMAL_HOLD_DEFAULT;
  self->thermal.scaleHoldCurrent = VP37_THERMAL_HOLD_CURRENT_DEFAULT;
  self->thermal.scaleHeld = false;
  self->thermal.scaleHeldBase = 0.0f;
  self->thermal.scaleHeldFloor = 0.0f;
  self->thermal.scaleArrived = false;
  self->pid.integralDeadbandTopHz = VP37_PID_DEADBAND_TOP_HZ;
  self->pid.integralDeadbandHz = (float)VP37_PID_DEADBAND;
  self->feedforward.motionBoostUp = VP37_PWM_FF_MOTION_BOOST_DEFAULT;
  self->feedforward.motionBoostDown = VP37_PWM_FF_DESCENT_BOOST;
  self->feedforward.motionRateCap = VP37_PWM_FF_MOTION_RATE_CAP_PERCENT_PER_S;
  for (uint32_t i = 0U; i < COUNTOF(self->feedforward.mapTrim); i++) {
    self->feedforward.mapTrim[i] = 0.0f;
  }
  self->feedforward.mapTrimApplied = 0.0f;
  self->feedforward.mapTrimEnabled = false;
  self->pid.integralHoldEntered = false;
  self->feedforward.mapTrimTransfers = 0U;
  for (uint32_t i = 0U; i < COUNTOF(self->feedforward.releaseTrim); i++) {
    self->feedforward.releaseTrim[i] = 0.0f;
  }
  self->feedforward.releaseTrimApplied = 0.0f;
  self->feedforward.releaseTrimHoldPercent = 0.0f;
  self->feedforward.releaseTrimHoldPwm = 0.0f;
  self->feedforward.releaseTrimSettledS = 0.0f;
  self->feedforward.releaseTrimHoldValid = false;
  self->feedforward.releaseTrimCommits = 0U;
  self->feedforward.releaseTrimHandoverPending = false;
  self->feedforward.releaseTrimHandedOver = false;
  self->feedforward.releaseTrimRemainder = 0.0f;
  // The bench cap equals the bottom of the position profile, so it only ever
  // limits what a console command lowered.
#if VP37_TELEMETRY_ENABLED
  self->pid.integralOverride = VP37_BENCH_INTEGRAL_CAP_PWM;
#else
  self->pid.integralOverride = 0.0f;
#endif

  if (self->pid.controller == NULL) {
    self->pid.controller = hal_pid_controller_create();
    if (self->pid.controller == NULL) {
      derr("VP37 init failed: cannot create PID controller");
      return VP37_INIT_PID_CREATE_FAILED;
    }
  }

  VP37_setVP37PID(self, VP37_PID_KP, VP37_PID_KI, VP37_PID_KD, false);
  hal_pid_controller_set_tf(self->pid.controller, self->pid.tf);
  hal_pid_controller_set_max_integral(self->pid.controller,
                                      VP37_PID_MAX_INTEGRAL);

  self->callbacks.writeTimingPwm(0);

  if (!VP37_startupCalibration(self, storage)) {
    (void)VP37_updateAdjustometerPosition(self);
    if (controlsValve) {
      VP37_setStopValveOpen(self, false);
    }
    return self->feedback.calibrationInterrupted
               ? VP37_INIT_CALIBRATION_INTERRUPTED
               : VP37_INIT_CALIBRATION_FAILED;
  }
  const uint32_t calibrationBaseline = self->adjustometer.last.baselineHz;
  if (storage == NULL) {
    (void)VP37_updateAdjustometerPosition(self);
  } else if (!VP37_checkDriveHandover(self, calibrationBaseline)) {
    // The axis qualified; the conditions to hand it over did not hold.
    self->feedback.calibrationDone = false;
    self->feedback.calibrationInterrupted = true;
    return VP37_INIT_CALIBRATION_INTERRUPTED;
  } else {
    /* The axis qualified and the drive takes it over. */
  }
  self->demand.targetValid = false;
  // Calibration leaves the actuator at the bottom, so the first demand ramps
  // from there. It used to jump straight to its target: a pedal already
  // pressed at start threw the actuator across the stroke with no ramp and
  // no arrival brake.
  self->demand.desired = self->feedback.adjustMin;
  self->demand.desiredPosition = (float)self->feedback.adjustMin;
  self->demand.desiredValid = true;

  if (controlsValve) {
    VP37_setStopValveOpen(self, self->feedback.calibrationDone);
  }
  if (controlsValve && self->feedback.calibrationDone &&
      !self->callbacks.stopValveOpen()) {
    // A valve output that does not read back open leaves the engine without
    // fuel, or opens the valve later with any other write to the same
    // expander. Withdraw the request and hold the command at zero.
    VP37_setStopValveOpen(self, false);
    self->callbacks.writeQuantityPwm(0);
    self->feedback.calibrationDone = false;
    self->feedback.calibrationInterrupted = true;
    derr("VP37 init: the stop valve output did not open");
    return VP37_INIT_CALIBRATION_INTERRUPTED;
  }

  self->vp37Initialized = true;
  VP37_publish(self);
  return VP37_INIT_OK;
}

void VP37_setStopValveOpen(VP37Pump *self, bool open) {
  if (VP37_hasCallbacks(self)) {
    self->callbacks.setStopValveOpen(open);
    VP37_recordDiagnostic(self, VP37_DIAG_STOP_VALVE, open ? 1U : 0U, 0U);
  }
}

void VP37_stop(VP37Pump *self) {
  self->pid.researchFreezeMask = 0U;
  self->pid.researchMotionIntegralGate = false;
  self->pid.researchSlowDamping = false;
  self->pid.researchRampDamping = false;
  self->pid.researchUpperDeadband = false;
  self->pid.researchRampBraking = false;
  self->pid.researchDescentIntegralUnwind = false;
  self->pid.descentIntegralRetainedShare = VP37_DESCENT_INTEGRAL_RETAINED_SHARE;
  self->pid.researchReferenceWeight = 1.0f;
  VP37_resetMotionIntegralGate(self);
  VP37_resetUpperHolding(self);
  VP37_resetSlowDamping(self);
  VP37_resetCurrentControl(self);
  self->vp37Initialized = false;
  self->output.finalPWM = 0;
  self->output.lastPWMval = 0;
  if (VP37_hasCallbacks(self)) {
    self->callbacks.writeQuantityPwm(0);
  }
  VP37_setStopValveOpen(self, false);
}

bool VP37_isReady(const VP37Pump *self) {
  return self->vp37Initialized && self->feedback.calibrationDone;
}

bool VP37_isStopValveOpen(VP37Pump *self) {
  return VP37_hasCallbacks(self) && self->callbacks.stopValveOpen();
}

/**
 * @brief Whether the instance can take a demand at all.
 * @param self Controller instance to check.
 * @return HAL_OK when a demand may be published, HAL_EINVAL for NULL, or
 * HAL_ESTATE while the stroke has not been calibrated.
 */
static hal_status_t VP37_demandAcceptance(const VP37Pump *self) {
  hal_status_t status = HAL_OK;
  if (self == NULL) {
    status = HAL_EINVAL;
  } else if (!self->feedback.calibrationDone) {
    status = HAL_ESTATE;
  } else {
    // Calibrated and ready to take a demand.
  }
  return status;
}

bool VP37_physicalLimitValid(float percent) {
  return isfinite(percent) && (percent > (float)VP37_PERCENT_MIN) &&
         (percent <= (float)VP37_PERCENT_MAX);
}

/**
 * @brief Highest position a demand may reach.
 * @param self Controller instance with a calibrated stroke.
 * @return The calibrated position at the physical limit.
 */
static int32_t VP37_demandTop(const VP37Pump *self) {
  const float travel =
      (float)self->feedback.adjustMax - (float)self->feedback.adjustMin;
  return self->feedback.adjustMin +
         (int32_t)lroundf(travel * self->demand.physicalLimitPercent * 0.01f);
}

/**
 * @brief Hand one accepted demand to the control loop.
 * @param self Controller instance, already checked and calibrated.
 * @param percent Position in percent of the usable stroke.
 * @param target The same position [stroke units].
 * @note Every entry point ends here, so the loop sees one demand whichever
 * unit the caller works in, and the settle timer restarts only when the
 * target really moves.
 */
static void VP37_publishDemand(VP37Pump *self, float percent, int32_t target) {
  self->demand.requestedPercent = percent;
  if (!self->demand.targetValid || (target != self->demand.target)) {
    // A target that changes again within the settle time is being tracked;
    // a lone rising step is a standing target from its first cycle. A lone
    // falling step keeps the moving assist for the settle time: the descent
    // is not braked, and it started slower without it.
    const bool falling = self->demand.desiredValid &&
                         ((float)target < self->demand.desiredPosition);
    self->demand.targetMoving =
        falling || !hal_millis_deadline_expired(self->demand.targetChangedMs,
                                                VP37_TARGET_STABLE_MS);
    self->demand.targetChangedMs = hal_millis();
  }
  self->demand.target = target;
  self->demand.targetValid = true;
}

/**
 * @brief Position a percent demand stands for on the stroke.
 * @param self Calibrated controller instance.
 * @param percent Demand already clamped to 0..100 %.
 * @return The position between the bottom and the physical limit [stroke
 * units].
 */
static int32_t VP37_percentTarget(const VP37Pump *self, float percent) {
  return (int32_t)hal_math_map_f32(percent, 0.0f, 100.0f,
                                   (float)self->feedback.adjustMin,
                                   (float)VP37_demandTop(self));
}

/**
 * @brief Percent a target stands for on the stroke.
 * @param self Calibrated controller instance.
 * @param target Position already clamped to the bottom and the physical
 * limit [stroke units].
 * @return The demand in percent of the usable stroke.
 */
static float VP37_targetPercent(const VP37Pump *self, int32_t target) {
  return hal_math_map_f32((float)target, (float)self->feedback.adjustMin,
                          (float)VP37_demandTop(self), 0.0f, 100.0f);
}

hal_status_t VP37_setPositionDemandPercentage(VP37Pump *self, float percent) {
  hal_status_t status = VP37_demandAcceptance(self);
  if (status == HAL_OK) {
    const bool valid = isfinite(percent);
    const float requested = valid ? hal_constrain(percent, 0.0f, 100.0f) : 0.0f;
    VP37_publishDemand(self, requested, VP37_percentTarget(self, requested));
    status = valid ? HAL_OK : HAL_EINVAL;
  }
  return status;
}

hal_status_t VP37_setPositionDemandValue(VP37Pump *self, int32_t value) {
  hal_status_t status = VP37_demandAcceptance(self);
  if (status == HAL_OK) {
    const int32_t target =
        hal_constrain(value, self->feedback.adjustMin, VP37_demandTop(self));
    // Percent follows the position, so telemetry and the rest policy read
    // the same demand whichever entry point set it.
    VP37_publishDemand(self, VP37_targetPercent(self, target), target);
  }
  return status;
}

JB_STATIC_ASSERT(VP37_POSITION_NORMALIZED_MAX == (unsigned)VP37_STROKE_UNITS,
                 "the normalized scale is the stroke units");

uint16_t VP37_normalizePosition(int32_t position, int32_t min, int32_t max) {
  const int64_t width = (int64_t)max - (int64_t)min;
  if (width <= 0) {
    return 0U;
  }
  const int64_t offset =
      (int64_t)hal_constrain(position, min, max) - (int64_t)min;
  const int64_t normalized =
      ((offset * (int64_t)VP37_POSITION_NORMALIZED_MAX) + (width / 2)) / width;
  return (uint16_t)normalized;
}

uint16_t VP37_getPositionDemandLimitNormalized(const VP37Pump *self) {
  if (VP37_demandAcceptance(self) != HAL_OK) {
    return 0U;
  }
  // Round up so asking for the limit reaches the precise existing cap.
  return (uint16_t)ceilf(self->demand.physicalLimitPercent *
                         ((float)VP37_POSITION_NORMALIZED_MAX / 100.0f));
}

static int32_t VP37_normalizedTarget(const VP37Pump *self, uint16_t value) {
  const int32_t min = self->feedback.adjustMin;
  const int64_t width = (int64_t)self->feedback.adjustMax - (int64_t)min;
  const int64_t scale = (int64_t)VP37_POSITION_NORMALIZED_MAX;
  const int64_t offset = ((width * (int64_t)value) + (scale / 2)) / scale;
  return hal_constrain((int32_t)((int64_t)min + offset), min,
                       VP37_demandTop(self));
}

hal_status_t VP37_setPositionDemandNormalized(VP37Pump *self, uint16_t value) {
  if (value > VP37_POSITION_NORMALIZED_MAX) {
    return HAL_EINVAL;
  }
  const hal_status_t status = VP37_demandAcceptance(self);
  if (status != HAL_OK) {
    return status;
  }
  if (self->feedback.adjustMax <= self->feedback.adjustMin) {
    return HAL_ESTATE;
  }
  const int32_t target = VP37_normalizedTarget(self, value);
  VP37_publishDemand(self, VP37_targetPercent(self, target), target);
  return HAL_OK;
}

int32_t VP37_getPositionDemandMinValue(const VP37Pump *self) {
  return ((self != NULL) && self->feedback.calibrationDone)
             ? self->feedback.adjustMin
             : VP37_POSITION_NONE;
}

int32_t VP37_getPositionDemandMaxValue(const VP37Pump *self) {
  return ((self != NULL) && self->feedback.calibrationDone)
             ? VP37_demandTop(self)
             : VP37_POSITION_NONE;
}

/**
 * @brief Whether zero demand has finished its descent and the drive rests.
 * @return True when the last demand was zero and the slewed target has reached
 * the calibrated bottom; always false when the release is compiled out.
 * @note One definition for the release and for the supply path: at rest no
 * current flows, so the local divider may be trained and the shunt capture
 * has nothing to offer. With VP37_PWM_DISABLE_AT_MIN_POSITION at 0 the loop
 * holds the bottom under drive and neither of those holds.
 */
bool VP37_demandAtRest(const VP37Pump *self) {
#if VP37_PWM_DISABLE_AT_MIN_POSITION
  return (self->demand.requestedPercent <= (float)VP37_PERCENT_MIN) &&
         (self->demand.desiredPosition <= (float)self->feedback.adjustMin);
#else
  (void)self;
  return false;
#endif
}

void VP37_setInjectionTiming(VP37Pump *self, int32_t angle) {
  if (VP37_hasCallbacks(self)) {
    const int32_t clamped = hal_constrain(angle, 0, 100);
    self->callbacks.writeTimingPwm(
        hal_map(clamped, 0, 100, TIMING_PWM_MIN, TIMING_PWM_MAX));
  }
}

bool HAL_RAM_FUNC(VP37_controlDueWithin)(const VP37Pump *self, uint32_t nowUs,
                                         uint32_t marginUs) {
  if (self == NULL) {
    return false;
  }
  const uint32_t remainingUs = self->controlDueUs - nowUs;
  return !self->controlStarted || ((int32_t)remainingUs <= (int32_t)marginUs);
}

/**
 * @brief Lead of the PWM write before the latch that keeps the position read
 * VP37_LATCH_LOCK_SAMPLE_LEAD_US ahead of the latch.
 * @param lock Lock state of the pump.
 * @param periodUs Control period of the grid, equal to the PWM period [us].
 * @return Wanted lead [us]: VP37_LATCH_LOCK_LEAD_US while no read-to-write time
 * is known or the step needs the whole distance, else the rest of the
 * distance, at most VP37_LATCH_LOCK_MAX_LEAD_US and below half the period.
 * @note A slow step keeps the shortest lead and so its write still meets the
 * latch; its read then lies further ahead, as before the read was locked.
 */
TESTABLE_STATIC uint32_t VP37_latchLockWantedLead(const VP37LatchLock *lock,
                                                  uint32_t periodUs) {
  const uint32_t processUs =
      lock->processScaled / VP37_LATCH_LOCK_PROCESS_DIVISOR;
  uint32_t wantedUs = VP37_LATCH_LOCK_LEAD_US;
  if ((processUs > 0U) && (processUs < VP37_LATCH_LOCK_SAMPLE_LEAD_US)) {
    const uint32_t restUs = VP37_LATCH_LOCK_SAMPLE_LEAD_US - processUs;
    if (restUs > wantedUs) {
      wantedUs = restUs;
    }
  }
  if (wantedUs > VP37_LATCH_LOCK_MAX_LEAD_US) {
    wantedUs = VP37_LATCH_LOCK_MAX_LEAD_US;
  }
  const uint32_t halfUs = periodUs / 2U;
  if ((halfUs > 0U) && (wantedUs >= halfUs)) {
    wantedUs = halfUs - 1U;
  }
  return wantedUs;
}

/**
 * @brief Record the PWM write of a driven step for the latch lock.
 * @param lock Lock state of the pump.
 * @param writeOffsetUs Step start to the PWM write [us].
 * @note The read-to-write time joins a running average, so a single slow step
 * (flash cache, a long scan) moves the wanted lead only by a share.
 */
TESTABLE_STATIC void VP37_latchLockNoteWrite(VP37LatchLock *lock,
                                             uint32_t writeOffsetUs) {
  lock->writeOffsetUs = writeOffsetUs;
  if (writeOffsetUs <= lock->readOffsetUs) {
    return;
  }
  const uint32_t processUs = writeOffsetUs - lock->readOffsetUs;
  if (lock->processScaled == 0U) {
    lock->processScaled = processUs * VP37_LATCH_LOCK_PROCESS_DIVISOR;
  } else {
    // The scaled sum keeps the fraction, so the average settles on the mean
    // instead of stopping within a divisor of it.
    lock->processScaled =
        (lock->processScaled + processUs) -
        (lock->processScaled / VP37_LATCH_LOCK_PROCESS_DIVISOR);
  }
}

/**
 * @brief Correction of the next control deadline that keeps the PWM write the
 * wanted time ahead of the hardware latch.
 * @param lock Lock state of the pump.
 * @param stepStartUs Start of the step in progress [us, hal_micros()].
 * @param periodUs Control period of the grid [us].
 * @param latchFresh True when latchUs comes from a scan block the lock has
 * not used yet.
 * @param latchUs Measured latch of the quantity PWM [us, hal_micros()].
 * @return Microseconds to add to the plain grid step; zero while the control
 * period is not the PWM period or no driven step was written yet.
 * @note The learned period trim keeps the phase while the actuator is
 * released and the scan sees no latch.
 */
TESTABLE_STATIC int32_t VP37_latchLockStep(VP37LatchLock *lock,
                                           uint32_t stepStartUs,
                                           uint32_t periodUs, bool latchFresh,
                                           uint32_t latchUs) {
  if (periodUs != (1000000U / (uint32_t)VP37_PWM_FREQUENCY_HZ)) {
    lock->trimQ16 = 0;
    lock->residualQ16 = 0;
    lock->errorUs = 0;
    lock->wantedLeadUs = 0U;
    return 0;
  }
  const uint32_t wantedUs = VP37_latchLockWantedLead(lock, periodUs);
  lock->wantedLeadUs = wantedUs;
  const uint32_t ageUs = (stepStartUs + lock->writeOffsetUs) - latchUs;
  if (latchFresh && (lock->writeOffsetUs > 0U) &&
      (lock->writeOffsetUs < periodUs) &&
      (ageUs < VP37_LATCH_LOCK_MAX_AGE_US)) {
    // Time the write of this step would wait for the next latch.
    const uint32_t leadUs = periodUs - (ageUs % periodUs);
    const uint32_t halfUs = periodUs / 2U;
    int32_t errorUs = (int32_t)leadUs - (int32_t)wantedUs;
    if (errorUs > (int32_t)halfUs) {
      errorUs -= (int32_t)periodUs;
    }
    lock->errorUs = errorUs;
    // A lead longer than wanted means the write comes too early. The share
    // keeps its fraction, so a small error is corrected too and the learned
    // trim settles on the period instead of on a rounding step.
    const int32_t stepLimit = VP37_LATCH_LOCK_STEP_US * 65536;
    lock->residualQ16 +=
        hal_constrain(errorUs * (65536 / VP37_LATCH_LOCK_ERROR_DIVISOR),
                      -stepLimit, stepLimit);
    const int32_t trimLimit = VP37_LATCH_LOCK_TRIM_LIMIT_US * 65536;
    lock->trimQ16 =
        hal_constrain(lock->trimQ16 + (errorUs * VP37_LATCH_LOCK_TRIM_GAIN_Q16),
                      -trimLimit, trimLimit);
  }
  lock->residualQ16 += lock->trimQ16;
  const int32_t whole = lock->residualQ16 / 65536;
  lock->residualQ16 -= whole * 65536;
  return whole;
}

void VP37_monitorAdjustometer(VP37Pump *self) {
  if ((self == NULL) || self->vp37Initialized || !VP37_hasCallbacks(self)) {
    return;
  }
  const uint32_t nowMs = hal_millis();
  if (self->monitorStarted && !hal_elapsed_u32(nowMs, self->monitorLastMs,
                                               VP37_ADJ_MONITOR_PERIOD_MS)) {
    return;
  }
  self->monitorStarted = true;
  self->monitorLastMs = nowMs;
  (void)VP37_updateAdjustometerPosition(self);
  // Control reads the divider in every step; a pump at a standstill would
  // otherwise report the reading it had when it stopped.
  self->supply.localVolts = VP37_readLocalSupplyVolts();
  VP37_publish(self);
}

/**
 * @brief Whether a failed read ends the drive now.
 * @param self Pump whose last read failed; controlDueUs already holds the
 * start of the next step.
 * @return True when the next step, reaching its read as late as this one did
 * and failing as slowly, could decide only after VP37_ADJ_COMM_CUTOFF_MS from
 * the last frame received, or when no frame was ever received.
 */
static bool VP37_commCutoffDue(const VP37Pump *self) {
  const uint32_t cutoffUs = VP37_ADJ_COMM_CUTOFF_MS * 1000U;
  const uint32_t nextDecisionUs =
      self->controlDueUs + self->latchLock.readOffsetUs + self->feedback.readUs;
  // A decision exactly at the cutoff still ends the drive within it.
  return !self->feedback.acceptedValid ||
         hal_elapsed_u32(nextDecisionUs, self->feedback.acceptedUs,
                         cutoffUs + 1U);
}

void VP37_process(VP37Pump *self) {
  if (!self->vp37Initialized) {
    // A stop outside the step: publish it once and complete a running trace.
    VP37_publishStop(self);
#if VP37_TELEMETRY_ENABLED
    VP37_traceStop();
#endif
    // No control, but the Adjustometer keeps its host.
    VP37_monitorAdjustometer(self);
    return;
  }
  // DMA ownership is shorter than a position step; retain blocks promptly.
  (void)VP37_acquireCurrentScan(self);
  if (!isfinite(self->pidTimeUpdate) ||
      (self->pidTimeUpdate < VP37_PID_TIME_UPDATE_MIN) ||
      (self->pidTimeUpdate > VP37_PID_TIME_UPDATE_MAX)) {
    VP37_stop(self);
    return;
  }
  const uint32_t nowUs = hal_micros();
  const uint32_t periodUs = (uint32_t)(self->pidTimeUpdate * 1000.0f);
  if (!self->controlStarted) {
    self->controlDueUs = nowUs;
  }
  const uint32_t elapsedUs = nowUs - self->controlDueUs;
  const int32_t lateUs = (int32_t)elapsedUs;
  if (lateUs < 0) {
    return;
  }
  // The next deadline stays on the grid, so a late start does not stretch
  // the period. A whole period late starts a new grid instead of a burst.
  if ((uint32_t)lateUs >= periodUs) {
    self->controlDueUs = nowUs + periodUs;
    self->controlOverruns++;
  } else {
    const bool latchFresh =
        self->scan.cycleResult.latchValid &&
        (self->scan.cycleResultSequence != self->latchLock.sequence);
    self->latchLock.sequence = self->scan.cycleResultSequence;
    self->controlDueUs +=
        periodUs + (uint32_t)VP37_latchLockStep(&self->latchLock, nowUs,
                                                periodUs, latchFresh,
                                                self->scan.cycleResult.latchUs);
    // The window maximum sizes the guard of the control core; a stall of a
    // whole period (flash, start-up) is counted above instead.
    if ((uint32_t)lateUs > self->controlLateWindowUs) {
      self->controlLateWindowUs = (uint32_t)lateUs;
    }
  }
  self->controlLateUs = (uint32_t)lateUs;
  if ((self->controlSequence % VP37_CONTROL_LATE_WINDOW_STEPS) ==
      (VP37_CONTROL_LATE_WINDOW_STEPS - 1U)) {
    self->controlLateMaxUs = self->controlLateWindowUs;
    self->controlLateWindowUs = 0U;
  }
  self->controlDtUs =
      self->controlStarted ? (nowUs - self->controlLastUs) : periodUs;
  self->controlLastUs = nowUs;
  self->controlStarted = true;
  self->controlSequence++;
  self->pidDtUs = 0U;
  const uint32_t collectStartedUs = hal_micros();
  (void)VP37_serviceCurrentScan(self);
  self->scan.collectUs = hal_micros() - collectStartedUs;
  (void)VP37_acquireCurrentScan(self);

  // The latch lock keeps the distance from this read to the latch.
  self->latchLock.readOffsetUs = hal_micros() - nowUs;
  // The Hall limit also applies during a failed or slow feedback transfer.
  const bool driveBeforeRead = self->callbacks.driveAllowed();
  const bool feedbackOk =
      driveBeforeRead && VP37_updateAdjustometerPosition(self);
  (void)VP37_acquireCurrentScan(self);
  if (!driveBeforeRead || !self->callbacks.driveAllowed()) {
    VP37_stop(self);
    VP37_recordDiagnostic(self, VP37_DIAG_DRIVE_FORBIDDEN, 0U, 0U);
  } else if (!feedbackOk) {
    if (VP37_commCutoffDue(self)) {
      VP37_stop(self);
      VP37_recordDiagnostic(self, VP37_DIAG_COMM_TIMEOUT, 0U, 0U);
    }
  } else if (!self->feedback.fresh ||
             (self->feedback.lastStatus &
              (ADJ_STATUS_SIGNAL_LOST | ADJ_STATUS_BASELINE_PENDING)) != 0U) {
    VP37_stop(self);
    VP37_recordDiagnostic(self, VP37_DIAG_INVALID_FEEDBACK,
                          self->feedback.lastStatus,
                          self->feedback.fresh ? 1U : 0U);
  } else {
    self->pidDtUs = self->pidStarted ? (nowUs - self->pidLastUs) : periodUs;
    self->pidLastUs = nowUs;
    self->pidStarted = true;
    VP37_positionCycle(self);
  }
  (void)VP37_acquireCurrentScan(self);
  // Measured up to the publication, so the snapshot carries this step's time.
  self->controlExecUs = hal_micros() - nowUs;
  VP37_publish(self);
#if VP37_TELEMETRY_ENABLED
  VP37_traceRecord(self);
#endif
}

/**
 * @brief Execute the inner VP37 quantity-control cycle.
 * @note One step builds the command in this order: slew the demand, track the
 * ramp for the motion feedforward, look the holding command up, set the
 * correction authority, scale for supply and temperature, release the actuator
 * at rest, bound the correction, step the loop, compose and write. The input
 * is a source-independent position demand for the N146/G149-like inner loop.
 */
static void VP37_positionCycle(VP37Pump *self) {
  if (!self->demand.targetValid) {
    return;
  }
  VP37Cycle cycle;
  VP37_beginCycle(self, &cycle);
  VP37_rampDemand(self, &cycle);
  // One dead zone per step: the thermal hold and the integral hold share it.
  self->pid.integralDeadbandHz = VP37_integralDeadband(self);
  VP37_blendMotion(self, &cycle);
  // FF and PID share the warm reference domain; temperature scales the sum.
  self->feedforward.pwm = VP37_feedForward(self, self->demand.desired);
  VP37_updateAuthority(self, &cycle);
  VP37_updateMultipliers(self, &cycle);
  if (VP37_releaseAtRest(self)) {
    return;
  }
  VP37_updateCurrentControl(self, cycle.dt);
  VP37_boundCorrection(self, &cycle);
  if (!VP37_stepCorrection(self, &cycle)) {
    return;
  }
  VP37_composeCommand(self, &cycle);
}

/**
 * @brief Capture what this step needs to know about the previous one.
 * @param self VP37 controller instance to read.
 * @param cycle Step context to fill.
 */
static void VP37_beginCycle(const VP37Pump *self, VP37Cycle *cycle) {
  cycle->previousDesiredValid = self->demand.desiredValid;
  cycle->previousDesired = self->demand.desired;
  cycle->previousPosition = cycle->previousDesiredValid
                                ? self->demand.desiredPosition
                                : (float)self->demand.target;
  cycle->dt = (float)self->pidDtUs * 0.000001f;
  cycle->stationaryTarget =
      (!self->pid.septemberReference && !self->demand.targetMoving) ||
      hal_millis_deadline_expired(self->demand.targetChangedMs,
                                  VP37_TARGET_STABLE_MS);
  cycle->ki = 0.0f;
  cycle->outputScale = 1.0f;
}

/**
 * @brief Slew the demanded position toward the target.
 * @param self VP37 controller instance to update.
 * @param cycle Step context.
 * @note Rising demand slews slower in the upper stroke. A standing target has
 * its own rate and brakes before the target at
 * VP37_ARRIVAL_DECEL_PERCENT_PER_S2, so the actuator arrives without the speed
 * that overshoots it; descent and tracked targets keep their full rate. The
 * error to the measured position follows from the result.
 */
static void VP37_rampDemand(VP37Pump *self, const VP37Cycle *cycle) {
  if (!self->demand.desiredValid) {
    self->demand.desiredPosition = (float)self->demand.target;
  } else {
    const float travel =
        (float)self->feedback.adjustMax - (float)self->feedback.adjustMin;
    const float delta =
        (float)self->demand.target - self->demand.desiredPosition;
    const float upperStart =
        (float)self->feedback.adjustMin +
        (travel * (VP37_DESIRED_UPPER_SLEW_START_PERCENT * 0.01f));
    const bool upper = (self->demand.desiredPosition >= upperStart);
    const bool standingRise = (delta > 0.0f) && cycle->stationaryTarget;
    float rate = ((delta > 0.0f) && upper)
                     ? VP37_DESIRED_UPPER_SLEW_PERCENT_PER_SECOND
                     : VP37_DESIRED_SLEW_PERCENT_PER_SECOND;
    if (standingRise) {
      rate = self->pid.septemberReference
                 ? (upper ? 125.0f : 150.0f)
                 : (upper ? VP37_STATIONARY_UPPER_SLEW_PERCENT_PER_SECOND
                          : VP37_STATIONARY_SLEW_PERCENT_PER_SECOND);
    }
    float step = travel * (rate * 0.01f) * cycle->dt;
    if (standingRise && !self->pid.septemberReference) {
      // At most the speed that still stops at the target: v = sqrt(2 a d).
      const float decel = travel * (VP37_ARRIVAL_DECEL_PERCENT_PER_S2 * 0.01f);
      step = fminf(step, sqrtf(2.0f * decel * delta) * cycle->dt);
    }
    if ((delta > 0.0f) && (self->demand.topArrivalDecel > 0.0f)) {
      // The top of the range is a wall: every rising ramp, tracked or not,
      // slows into it from the remaining travel, so a pedal on the floor
      // does not throw the actuator into the upper stroke.
      const float remaining = fmaxf(0.0f, (float)VP37_demandTop(self) -
                                              self->demand.desiredPosition);
      const float decel = travel * (self->demand.topArrivalDecel * 0.01f);
      step = fminf(step, sqrtf(2.0f * decel * remaining) * cycle->dt);
    }
    self->demand.desiredPosition += hal_constrain(delta, -step, step);
  }
  self->demand.desired = (int32_t)self->demand.desiredPosition;
  self->demand.desiredValid = true;
  self->pid.error = self->demand.desired - self->feedback.position;
}

/**
 * @brief Track the ramp's rate for the motion feedforward.
 * @param self VP37 controller instance to update.
 * @param cycle Step context.
 * @note Rise and fall are filtered separately: the upward term scales the
 * map's motion column, the downward term lets the return spring work.
 */
static void VP37_blendMotion(VP37Pump *self, const VP37Cycle *cycle) {
  const float travel =
      (float)self->feedback.adjustMax - (float)self->feedback.adjustMin;
  const float upwardStep =
      travel * (VP37_PWM_FF_MOTION_REFERENCE_RATE * 0.01f) * cycle->dt;
  const float maxFall =
      VP37_DESIRED_SLEW_PERCENT_PER_SECOND / VP37_PWM_FF_MOTION_REFERENCE_RATE;
  // Above the cap the assist no longer grows with the ramp: at the full slew
  // it made the actuator lead the ramp into the top of the stroke.
  const float assistRate = (self->feedforward.motionRateCap > 0.0f)
                               ? fminf(self->feedforward.motionRateCap,
                                       VP37_DESIRED_SLEW_PERCENT_PER_SECOND)
                               : VP37_DESIRED_SLEW_PERCENT_PER_SECOND;
  const float maxRise = assistRate / VP37_PWM_FF_MOTION_REFERENCE_RATE;
  const float rise =
      (cycle->stationaryTarget
           ? (self->pid.septemberReference ? 0.3f : VP37_STATIONARY_RISE_WEIGHT)
           : 1.0f) *
      ((upwardStep > 0.0f) ? hal_constrain((self->demand.desiredPosition -
                                            cycle->previousPosition) /
                                               upwardStep,
                                           0.0f, maxRise)
                           : 0.0f);
  self->feedforward.riseBlend += (rise - self->feedforward.riseBlend) *
                                 cycle->dt /
                                 (VP37_PWM_FF_MOTION_FILTER_S + cycle->dt);
  const float fall =
      (cycle->stationaryTarget ? VP37_STATIONARY_FALL_WEIGHT : 1.0f) *
      ((upwardStep > 0.0f) ? hal_constrain((cycle->previousPosition -
                                            self->demand.desiredPosition) /
                                               upwardStep,
                                           0.0f, maxFall)
                           : 0.0f);
  self->feedforward.fallBlend += (fall - self->feedforward.fallBlend) *
                                 cycle->dt /
                                 (VP37_PWM_FF_MOTION_FILTER_S + cycle->dt);
}

/**
 * @brief Set the correction authority for this step.
 * @param self VP37 controller instance to update.
 * @param cycle Step context; receives the integral gain in force.
 * @note Correction and integral authority stay in the same reference domain
 * as the feedforward. Applying the measured temperature here as well would
 * compensate twice.
 */
static void VP37_updateAuthority(VP37Pump *self, VP37Cycle *cycle) {
  self->pid.positiveLimit = VP37_PID_CORR_LIMIT_POSITIVE_COLD;
  if ((self->feedback.commLostSince == 0U) &&
      VP37_temperatureControlAvailable(self->feedback.fuelTempC,
                                       self->feedback.lastStatus)) {
    self->pid.positiveLimit = VP37_computePositiveCorrectionLimit(
        VP37_PWM_REFERENCE_TEMP_C, self->feedback.lastStatus,
        self->feedforward.pwm);
  }
  self->pid.integralLimit = VP37_integralLimit(self);
  cycle->ki = hal_pid_controller_get_ki(self->pid.controller);
  const float maxIntegral =
      (cycle->ki > 0.0f) ? (self->pid.integralLimit / cycle->ki) : 0.0f;
  hal_pid_controller_set_max_integral(self->pid.controller, maxIntegral);
}

/**
 * @brief Refresh the supply and thermal multipliers of the command.
 * @param self VP37 controller instance to update.
 * @param cycle Step context; receives the product of both multipliers.
 * @note The product scales feedforward and correction alike. Supply latency
 * still matters: the multiplier can only reject changes already measured.
 */
static void VP37_updateMultipliers(VP37Pump *self, VP37Cycle *cycle) {
  self->supply.localVolts = VP37_readLocalSupplyVolts();
  self->thermal.lastFuelTemp = self->feedback.fuelTempC;
  VP37_updateVoltageCorrection(self, cycle->dt);
  VP37_updateTemperatureCorrection(self, cycle->dt);
  if (self->pid.septemberReference) {
    // The historical law had no R/C loop: the fuel temperature alone sets the
    // thermal multiplier. Its supply now comes from the ECU reading as well;
    // the Adjustometer reading only reports.
    self->thermal.scale = self->thermal.temperatureCorrection;
    self->thermal.driveCompensationUsed = false;
    cycle->outputScale = self->supply.correction * self->thermal.scale;
    return;
  }
  VP37_updateDriveCorrection(self, cycle->dt);
  const bool targetSettled =
      cycle->stationaryTarget && (self->demand.desired == self->demand.target);
  // The position has arrived once it first comes within the large-error band
  // of the settled target; the moving actuator still pulls the estimate up.
  const int32_t error = self->pid.error;
  self->thermal.scaleArrived =
      targetSettled &&
      (self->thermal.scaleArrived || ((error >= -VP37_INTEGRAL_HOLD_EXIT_HZ) &&
                                      (error <= VP37_INTEGRAL_HOLD_EXIT_HZ)));
  // Only where the integral dead zone is the base zone (VP37_THERMAL_HOLD_*).
  const bool thermalHold =
      self->thermal.scaleHoldEnabled && self->thermal.scaleArrived &&
      (self->pid.integralDeadbandHz <= (float)VP37_PID_DEADBAND);
  VP37_updateThermalScale(self, cycle->dt, thermalHold);
  cycle->outputScale = self->supply.correction * self->thermal.scale;
}

/**
 * @brief Release the spring-return actuator once the commanded descent ends.
 * @return True when the step ends here with the drive off.
 * @note Neither feedforward nor a retained integral may energize the actuator
 * at zero demand, so every term is cleared before the next demand arrives.
 */
static bool VP37_releaseAtRest(VP37Pump *self) {
  self->demand.atRest = VP37_demandAtRest(self);
  if (self->demand.atRest) {
    VP37_commitReleaseTrim(self);
    VP37_resetCurrentControl(self);
    VP37_updateDerivativeGain(self, false);
    hal_pid_controller_reset(self->pid.controller);
    self->pid.terms = (hal_pid_terms_t){0};
    VP37_resetMotionIntegralGate(self);
    VP37_resetUpperHolding(self);
    VP37_resetSlowDamping(self);
    self->feedforward.pwm = 0.0f;
    self->feedforward.riseBlend = 0.0f;
    self->feedforward.fallBlend = 0.0f;
    self->feedforward.motion = 0.0f;
    self->pid.correction = 0.0f;
    self->output.pwmValue = 0.0f;
    self->pid.negativeLimit = 0.0f;
    self->pid.upperLimit = 0.0f;
    self->pid.saturatedHigh = false;
    self->pid.integralHold = false;
    self->pid.integralHoldEnterPending = false;
    self->pid.integralHoldReleasePending = false;
    self->pid.integralHoldOffsetPending = false;
    self->pid.softFloorActive = false;
    self->output.pwmLimited = false;
    VP37_writeQuantityPWM(self, 0);
  }
  return self->demand.atRest;
}

/**
 * @brief Express every actuator limit in the correction domain.
 * @param self VP37 controller instance to update.
 * @param cycle Step context.
 * @note At a settled demand the climb floor follows the learned holding trim.
 * A moving demand retains the acceleration reserve of the original floor.
 */
static void VP37_boundCorrection(VP37Pump *self, const VP37Cycle *cycle) {
  float lowerCommand =
      fmaxf((float)VP37_PWM_MIN / cycle->outputScale,
            self->feedforward.pwm - VP37_PID_CORR_LIMIT_NEGATIVE);
  const float upperCommand = (float)VP37_PWM_MAX / cycle->outputScale;
  self->pid.softFloorActive = false;
  if (self->feedback.position < self->demand.desired) {
    const bool targetSettled = cycle->stationaryTarget &&
                               (self->demand.desired == self->demand.target);
    const float holdingTrim = (targetSettled && !self->pid.septemberReference)
                                  ? fminf(self->pid.terms.integral, 0.0f)
                                  : 0.0f;
    const float floor = self->feedforward.pwm + holdingTrim -
                        (float)VP37_PWM_FF_SOFT_FLOOR_MARGIN;
    if (floor > lowerCommand) {
      lowerCommand = floor;
      self->pid.softFloorActive = true;
    }
  }
  self->pid.negativeLimit = fmaxf(-VP37_PID_CORR_LIMIT_NEGATIVE,
                                  lowerCommand - self->feedforward.pwm) -
                            self->currentControl.correctionPwm;
  self->pid.upperLimit =
      fminf(self->pid.positiveLimit, upperCommand - self->feedforward.pwm) -
      self->currentControl.correctionPwm;
  hal_pid_controller_set_output_limits(
      self->pid.controller, self->pid.negativeLimit, self->pid.upperLimit);
}

/**
 * @brief Step the correction loop under this step's integration rules.
 * @return False when the loop failed and the pump has been stopped.
 * @note Ramp tracking lag must not build a new holding trim in either
 * direction; an existing trim may unwind, including a reversal before zero
 * release. Supply changes are scaled out of the command before it reaches
 * the actuator, so they never freeze integration.
 */
static bool VP37_stepCorrection(VP37Pump *self, const VP37Cycle *cycle) {
  // A plant ahead of a moving reference needs braking, not a lag freeze.
  const bool leadingRamp =
      cycle->previousDesiredValid && self->pid.fullRangePrototype &&
      self->pid.researchRampBraking &&
      (((float)self->demand.desired - (float)cycle->previousDesired) *
           (float)self->pid.error <
       0.0f);
  const bool rampWindup =
      cycle->previousDesiredValid && !leadingRamp &&
      (self->demand.desired != cycle->previousDesired) &&
      ((self->pid.terms.integral * cycle->ki * (float)self->pid.error) >= 0.0f);
  const bool targetSettled =
      cycle->stationaryTarget && (self->demand.desired == self->demand.target);
  VP37_updateDerivativeGain(self, targetSettled);
  self->pid.integralDeadbandHz = VP37_prepareUpperHolding(
      self, targetSettled, cycle->dt, self->pid.integralDeadbandHz);
  VP37_updateIntegralHold(self, targetSettled);
  const bool diagnosticHold =
      (self->pid.researchFreezeMask & VP37_RESEARCH_FREEZE_INTEGRAL_MASK) != 0U;
  const bool motionHold = VP37_motionIntegralHold(
      self,
      targetSettled && cycle->previousDesiredValid &&
          (cycle->previousDesired == self->demand.desired),
      cycle->dt);
  const bool freezeIntegral =
      rampWindup || self->pid.integralHold || diagnosticHold || motionHold;
  const float integralDeadband = freezeIntegral ? fabsf((float)self->pid.error)
                                                : self->pid.integralDeadbandHz;
  // Without a preceding reference the present one shifts nothing.
  const hal_status_t pidStatus = VP37_stepDampedCorrection(
      self, cycle->dt, integralDeadband,
      cycle->previousDesiredValid ? cycle->previousDesired
                                  : self->demand.desired);
  bool stepped = true;
  if (pidStatus != HAL_OK) {
    VP37_stop(self);
    VP37_recordDiagnostic(self, VP37_DIAG_PID_FAILURE, (uint32_t)pidStatus, 0U);
    stepped = false;
  }
  return stepped;
}

/**
 * @brief Compose the command from feedforward and correction and write it.
 * @param self VP37 controller instance to update.
 * @param cycle Step context.
 * @note The learned trim absorbs a standing integral before the command is
 * scaled to the rail; the clamp to the hardware range is recorded so the
 * telemetry can tell a limited command from a free one.
 */
static void VP37_composeCommand(VP37Pump *self, const VP37Cycle *cycle) {
  self->pid.correction = self->pid.terms.output;
  VP37_transferIntegralToMapTrim(self);
  self->pid.saturatedHigh = self->pid.terms.saturated_high;
  self->output.pwmValue = self->feedforward.pwm + self->pid.correction;
  const float compensatedPWM =
      (self->output.pwmValue + self->currentControl.correctionPwm) *
      cycle->outputScale;
  self->output.finalPWM = (int32_t)compensatedPWM;
  self->output.pwmLimited = (self->output.finalPWM < VP37_PWM_MIN) ||
                            (self->output.finalPWM > VP37_PWM_MAX);
  self->output.finalPWM =
      hal_constrain(self->output.finalPWM, VP37_PWM_MIN, VP37_PWM_MAX);
  self->pid.softFloorActive =
      self->pid.softFloorActive && self->pid.terms.saturated_low;
  VP37_noteReleaseTrimHold(self, cycle->stationaryTarget,
                           cycle->stationaryTarget &&
                               (self->demand.desired == self->demand.target),
                           cycle->dt);

  // A held thermal multiplier drives above the resistance estimate on
  // purpose; the current loop keeps that excess instead of taking it back.
  float currentNominal = self->output.pwmValue;
  if (self->thermal.scaleHeld && self->thermal.scaleHoldCurrent) {
    currentNominal *= self->thermal.scale / VP37_thermalSource(self);
  }
  const uint32_t writeUs = hal_micros();
  // The latch lock places the next deadline by where this write fell.
  VP37_latchLockNoteWrite(&self->latchLock, writeUs - self->controlLastUs);
  VP37_recordCurrentCommand(self, currentNominal, self->output.finalPWM,
                            writeUs);
  VP37_writeQuantityPWM(self, self->output.finalPWM);
}

static void VP37_writeQuantityPWM(VP37Pump *self, int32_t pwm) {
  self->output.finalPWM = pwm;
  if (self->output.lastPWMval != pwm) {
    self->output.lastPWMval = pwm;
    self->callbacks.writeQuantityPwm(pwm);
  }
}
