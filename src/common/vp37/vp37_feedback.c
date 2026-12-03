// VP37 position feedback: the Adjustometer transfer and the calibration sweep
// that fixes the quantity range the rest of the module works in.

#include "vp37_internal.h"

#include <math.h>

#if defined(HAL_ENABLE_KV)
#include <hal/core/jh_endian.h>
#include <hal/storage/hal_kv.h>

#define VP37_CALIBRATION_KEY 0xDA11U
#define VP37_CALIBRATION_VERSION 1U

enum {
  VP37_RECORD_VERSION = 0U,
  VP37_RECORD_PROTOCOL = 2U,
  VP37_RECORD_PWM_HZ = 4U,
  VP37_RECORD_PWM_RESOLUTION = 8U,
  VP37_RECORD_SWEEP_PERCENT = 10U,
  VP37_RECORD_REST_HZ = 12U,
  VP37_RECORD_TOP_HZ = 16U,
  VP37_RECORD_FT = 20U,
  VP37_RECORD_SIZE = 22U
};

hal_status_t VP37_loadCalibrationFromKv(VP37CalibrationReference *ref) {
  if (ref == NULL) {
    return HAL_EINVAL;
  }
  uint8_t blob[VP37_RECORD_SIZE];
  uint16_t size = 0U;
  const hal_status_t status =
      hal_kv_get_blob_ex(VP37_CALIBRATION_KEY, blob, sizeof(blob), &size);
  if (status != HAL_OK) {
    return status;
  }
  if ((size != sizeof(blob)) ||
      (jh_load_le16(&blob[VP37_RECORD_VERSION]) != VP37_CALIBRATION_VERSION) ||
      (jh_load_le16(&blob[VP37_RECORD_PROTOCOL]) !=
       ADJUSTOMETER_FEEDBACK_VERSION) ||
      (jh_load_le32(&blob[VP37_RECORD_PWM_HZ]) !=
       (uint32_t)VP37_PWM_FREQUENCY_HZ) ||
      (jh_load_le16(&blob[VP37_RECORD_PWM_RESOLUTION]) !=
       (uint16_t)VP37_PWM_RESOLUTION) ||
      (jh_load_le16(&blob[VP37_RECORD_SWEEP_PERCENT]) !=
       (uint16_t)VP37_CALIBRATION_MAX_PERCENTAGE)) {
    return HAL_EINVAL;
  }
  const uint32_t rest = jh_load_le32(&blob[VP37_RECORD_REST_HZ]);
  const uint32_t top = jh_load_le32(&blob[VP37_RECORD_TOP_HZ]);
  const uint16_t ftBits = jh_load_le16(&blob[VP37_RECORD_FT]);
  const int32_t ft = (ftBits <= (uint16_t)INT16_MAX) ? (int32_t)ftBits
                                                     : (int32_t)ftBits - 65536;
  if ((rest > (uint32_t)INT32_MAX) || (top > (uint32_t)INT32_MAX)) {
    return HAL_EINVAL;
  }
  *ref = (VP37CalibrationReference){.restHz = (int32_t)rest,
                                    .topHz = (int32_t)top,
                                    .fuelTempDeciC = (int16_t)ft};
  return HAL_OK;
}

hal_status_t VP37_saveCalibrationToKv(const VP37CalibrationReference *ref) {
  if (ref == NULL) {
    return HAL_EINVAL;
  }
  uint8_t blob[VP37_RECORD_SIZE];
  jh_store_le16(&blob[VP37_RECORD_VERSION], VP37_CALIBRATION_VERSION);
  jh_store_le16(&blob[VP37_RECORD_PROTOCOL], ADJUSTOMETER_FEEDBACK_VERSION);
  jh_store_le32(&blob[VP37_RECORD_PWM_HZ], (uint32_t)VP37_PWM_FREQUENCY_HZ);
  jh_store_le16(&blob[VP37_RECORD_PWM_RESOLUTION], VP37_PWM_RESOLUTION);
  jh_store_le16(&blob[VP37_RECORD_SWEEP_PERCENT],
                VP37_CALIBRATION_MAX_PERCENTAGE);
  jh_store_le32(&blob[VP37_RECORD_REST_HZ], (uint32_t)ref->restHz);
  jh_store_le32(&blob[VP37_RECORD_TOP_HZ], (uint32_t)ref->topHz);
  jh_store_le16(&blob[VP37_RECORD_FT], (uint16_t)ref->fuelTempDeciC);
  return hal_kv_set_blob_ex(VP37_CALIBRATION_KEY, blob, sizeof(blob));
}

hal_status_t VP37_clearCalibrationFromKv(void) {
  const hal_status_t status = hal_kv_delete_ex(VP37_CALIBRATION_KEY);
  return (status == HAL_ENOENT) ? HAL_OK : status;
}

bool VP37_hasCalibrationInKv(void) {
  VP37CalibrationReference reference;
  return VP37_loadCalibrationFromKv(&reference) == HAL_OK;
}

#endif

/** @brief What a settled calibration window yields. */
typedef struct {
  int32_t position;     /**< Trimmed mean of the window's positions [Hz]. */
  int32_t fuelTempSumC; /**< Sum of the window's fuel temperatures [C]. */
  bool fuelTempValid;   /**< No reading of the window had a broken sensor. */
  uint32_t baselineHz;  /**< Required common baseline for a guarded window. */
} VP37CalibrationWindow;

static bool
VP37_waitForCalibrationSettle(VP37Pump *self, VP37CalibrationWindow *window,
                              VP37CalibrationPhase phase, uint16_t pwm,
                              const VP37CalibrationStorage *storage);
/* The settle window keeps one bit per slot of its fuel-sensor state. */
JB_STATIC_ASSERT(VP37_CALIBRATION_STABLE_SAMPLES <= 32U,
                 "one bit per calibration window slot");
static int32_t VP37_getMaxAdjustometerPWMVal(VP37Pump *self);
static int32_t VP37_divideRounded(int32_t numerator, int32_t denominator);

/* The temperature model comes from 22..34 C. At other temperatures qualify
 * the retained width at approximately the same temperature without
 * extrapolation. */
#define VP37_REFERENCE_MODEL_MIN_FT_DECI_C 220
#define VP37_REFERENCE_MODEL_MAX_FT_DECI_C 340
#define VP37_REFERENCE_SAME_FT_TOLERANCE 10
#define VP37_REFERENCE_MAX_HZ 1000000
#define VP37_CALIBRATION_PERMISSION_TIMEOUT_MS 1500U

static void VP37_installCalibration(VP37Feedback *feedback, int32_t min,
                                    int32_t max, int16_t ft, bool ftValid) {
  feedback->calibratedMin = min;
  feedback->calibratedMax = max;
  feedback->adjustMin = min;
  feedback->adjustMax = max;
  feedback->adjustMiddle = min + ((max - min) / 2);
  feedback->calibrationFtValid = ftValid;
  feedback->calibrationFtDeciC = ft;
  feedback->fuelTempFilteredC = (float)ft * 0.1f;
  feedback->limitCorrectionMin = 0;
  feedback->limitCorrectionMax = 0;
  feedback->calibrationDone = (max - min) >= VP37_CALIBRATION_MIN_TRAVEL_HZ;
}

/* A guarded calibration continues only while its interlock and the drive
 * permit it. A refusal interrupts the attempt instead of failing its axis. */
static bool VP37_calibrationPermitted(VP37Pump *self,
                                      const VP37CalibrationStorage *storage) {
  const bool permitted = storage->allowed() && self->callbacks.driveAllowed();
  if (!permitted) {
    self->feedback.calibrationInterrupted = true;
  }
  return permitted;
}

/**
 * @brief Refresh cached Adjustometer position and telemetry values.
 * @return True when the feedback transfer succeeds.
 * @note The refreshed values are a project-local G149-like quantity feedback
 * plus G81-like fuel temperature and supply-voltage telemetry.
 */
bool VP37_updateAdjustometerPosition(VP37Pump *self) {
  const adjustometer_reading_t reading = VP37_readAdjustometer(self);
  self->feedback.readStatus = reading.readStatus;
  self->feedback.readUs = reading.readUs;
  self->feedback.retries = reading.readRetries;
  if (reading.commOk) {
    // A lost signal or a pending baseline leaves no position to read; the
    // step stops on that status, so the last position stays for telemetry.
    if (VP37_readingHasPosition(&reading)) {
      self->feedback.position = VP37_readingPosition(&reading);
      self->feedback.positionValid = true;
    }
    self->feedback.commLostSince = 0;
    self->feedback.commFailed = false;
    self->feedback.lastStatus = reading.status;
    self->feedback.fresh = reading.feedbackFresh;
    self->feedback.rawHz = reading.rawHz;
    self->feedback.filteredHz = reading.signalHz;
    self->feedback.sampleNumber = reading.sampleNumber;
    self->feedback.sampleUs = reading.measuredUs;
    self->feedback.ageUs = reading.ageUs;

    self->feedback.fuelTempC = reading.fuelTempC;
    self->feedback.supplyVolts = reading.voltageRaw * 0.1f;
    self->feedback.readCount++;
  } else {
    self->feedback.fresh = false;
    if (!self->feedback.commFailed) {
      self->feedback.commFailed = true;
      self->feedback.commLostSince = hal_millis();
    }
  }
  return reading.commOk;
}

/**
 * @brief Run the VP37 calibration sweep and capture Adjustometer limits.
 * @return True when both end positions settle and form a valid range.
 * @note This calibrates the project-local N146/G149-like quantity-feedback
 * range, not an OEM mg/stroke model.
 */
static bool VP37_calibrationSweep(VP37Pump *self,
                                  const VP37CalibrationStorage *storage,
                                  uint32_t *baselineHz) {
  VP37Feedback *const feedback = &self->feedback;
  // Positions are signed, so no value marks an endpoint as missing: until
  // both settle the range is zero and calibrationDone says it is not usable.
  VP37_installCalibration(feedback, 0, 0, 0, false);
  VP37CalibrationWindow minWindow = {.baselineHz = *baselineHz};
  VP37CalibrationWindow maxWindow = {0};

  // Capture the natural/resting endpoint first.  Measuring MIN after a strong
  // MAX pulse biases it with actuator hysteresis and oscillator thermal drift.
  self->callbacks.writeQuantityPwm(0);
  const bool minSettled = VP37_waitForCalibrationSettle(
      self, &minWindow, VP37_CAL_PHASE_MIN, 0U, storage);
  if (minSettled) {
    feedback->calibratedMin = minWindow.position;
    *baselineHz = minWindow.baselineHz;
  }

  bool maxSettled = false;
  if (minSettled &&
      ((storage == NULL) || VP37_calibrationPermitted(self, storage))) {
    const uint16_t pwm = (uint16_t)VP37_getMaxAdjustometerPWMVal(self);
    if (storage != NULL) {
      self->callbacks.setDriveEnabled(true);
    }
    const bool driveReady = (storage == NULL) || self->callbacks.driveEnabled();
    if (!driveReady) {
      self->feedback.calibrationInterrupted = true;
    }
    if (driveReady &&
        ((storage == NULL) || VP37_calibrationPermitted(self, storage))) {
      maxWindow.baselineHz = minWindow.baselineHz;
      self->callbacks.writeQuantityPwm(pwm);
      maxSettled = VP37_waitForCalibrationSettle(
          self, &maxWindow, VP37_CAL_PHASE_MAX, pwm, storage);
    }
    if (maxSettled) {
      feedback->calibratedMax = maxWindow.position;
    }
  }
  self->callbacks.writeQuantityPwm(0);
  if (storage != NULL) {
    self->callbacks.setDriveEnabled(false);
  }
  feedback->adjustMin = feedback->calibratedMin;
  feedback->adjustMax = feedback->calibratedMax;

  if (!maxSettled || !minSettled) {
#if VP37_TELEMETRY_ENABLED
    VP37_calibrationTraceMeasure(self, minSettled, maxSettled);
#endif
    derr("VP37 calibration timeout: maxSettled=%d minSettled=%d MAX=%d MIN=%d",
         maxSettled, minSettled, feedback->adjustMax, feedback->adjustMin);
    return false;
  }

  // The reference of the fuel-temperature correction: the mean temperature
  // of the readings that gave both endpoints.
  const bool ftValid = minWindow.fuelTempValid && maxWindow.fuelTempValid;
  int16_t ft = 0;
  if (ftValid) {
    ft = (int16_t)VP37_divideRounded(
        (minWindow.fuelTempSumC + maxWindow.fuelTempSumC) * 10,
        (int32_t)VP37_CALIBRATION_STABLE_SAMPLES * 2);
  }
  VP37_installCalibration(feedback, minWindow.position, maxWindow.position, ft,
                          ftValid);
  const int32_t calibrationTravel = feedback->adjustMax - feedback->adjustMin;
#if VP37_TELEMETRY_ENABLED
  VP37_calibrationTraceMeasure(self, minSettled, maxSettled);
#endif
  if (!feedback->calibrationDone) {
    derr(
        "VP37 calibration range invalid: MIN=%d MAX=%d travel=%d (required=%d)",
        feedback->adjustMin, feedback->adjustMax, calibrationTravel,
        VP37_CALIBRATION_MIN_TRAVEL_HZ);
  }

  return feedback->calibrationDone;
}

static bool VP37_referenceFtValid(int16_t ft) {
  return ((int32_t)ft >= (ADJUSTOMETER_FUEL_TEMP_MIN_C * 10)) &&
         ((int32_t)ft <= (ADJUSTOMETER_FUEL_TEMP_MAX_C * 10));
}

static bool VP37_referenceValid(const VP37CalibrationReference *reference) {
  return VP37_referenceFtValid(reference->fuelTempDeciC) &&
         (reference->restHz <= VP37_REFERENCE_MAX_HZ) &&
         (reference->topHz > 0) && (reference->restHz > reference->topHz) &&
         ((reference->restHz - reference->topHz) >=
          VP37_CALIBRATION_MIN_TRAVEL_HZ);
}

static int32_t VP37_referenceChange(int32_t slope, int16_t from, int16_t to) {
  return VP37_divideRounded(slope * ((int32_t)to - (int32_t)from), 100);
}

static bool VP37_temperatureModelCovers(int16_t ft) {
  return (ft >= VP37_REFERENCE_MODEL_MIN_FT_DECI_C) &&
         (ft <= VP37_REFERENCE_MODEL_MAX_FT_DECI_C);
}

static bool
VP37_referenceAtTemperature(const VP37CalibrationReference *reference,
                            int16_t ft, VP37CalibrationReference *current) {
  const int16_t referenceFt = reference->fuelTempDeciC;
  const int32_t delta = (int32_t)ft - (int32_t)referenceFt;
  *current = *reference;
  current->fuelTempDeciC = ft;
  if (VP37_temperatureModelCovers(referenceFt) &&
      VP37_temperatureModelCovers(ft)) {
    current->restHz -= VP37_referenceChange(VP37_LIMIT_FT_REST_SLOPE_DHZ_PER_C,
                                            referenceFt, ft);
    current->topHz -= VP37_referenceChange(VP37_LIMIT_FT_TOP_SLOPE_DHZ_PER_C,
                                           referenceFt, ft);
    return true;
  }
  return (delta >= -VP37_REFERENCE_SAME_FT_TOLERANCE) &&
         (delta <= VP37_REFERENCE_SAME_FT_TOLERANCE);
}

static bool VP37_referenceNear(int32_t a, int32_t b) {
  const int32_t delta = a - b;
  return (delta >= -VP37_CALIBRATION_STABLE_SPAN_HZ) &&
         (delta <= VP37_CALIBRATION_STABLE_SPAN_HZ);
}

static int16_t VP37_windowFt(const VP37CalibrationWindow *window) {
  return (int16_t)VP37_divideRounded(window->fuelTempSumC * 10,
                                     (int32_t)VP37_CALIBRATION_STABLE_SAMPLES);
}

static bool VP37_applyReference(VP37Feedback *feedback,
                                const VP37CalibrationReference *reference,
                                const VP37CalibrationWindow *rest) {
  const int16_t ft = VP37_windowFt(rest);
  if (!rest->fuelTempValid || !VP37_referenceFtValid(ft)) {
    return false;
  }
  VP37CalibrationReference current;
  if (!VP37_referenceAtTemperature(reference, ft, &current)) {
    return false;
  }
  const int32_t restHz = (int32_t)rest->baselineHz - rest->position;
  const int32_t width = current.restHz - current.topHz;
  if (!VP37_referenceValid(&current) || (restHz <= width) ||
      !VP37_referenceNear(restHz, current.restHz)) {
    return false;
  }
  VP37_installCalibration(feedback, rest->position, rest->position + width, ft,
                          true);
  return true;
}

static void VP37_setReferenceSource(VP37Feedback *feedback,
                                    VP37CalibrationSource source,
                                    const VP37CalibrationReference *ref) {
  feedback->calibrationSource = source;
  feedback->referenceRestHz = ref->restHz;
  feedback->referenceTopHz = ref->topHz;
  feedback->referenceFtDeciC = ref->fuelTempDeciC;
}

typedef struct {
  VP37CalibrationReference candidates[VP37_CALIBRATION_ATTEMPTS - 1U];
  uint32_t count;
} VP37CalibrationLearning;

static bool VP37_acceptSweep(VP37Pump *self,
                             const VP37CalibrationStorage *storage,
                             const VP37CalibrationWindow *rest,
                             VP37CalibrationLearning *learning,
                             uint32_t sweep) {
  VP37Feedback *const feedback = &self->feedback;
  const VP37CalibrationReference measured = {
      .restHz = (int32_t)rest->baselineHz - feedback->calibratedMin,
      .topHz = (int32_t)rest->baselineHz - feedback->calibratedMax,
      .fuelTempDeciC = feedback->calibrationFtDeciC,
  };
  if (!feedback->calibrationFtValid || !rest->fuelTempValid) {
    // A failed fuel sensor still permits a measured axis for this run.
    if (VP37_referenceNear(rest->position, feedback->calibratedMin) &&
        VP37_calibrationPermitted(self, storage)) {
      feedback->calibrationFtValid = false;
      feedback->calibrationSource = VP37_CAL_SOURCE_MEASURED;
      return true;
    }
    return false;
  }
  if (!VP37_referenceValid(&measured) ||
      !VP37_applyReference(feedback, &measured, rest)) {
    return false;
  }
  for (uint32_t previous = 0U; previous < learning->count; ++previous) {
    VP37CalibrationReference average;
    const int32_t width = measured.restHz - measured.topHz;
    if (!VP37_referenceAtTemperature(&learning->candidates[previous],
                                     measured.fuelTempDeciC, &average) ||
        !VP37_referenceNear(average.restHz, measured.restHz) ||
        !VP37_referenceNear(average.restHz - average.topHz, width)) {
      continue;
    }
    average.restHz = (average.restHz + measured.restHz + 1) / 2;
    average.topHz = (average.topHz + measured.topHz + 1) / 2;
    if (VP37_applyReference(feedback, &average, rest) &&
        VP37_calibrationPermitted(self, storage)) {
      const hal_status_t status = storage->save(&average);
      deb("VP37 calibration reference: learned sweeps=%u flash=%s",
          (unsigned)sweep, hal_status_to_string(status));
      if (VP37_calibrationPermitted(self, storage)) {
        VP37_setReferenceSource(feedback, VP37_CAL_SOURCE_LEARNED, &average);
        return true;
      }
      return false;
    }
  }
  if (learning->count < COUNTOF(learning->candidates)) {
    learning->candidates[learning->count] = measured;
    ++learning->count;
  }
  return false;
}

static bool VP37_learnReference(VP37Pump *self,
                                const VP37CalibrationStorage *storage,
                                uint32_t baselineHz, bool capture) {
#if !VP37_TELEMETRY_ENABLED
  (void)capture;
#endif
  const uint32_t startedMs = hal_millis();
  while (!storage->allowed() &&
         !hal_millis_deadline_expired(startedMs,
                                      VP37_CALIBRATION_PERMISSION_TIMEOUT_MS)) {
    self->callbacks.feedWatchdog();
    hal_delay_ms(VP37_CALIBRATION_SAMPLE_INTERVAL_MS);
  }
  if (!VP37_calibrationPermitted(self, storage)) {
    derr("VP37 calibration sweep requires a stationary pump");
    return false;
  }
  VP37CalibrationLearning learning = {0};
  for (uint32_t attempt = 0U; attempt < VP37_CALIBRATION_ATTEMPTS; ++attempt) {
#if VP37_TELEMETRY_ENABLED
    if (capture) {
      (void)VP37_calibrationTraceAppend();
    }
#endif
    const bool settled = VP37_calibrationSweep(self, storage, &baselineHz);
    VP37CalibrationWindow rest = {.baselineHz = baselineHz};
    const bool restSettled =
        VP37_calibrationPermitted(self, storage) &&
        VP37_waitForCalibrationSettle(self, &rest, VP37_CAL_PHASE_RETURN, 0U,
                                      storage);
    const bool accepted =
        restSettled && settled &&
        VP37_acceptSweep(self, storage, &rest, &learning, attempt + 1U);
#if VP37_TELEMETRY_ENABLED
    VP37_calibrationTraceEnd(self, restSettled, rest.position);
#endif
    if (accepted || !restSettled) {
      return accepted;
    }
  }
  return false;
}

bool VP37_startupCalibration(VP37Pump *self,
                             const VP37CalibrationStorage *storage) {
  VP37Feedback *const feedback = &self->feedback;
  const VP37CalibrationReference empty = {0};
  VP37_setReferenceSource(feedback, VP37_CAL_SOURCE_NONE, &empty);
  feedback->calibrationInterrupted = false;
#if VP37_TELEMETRY_ENABLED
  const bool capture = VP37_calibrationTraceBegin(storage != NULL) == HAL_OK;
#else
  const bool capture = false;
#endif
  bool calibrated;
  if (storage == NULL) {
    uint32_t baselineHz = 0U;
    calibrated = VP37_calibrationSweep(self, NULL, &baselineHz);
    if (calibrated) {
      feedback->calibrationSource = VP37_CAL_SOURCE_MEASURED;
    }
#if VP37_TELEMETRY_ENABLED
    VP37_calibrationTraceEnd(self, false, 0);
#endif
  } else {
    VP37CalibrationWindow rest = {0};
    VP37CalibrationReference reference = {0};
    const bool restSettled =
        (storage->allowed != NULL) && (storage->load != NULL) &&
        (storage->save != NULL) &&
        VP37_waitForCalibrationSettle(self, &rest, VP37_CAL_PHASE_START, 0U,
                                      storage);
    const bool reused = restSettled && (storage->load(&reference) == HAL_OK) &&
                        VP37_referenceValid(&reference) &&
                        VP37_applyReference(feedback, &reference, &rest);
    if (reused) {
      VP37_setReferenceSource(feedback, VP37_CAL_SOURCE_REUSED, &reference);
      deb("VP37 calibration reference: reused");
    }
#if VP37_TELEMETRY_ENABLED
    VP37_calibrationTraceEnd(self, restSettled, rest.position);
#endif
    calibrated = reused ||
                 (restSettled &&
                  VP37_learnReference(self, storage, rest.baselineHz, capture));
  }
  if (!calibrated) {
    self->feedback.calibrationDone = false;
    return false;
  }
  hal_pid_controller_set_output_limits(self->pid.controller,
                                       -VP37_PID_CORR_LIMIT_NEGATIVE,
                                       VP37_PID_CORR_LIMIT_POSITIVE_COLD);
  hal_pid_controller_reset(self->pid.controller);
  deb("VP37 calibration: MIN=%d MIDDLE=%d MAX=%d FT=%d/10 valid=%d",
      feedback->adjustMin, feedback->adjustMiddle, feedback->adjustMax,
      (int)feedback->calibrationFtDeciC, feedback->calibrationFtValid);
  return true;
}

#if VP37_LIMIT_FT_CORRECTION_ENABLED
/**
 * @brief One step of the applied correction toward its target.
 * @param applied Correction in effect [Hz].
 * @param target Correction the present fuel temperature asks for [Hz].
 * @return The correction after this step, at most
 * VP37_LIMIT_FT_RATE_HZ_PER_STEP from @p applied.
 */
static int16_t VP37_limitCorrectionStep(int16_t applied, int32_t target) {
  const int32_t step =
      hal_constrain(target - (int32_t)applied, -VP37_LIMIT_FT_RATE_HZ_PER_STEP,
                    VP37_LIMIT_FT_RATE_HZ_PER_STEP);
  return (int16_t)((int32_t)applied + step);
}
#endif

bool VP37_followFuelTemperature(VP37Pump *self) {
  bool changed = false;
#if VP37_LIMIT_FT_CORRECTION_ENABLED
  VP37Feedback *const feedback = &self->feedback;
  // Without a reference there is nothing to correct from; with the sensor
  // broken now the filter and the correction keep the values they have.
  if (feedback->calibrationDone && feedback->calibrationFtValid &&
      ((feedback->lastStatus & ADJ_STATUS_FUEL_TEMP_BROKEN) == 0U)) {
    // Whole-degree readings toggle at a boundary; the filter averages them.
    const float dt = (float)self->pidDtUs * 0.000001f;
    feedback->fuelTempFilteredC =
        hal_math_low_pass(dt / ((float)VP37_LIMIT_FT_FILTER_TAU_S + dt),
                          feedback->fuelTempC, feedback->fuelTempFilteredC);
    const float maxDeltaC = (float)VP37_LIMIT_FT_MAX_DELTA_C;
    const float deltaC =
        hal_constrain(feedback->fuelTempFilteredC -
                          ((float)feedback->calibrationFtDeciC * 0.1f),
                      -maxDeltaC, maxDeltaC);
    // Slopes in 0.1 Hz/C.
    const int16_t minCorrection = VP37_limitCorrectionStep(
        feedback->limitCorrectionMin,
        (int32_t)lroundf((float)VP37_LIMIT_FT_REST_SLOPE_DHZ_PER_C * 0.1f *
                         deltaC));
    const int16_t maxCorrection = VP37_limitCorrectionStep(
        feedback->limitCorrectionMax,
        (int32_t)lroundf((float)VP37_LIMIT_FT_TOP_SLOPE_DHZ_PER_C * 0.1f *
                         deltaC));
    changed = (minCorrection != feedback->limitCorrectionMin) ||
              (maxCorrection != feedback->limitCorrectionMax);
    if (changed) {
      feedback->limitCorrectionMin = minCorrection;
      feedback->limitCorrectionMax = maxCorrection;
      feedback->adjustMin = feedback->calibratedMin + (int32_t)minCorrection;
      feedback->adjustMax = feedback->calibratedMax + (int32_t)maxCorrection;
      feedback->adjustMiddle =
          ((feedback->adjustMax - feedback->adjustMin) / 2) +
          feedback->adjustMin;
    }
  }
#else
  (void)self;
#endif
  return changed;
}

/**
 * @brief Divide and round half away from zero.
 * @param numerator Any value whose magnitude leaves room for half of
 * @p denominator.
 * @param denominator Positive divisor.
 * @return The quotient rounded to the nearest integer.
 */
static int32_t VP37_divideRounded(int32_t numerator, int32_t denominator) {
  const int32_t half = denominator / 2;
  return (numerator >= 0) ? ((numerator + half) / denominator)
                          : -((half - numerator) / denominator);
}

/**
 * @brief Wait until a calibration endpoint is mechanically stable.
 * @param self VP37 controller instance supplying the board services.
 * @param window Output receiving the trimmed mean position of the stable
 * window and the fuel temperature of its readings; changed only on success.
 * @param probe True for the bench probe, which gives up on the first invalid
 * reading. Both modes retain samples without formatting in this loop.
 * @param pwm Command applied while waiting, for the calibration trace.
 * @return True when a stable valid window is found before timeout.
 */
static bool
VP37_waitForCalibrationSettle(VP37Pump *self, VP37CalibrationWindow *window,
                              VP37CalibrationPhase phase, uint16_t pwm,
                              const VP37CalibrationStorage *storage) {
  const bool probe = phase == VP37_CAL_PHASE_PROBE;
  int32_t samples[VP37_CALIBRATION_STABLE_SAMPLES] = {0};
  int16_t fuelTemps[VP37_CALIBRATION_STABLE_SAMPLES] = {0};
  uint32_t fuelTempBroken = 0U; /* Bit per window slot: sensor broken. */
  uint32_t sampleCount = 0U;
  uint32_t nextSample = 0U;
  const uint32_t startMs = hal_millis();

  while (!hal_millis_deadline_expired(startMs, VP37_CALIBRATION_TIMEOUT_MS)) {
    hal_delay_ms(VP37_CALIBRATION_SAMPLE_INTERVAL_MS);
    self->callbacks.feedWatchdog();

    if (probe &&
        (!self->callbacks.driveAllowed() || !self->callbacks.driveEnabled())) {
      return false;
    }
    if ((storage != NULL) &&
        (!self->callbacks.driveAllowed() ||
         ((pwm != 0U) &&
          (!storage->allowed() || !self->callbacks.driveEnabled())))) {
      self->feedback.calibrationInterrupted = true;
      return false;
    }
    const adjustometer_reading_t reading = VP37_readAdjustometer(self);
#if VP37_TELEMETRY_ENABLED
    VP37_calibrationTraceRecord(&reading, pwm, phase);
#endif
    if (!reading.commOk || !reading.feedbackFresh ||
        (reading.status &
         (ADJ_STATUS_SIGNAL_LOST | ADJ_STATUS_BASELINE_PENDING)) != 0U) {
      if (storage != NULL) {
        self->feedback.calibrationInterrupted = true;
      }
      if (probe || (storage != NULL)) {
        return false;
      }
      sampleCount = 0U;
      nextSample = 0U;
      continue;
    }

    if (storage != NULL) {
      if ((reading.baselineHz == 0U) ||
          (reading.baselineHz > (uint32_t)VP37_REFERENCE_MAX_HZ) ||
          (reading.signalHz == 0U) ||
          (reading.signalHz > (uint32_t)VP37_REFERENCE_MAX_HZ) ||
          ((reading.status & ADJ_STATUS_VOLTAGE_BAD) != 0U) ||
          ((window->baselineHz != 0U) &&
           (reading.baselineHz != window->baselineHz))) {
        self->feedback.calibrationInterrupted = true;
        return false;
      }
      window->baselineHz = reading.baselineHz;
    }
    samples[nextSample] = VP37_readingPosition(&reading);
    fuelTemps[nextSample] = reading.fuelTempC;
    if (((reading.status & ADJ_STATUS_FUEL_TEMP_BROKEN) != 0U) ||
        (reading.fuelTempC < ADJUSTOMETER_FUEL_TEMP_MIN_C) ||
        (reading.fuelTempC > ADJUSTOMETER_FUEL_TEMP_MAX_C)) {
      fuelTempBroken |= 1U << nextSample;
    } else {
      fuelTempBroken &= ~(1U << nextSample);
    }
    nextSample = (nextSample + 1U) % VP37_CALIBRATION_STABLE_SAMPLES;
    if (sampleCount < VP37_CALIBRATION_STABLE_SAMPLES) {
      sampleCount++;
    }

    if (!hal_elapsed_u32(hal_millis(), startMs,
                         VP37_CALIBRATION_MIN_SETTLE_MS) ||
        (sampleCount < VP37_CALIBRATION_STABLE_SAMPLES)) {
      continue;
    }

    int32_t minValue = samples[0];
    int32_t maxValue = samples[0];
    int32_t sum = samples[0];
    for (uint32_t i = 1U; i < VP37_CALIBRATION_STABLE_SAMPLES; i++) {
      if (samples[i] < minValue) {
        minValue = samples[i];
      }
      if (samples[i] > maxValue) {
        maxValue = samples[i];
      }
      sum += samples[i];
    }

    if ((maxValue - minValue) <= VP37_CALIBRATION_STABLE_SPAN_HZ) {
      sum -= minValue;
      sum -= maxValue;
      const uint32_t kept = VP37_CALIBRATION_STABLE_SAMPLES - 2U;
      window->position = sum / (int32_t)kept;
      window->fuelTempSumC = 0;
      for (uint32_t i = 0U; i < VP37_CALIBRATION_STABLE_SAMPLES; i++) {
        window->fuelTempSumC += (int32_t)fuelTemps[i];
      }
      window->fuelTempValid = fuelTempBroken == 0U;
      return true;
    }
  }

  return false;
}

/**
 * @brief Get the PWM value used during maximum-range calibration.
 * @return PWM command used for calibration.
 */
static int32_t VP37_getMaxAdjustometerPWMVal(VP37Pump *self) {
  (void)self;
  return hal_map(VP37_CALIBRATION_MAX_PERCENTAGE, 0, 100, 0,
                 VP37_PWM_RESOLUTION);
}

#if VP37_TELEMETRY_ENABLED
hal_status_t VP37_probeCalibrationMaximum(VP37Pump *self, int32_t *maximum) {
  if ((self == NULL) || (maximum == NULL)) {
    return HAL_EINVAL;
  }
  if (!VP37_isReady(self) || !self->demand.atRest ||
      !self->demand.targetValid || !self->demand.desiredValid ||
      self->demand.requestedPercent != 0.0f || self->output.finalPWM != 0 ||
      self->demand.target != self->feedback.adjustMin ||
      self->demand.desired != self->feedback.adjustMin ||
      self->pid.terms.integral != 0.0f || !self->callbacks.driveAllowed() ||
      !self->callbacks.driveEnabled()) {
    return HAL_ESTATE;
  }
  const int32_t pwm = VP37_getMaxAdjustometerPWMVal(self);
  VP37CalibrationWindow window = {0};
  const hal_status_t capture = VP37_calibrationTraceBegin(false);
  if (capture != HAL_OK) {
    return capture;
  }
  self->callbacks.writeQuantityPwm(pwm);
  const bool settled = VP37_waitForCalibrationSettle(
      self, &window, VP37_CAL_PHASE_PROBE, (uint16_t)pwm, NULL);
  self->callbacks.writeQuantityPwm(0);
  self->controlStarted = false;
  self->pidStarted = false;
  if (settled) {
    *maximum = window.position;
  }
  VP37_calibrationProbeEnd(self, (uint16_t)pwm, settled, window.position);
  return settled ? HAL_OK : HAL_ETIMEOUT;
}
#endif
