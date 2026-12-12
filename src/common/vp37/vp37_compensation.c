// VP37 command multipliers: the supply voltage, the fuel-temperature model,
// the measured drive-path resistance and the rate-limited handover between
// them, fed by the shunt scan that vp37_current.c reduces.

#include "vp37_internal.h"

#include "../fiesta_sensor_helpers.h"
#include "../vp37_drive_config.h"
#include <math.h>

// A rail at or above this never occurs in the car and is a fault [V].
#define VP37_SUPPLY_OVERVOLTAGE_V 17.0f
// Below this the ECU reading is missing: its divider or input is broken [V].
#define VP37_LOCAL_VOLTAGE_VALID_MIN_V 5.0f
// Upper end of the normal range, at the overvoltage level. A reading above it
// still scales the command: the divider saturates near 18.8 V, so a saturated
// reading is a lower bound of the rail and can only reduce drive.
// VP37_MAX_EXPECTED_SUPPLY_VOLTAGE is for a missing reading, not a high one.
#define VP37_LOCAL_VOLTAGE_VALID_MAX_V VP37_SUPPLY_OVERVOLTAGE_V
// The Adjustometer flags its reading above this [V] (ADJ_STATUS_VOLTAGE_BAD).
#define VP37_ADJUSTOMETER_VOLTAGE_MAX_V ((float)ADJ_VOLTAGE_MAX_TV * 0.1f)

static float VP37_getCompensationInputVoltage(VP37Pump *self);
static float VP37_predictSupplyVoltage(VP37Pump *self, float measuredVolts);
static void VP37_trackDriveSupply(VP37Pump *self);

hal_status_t VP37_acquireCurrentScan(VP37Pump *self) {
  self->scan.frameNs = VP37_currentScanFrameNs();
  self->scan.running = self->scan.frameNs != 0U;
  if (!self->scan.running) {
    return HAL_ESTATE;
  }
  uint32_t sequence = 0U;
  const hal_status_t status = VP37_currentScanPoll(&sequence);
  if (sequence == 0U) {
    return status;
  }
  const uint32_t advanced = sequence - self->scan.lastSequence;
  if ((self->scan.lastSequence != 0U) && (advanced > 1U) &&
      (advanced < (UINT32_MAX / 2U))) {
    self->scan.gaps += advanced - 1U;
  }
  self->scan.lastSequence = sequence;
  self->scan.blocks++;
  return status;
}

hal_status_t VP37_serviceCurrentScan(VP37Pump *self) {
  (void)VP37_acquireCurrentScan(self);
  VP37CurrentPulseResult result;
  uint32_t sequence = 0U;
  const hal_status_t status = VP37_currentScanCollect(&result, &sequence);
  if (sequence == 0U) {
    return status;
  }
  // The shunt zero learns while the actuator is released: the startup median
  // runs before the control code and its board noise follows the code layout.
  VP37_currentZeroUpdate(self->demand.atRest && (self->output.finalPWM <= 0),
                         hal_micros(), &result);
  self->scan.zeroCounts = VP37_currentZero();
  self->scan.zeroLearns = VP37_currentZeroLearns();
  self->scan.cycleResult = result;
  self->scan.cycleResultStatus = status;
  self->scan.cycleResultSequence++;
  self->scan.reducedUs = hal_micros();
  if (!self->thermal.observationEnabled || self->demand.atRest ||
      (self->output.finalPWM <= 0)) {
    return status;
  }
  const VP37CurrentCommand *command =
      VP37_matchCurrentSample(self, hal_micros());
  const bool currentUsable = command != NULL;
  if (currentUsable) {
    self->currentControl.matchedCommand = *command;
  }
  self->currentControl.matchedSampleSequence = self->scan.cycleResultSequence;
  self->currentControl.matchFound = currentUsable;
  self->currentControl.matchCached = true;
  self->supply.cycleVolts = result.supplyLatestVolts;
  self->supply.cycleUs = result.supplyLatestUs;
  self->supply.cycleValid = result.supplyLatestValid;
  // Resistance uses the capture's own voltage and historical PWM latch.
  // A quiet state reached after the capture cannot qualify that capture.
  self->thermal.cycleValid = currentUsable;
  self->thermal.cycleSettled = currentUsable && command->driveSettled;
  self->thermal.cycleAmps = currentUsable ? result.meanAmps : 0.0f;
  self->thermal.cycleVolts = result.supplyValid ? result.supplyVolts : 0.0f;
  self->thermal.cyclePwm = result.latchedPwm;
  self->thermal.cycleDrive = currentUsable ? command->pwm : 0;
  self->thermal.cycleUs = result.cycleStartUs + (result.onTimeUs / 2U);
  return status;
}

void VP37_updateVoltageCorrection(VP37Pump *self, float dt) {
  float measuredVolts = VP37_getCompensationInputVoltage(self);
  if (measuredVolts < VP37_MIN_COMPENSATION_VOLTAGE) {
    measuredVolts = VP37_MIN_COMPENSATION_VOLTAGE;
  }
  self->supply.inputVolts = measuredVolts;
  const float predictedVolts = VP37_predictSupplyVoltage(self, measuredVolts);
  if (!self->supply.ready) {
    self->supply.heldVolts = measuredVolts;
    self->supply.ready = true;
  } else if (self->supply.frozen) {
    // Diagnostic: keep the scale where it is so the supply loop stays open.
  } else if (self->supply.cycleUsed) {
    self->supply.heldVolts = predictedVolts;
  } else {
    // The local fallback is a 40 us snapshot; only that path needs smoothing.
    self->supply.heldVolts += (measuredVolts - self->supply.heldVolts) * dt /
                              (VP37_VOLTAGE_FILTER_S + dt);
  }
  self->supply.correction = VP37_NOMINAL_VOLTAGE / self->supply.heldVolts;
}

/* Predict only the command scale. Resistance learning keeps the measured rail.
   RP2040 PWM latches at wrap; half a period is its average remaining delay. */
static float VP37_predictSupplyVoltage(VP37Pump *self, float measuredVolts) {
  self->supply.predictionVolts = 0.0f;
  self->supply.cycleAgeUs = 0U;
  if (!self->supply.cycleUsed || self->supply.frozen) {
    self->supply.predictionReady = false;
    self->supply.voltageSlope = 0.0f;
  } else {
    const uint32_t elapsedUs =
        self->supply.cycleUs - self->supply.predictionSampleUs;
    if (!self->supply.predictionReady ||
        (elapsedUs >= VP37_CYCLE_VOLTAGE_MAX_AGE_US)) {
      self->supply.voltageSlope = 0.0f;
    } else if (elapsedUs != 0U) {
      const float sampleDt = (float)elapsedUs * 0.000001f;
      const float slope =
          (measuredVolts - self->supply.predictionSampleVolts) / sampleDt;
      const float filtered = self->supply.voltageSlope +
                             (slope - self->supply.voltageSlope) * sampleDt /
                                 (VP37_VOLTAGE_SLOPE_FILTER_S + sampleDt);
      // Drop the lead promptly when a ramp stops or reverses. Filtering only
      // its growth avoids a false pulse after a supply step has finished.
      self->supply.voltageSlope =
          hal_constrain(filtered, fminf(0.0f, slope), fmaxf(0.0f, slope));
    } else {
      // A repeated window advances the prediction horizon, not the slope.
    }
    if (!self->supply.predictionReady || (elapsedUs != 0U)) {
      self->supply.predictionSampleUs = self->supply.cycleUs;
      self->supply.predictionSampleVolts = measuredVolts;
      self->supply.predictionReady = true;
    }
    self->supply.cycleAgeUs = hal_micros() - self->supply.cycleUs;
    const float horizon = ((float)self->supply.cycleAgeUs * 0.000001f) +
                          (0.5f / (float)VP37_PWM_FREQUENCY_HZ);
    self->supply.predictionVolts = hal_constrain(
        self->supply.voltageSlope * horizon, -VP37_VOLTAGE_PREDICTION_LIMIT_V,
        VP37_VOLTAGE_PREDICTION_LIMIT_V);
  }
  return fmaxf(VP37_MIN_COMPENSATION_VOLTAGE,
               measuredVolts + self->supply.predictionVolts);
}

/**
 * @brief Whether the ECU reading shows the Adjustometer reading wrong.
 * @param ecuVolts ECU reading of the rail [V].
 * @param adjustometerVolts Reading the Adjustometer flagged bad [V].
 * @return True when the ECU sees the rail in normal operation, from
 * ADJ_VOLTAGE_MIN_TV up to VP37_MAX_EXPECTED_SUPPLY_VOLTAGE, and more than
 * VP37_SUPPLY_COMPARE_MARGIN_TV away from the Adjustometer reading.
 * @note The flag alone is no fault: a healthy alternator holds the rail above
 * the Adjustometer's 15 V, and both readings agree there. A fast change shows
 * here while the Adjustometer filter trails it; the ECU confirms the fault
 * only after it lasts.
 */
static bool VP37_adjustometerVoltageContradicted(float ecuVolts,
                                                 float adjustometerVolts) {
  const float minimum = (float)ADJ_VOLTAGE_MIN_TV * 0.1f;
  const float margin = (float)VP37_SUPPLY_COMPARE_MARGIN_TV * 0.1f;
  return (ecuVolts >= minimum) &&
         (ecuVolts <= VP37_MAX_EXPECTED_SUPPLY_VOLTAGE) &&
         (fabsf(ecuVolts - adjustometerVolts) > margin);
}

/**
 * @brief Pick the ECU supply reading that scales the command and compare it
 * with the Adjustometer reading.
 * @param self VP37 controller instance; receives cycleUsed, overRange and
 * the VP37_SUPPLY_FAULT_* bits.
 * @return Rail voltage for the compensation [V].
 * @note Only the ECU divider feeds the result: the scan's one-period mean
 * while the drive runs, the step's snapshot otherwise. The Adjustometer reads
 * the rail behind the diode that feeds its board, against its own regulator,
 * so its reading only classifies the faults; VP37_SUPPLY_COMPARE_MARGIN_TV
 * covers the snapshot ripple.
 */
static float VP37_getCompensationInputVoltage(VP37Pump *self) {
  const bool quantityAtRest = VP37_demandAtRest(self);
  const uint32_t nowUs = hal_micros();
  const bool cycleSource =
      self->supply.cycleEnabled && self->thermal.observationEnabled;
  self->supply.cycleUsed =
      cycleSource && !quantityAtRest && self->supply.cycleValid &&
      isfinite(self->supply.cycleVolts) &&
      (self->supply.cycleVolts >= VP37_LOCAL_VOLTAGE_VALID_MIN_V) &&
      !hal_elapsed_u32(nowUs, self->supply.cycleUs,
                       VP37_CYCLE_VOLTAGE_MAX_AGE_US);
  const float localVolts = self->supply.cycleUsed ? self->supply.cycleVolts
                                                  : self->supply.localVolts;
  const bool localMeasured =
      isfinite(localVolts) && (localVolts >= VP37_LOCAL_VOLTAGE_VALID_MIN_V);
  self->supply.overRange =
      localMeasured && (localVolts > VP37_LOCAL_VOLTAGE_VALID_MAX_V);
  // The step runs on a good, fresh Adjustometer frame only (VP37_process), so
  // its flag describes the rail of this step.
  const bool adjustometerVoltageValid =
      (self->feedback.lastStatus & ADJ_STATUS_VOLTAGE_BAD) == 0U;
  uint8_t faults = 0U;
  // A missing reading takes the highest expected rail, which cannot raise
  // the drive.
  const float resultVolts =
      localMeasured ? localVolts : VP37_MAX_EXPECTED_SUPPLY_VOLTAGE;

  if ((!localMeasured || self->supply.overRange) && adjustometerVoltageValid) {
    // The Adjustometer sees the rail inside 8-15 V, so the ECU reading outside
    // 5-17 V points at the ECU divider or its input.
    faults |= VP37_SUPPLY_FAULT_LOCAL;
  } else if (self->supply.overRange) {
    // The ECU divider measures the power stage rail. The Adjustometer reads
    // it behind the diode that feeds its board (D2 on the ECU board, about
    // 0.3 V), so a rail just above 17 V already lies above the Adjustometer's
    // range. Its flag is set on this branch; a reading below its range
    // confirms nothing.
    if (self->feedback.supplyVolts > VP37_ADJUSTOMETER_VOLTAGE_MAX_V) {
      faults |= VP37_SUPPLY_FAULT_OVERVOLTAGE;
    }
  } else if (localMeasured && !adjustometerVoltageValid &&
             VP37_adjustometerVoltageContradicted(localVolts,
                                                  self->feedback.supplyVolts)) {
    faults |= VP37_SUPPLY_FAULT_ADJUSTOMETER;
  } else {
    // Both readings in range: nothing to classify.
  }
  // The run of each fault is counted here, over every comparison; a reader
  // that samples the published bits less often would join separate runs.
  const uint32_t nowMs = hal_millis();
  for (uint32_t i = 0U; i < VP37_SUPPLY_FAULT_COUNT; i++) {
    const uint8_t bit = (uint8_t)(1U << i);
    if (((faults & bit) != 0U) && ((self->supply.faultRuns & bit) == 0U)) {
      self->supply.faultSinceMs[i] = nowMs;
    }
  }
  self->supply.faults = faults;
  self->supply.faultRuns = faults;
  return resultVolts;
}

float VP37_readLocalSupplyVolts(void) {
  return fiesta_adc_read_divided_volts(
      JH_HW_NODE_VP37_PIN_SUPPLY_ADC,
      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_HIGH_OHMS,
      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS);
}

bool VP37_calibrationSupplyValid(void) {
  const float volts = VP37_readLocalSupplyVolts();
  // Only the ECU reading decides here, as it does in control: a charging rail
  // up to VP37_MAX_EXPECTED_SUPPLY_VOLTAGE lies above the Adjustometer's range
  // and is normal, and a missing reading refuses whatever the Adjustometer
  // reports.
  return isfinite(volts) && (volts >= ((float)ADJ_VOLTAGE_MIN_TV * 0.1f)) &&
         (volts < VP37_SUPPLY_OVERVOLTAGE_V);
}

bool VP37_temperatureControlAvailable(float fuelTempC, uint8_t status) {
  const uint8_t invalid = ADJ_STATUS_SIGNAL_LOST | ADJ_STATUS_FUEL_TEMP_BROKEN |
                          ADJ_STATUS_BASELINE_PENDING;
  return isfinite(fuelTempC) && (fuelTempC > 0.0f) &&
         (fuelTempC <= VP37_THERMAL_TEMP_VALID_MAX_C) &&
         ((status & invalid) == 0U);
}

void VP37_updateTemperatureCorrection(VP37Pump *self, float dt) {
  if (!VP37_temperatureControlAvailable(self->thermal.lastFuelTemp,
                                        self->feedback.lastStatus)) {
    return; // Keep the last valid factor; initialization uses unity.
  }
  const float reference =
      1.0f + (VP37_COPPER_TEMP_COEFFICIENT *
              (VP37_PWM_REFERENCE_TEMP_C - VP37_THERMAL_REFERENCE_TEMP_C));
  const float resistance =
      1.0f + (VP37_COPPER_TEMP_COEFFICIENT *
              (self->thermal.lastFuelTemp - VP37_THERMAL_REFERENCE_TEMP_C));
  const float factor =
      hal_constrain(resistance / reference, VP37_TEMPERATURE_FACTOR_MIN,
                    VP37_TEMPERATURE_FACTOR_MAX);
  const float target =
      1.0f + (self->thermal.temperatureCompensationWeight * (factor - 1.0f));
  if (!self->thermal.temperatureReady) {
    self->thermal.temperatureCorrection = target;
    self->thermal.temperatureReady = true;
  } else {
    self->thermal.temperatureCorrection +=
        (target - self->thermal.temperatureCorrection) * dt /
        (VP37_TEMPERATURE_FILTER_S + dt);
  }
}

/**
 * @brief Track the drive-path resistance the shunt capture actually sees.
 * @param self VP37 controller instance to update.
 * @param dt Control period in seconds.
 * @note Coil self-heating moves the required command by several percent while
 * the fuel temperature barely changes, so the measured ratio replaces the
 * fuel-temperature model. A rejected or stale capture keeps the last value and
 * never contributes zero ohms. The first estimate comes only from captures
 * whose historical command and present drive belong to a quiet position,
 * command and supply window; a ready estimate also follows matched captures
 * taken in motion, through a slower filter.
 */
void VP37_updateDriveCorrection(VP37Pump *self, float dt) {
  self->thermal.driveLearning = false;
  VP37_trackDriveSupply(self);
  self->currentControl.driveSettled = VP37_driveIsSettled(self, hal_micros());
  // A ready estimate keeps scaling the command until it goes stale; motion
  // rejects most captures, and flipping back to the model on every rejected
  // cycle stepped the command by the whole thermal difference.
  self->thermal.driveCompensationUsed =
      self->thermal.driveCompensationEnabled &&
      self->thermal.driveResistanceReady &&
      !hal_millis_deadline_expired(self->thermal.driveObservedMs,
                                   VP37_DRIVE_STALE_MS);
  if (!self->thermal.driveCompensationEnabled || !self->thermal.cycleValid ||
      !isfinite(self->thermal.cycleAmps) ||
      !isfinite(self->thermal.cycleVolts)) {
    return;
  }
  if (hal_elapsed_u32(hal_micros(), self->thermal.cycleUs,
                      VP37_DRIVE_MAX_AGE_US) ||
      (self->thermal.driveCycleSeen &&
       (self->thermal.cycleUs == self->thermal.driveLastCycleUs))) {
    return;
  }
  const uint32_t observationUs =
      self->thermal.cycleUs - self->thermal.driveLastCycleUs;
  const float observationDt =
      self->thermal.driveCycleSeen ? ((float)observationUs * 0.000001f) : dt;
  const float filterDt = fminf(observationDt, VP37_DRIVE_FILTER_MAX_STEP_S);
  self->thermal.driveLastCycleUs = self->thermal.cycleUs;
  self->thermal.driveCycleSeen = true;
  const int32_t drive = self->thermal.cycleDrive;
  if ((drive < VP37_DRIVE_MIN_PWM) || (drive > VP37_PWM_MAX) ||
      (self->thermal.cycleAmps < VP37_DRIVE_MIN_CURRENT_A) ||
      (self->thermal.cycleVolts < VP37_LOCAL_VOLTAGE_VALID_MIN_V) ||
      (self->thermal.cycleVolts > VP37_LOCAL_VOLTAGE_VALID_MAX_V)) {
    return;
  }
  // The PWM latch, not the live output, owns this current observation.
  const int32_t gateDelta = self->thermal.cyclePwm - drive;
  if ((gateDelta > VP37_CURRENT_CONTROL_DUTY_TOLERANCE) ||
      (gateDelta < -VP37_CURRENT_CONTROL_DUTY_TOLERANCE)) {
    return;
  }

  const float duty = (float)drive / (float)VP37_PWM_RESOLUTION;
  const float resistance =
      (duty * self->thermal.cycleVolts) / self->thermal.cycleAmps;
  if (!isfinite(resistance) || (resistance <= 0.0f)) {
    return;
  }
  self->thermal.driveObservationOhms = resistance;
  // Healthy captures keep the retained estimate alive during a long supply
  // sweep, even while their electrical transient must not train resistance.
  self->thermal.driveObservedMs = hal_millis();
  if (((self->pid.researchFreezeMask & VP37_RESEARCH_FREEZE_DRIVE_MASK) !=
       0U) &&
      self->thermal.driveResistanceReady) {
    // Observe valid current and refresh its age without training the estimate.
    return;
  }
  const bool quiet =
      self->thermal.cycleSettled && self->currentControl.driveSettled;
  // Only quiet captures build the estimate; once it is ready, matched captures
  // in motion keep it following coil self-heating instead of going stale.
  const bool moving = !quiet && self->thermal.driveResistanceReady &&
                      self->thermal.driveVoltageSettled;
  if (quiet || moving) {
    const float filterS =
        quiet ? VP37_DRIVE_FILTER_S : VP37_DRIVE_FILTER_MOTION_S;
    // Start from the reference: a first capture during motion can reconstruct
    // a resistance that does not belong to the coil.
    if (!(self->thermal.driveResistance > 0.0f)) {
      self->thermal.driveResistance = VP37_DRIVE_REFERENCE_OHMS;
    }
    self->thermal.driveResistance +=
        (resistance - self->thermal.driveResistance) * filterDt /
        (filterS + filterDt);
    if (self->thermal.driveSamples == 0U) {
      self->thermal.driveFirstSampleMs = hal_millis();
    }
    if (self->thermal.driveSamples < VP37_DRIVE_READY_SAMPLES) {
      self->thermal.driveSamples++;
    }
    self->thermal.driveUpdatedMs = hal_millis();
    self->thermal.driveLearning = true;
    self->thermal.driveLearnedSamples++;
    self->thermal.driveResistanceReady =
        (self->thermal.driveSamples >= VP37_DRIVE_READY_SAMPLES) &&
        hal_millis_deadline_expired(self->thermal.driveFirstSampleMs,
                                    VP37_DRIVE_SETTLE_MS);
    self->thermal.driveCorrection =
        hal_constrain(self->thermal.driveResistance / VP37_DRIVE_REFERENCE_OHMS,
                      VP37_TEMPERATURE_FACTOR_MIN, VP37_TEMPERATURE_FACTOR_MAX);
  }
  self->thermal.driveCompensationUsed =
      self->thermal.driveCompensationEnabled &&
      self->thermal.driveResistanceReady;
}

static void VP37_trackDriveSupply(VP37Pump *self) {
  const float volts = self->supply.inputVolts;
  if (!self->thermal.driveVoltageReady ||
      (fabsf(volts - self->thermal.driveVoltageReference) >
       VP37_DRIVE_VOLTAGE_CHANGE_V)) {
    self->thermal.driveVoltageReference = volts;
    self->thermal.driveVoltageChangedMs = hal_millis();
    self->thermal.driveVoltageReady = true;
  }
  // A changing rail and its current transient must not train the slow thermal
  // estimate. Keep using the last ready estimate while observations pause.
  self->thermal.driveVoltageSettled =
      hal_elapsed_u32(hal_millis(), self->thermal.driveVoltageChangedMs,
                      VP37_DRIVE_VOLTAGE_SETTLE_MS);
}

/**
 * @brief Slew the thermal multiplier toward whichever source is in force.
 * @param self VP37 controller instance to update.
 * @param dt Control period in seconds.
 * @note One multiplier only: the measured resistance already contains the fluid
 * effect the fuel-temperature model estimates, so they never stack. They do
 * disagree by whatever the coil has self-heated, so handing over between them
 * used to step the command. Resistance moves on a thermal time scale, far below
 * the rate limit, so the ramp only blunts a handover and never lags a real
 * change. Only the very first value is taken whole: a cyclic ramp touches zero
 * demand several times a second, so snapping at rest would hand the command
 * every wild estimate the ramp produces and defeat the limit where it matters
 * most. A held multiplier (after an arrival, VP37_THERMAL_HOLD_DEFAULT) keeps
 * the value it arrived with plus whatever its source has risen since the
 * source's lowest point; when the hold ends it takes the source value whole,
 * which is a settled estimate there.
 * @param hold The position has arrived where the hold applies.
 */
void HAL_RAM_FUNC(VP37_updateThermalScale)(VP37Pump *self, float dt,
                                           bool hold) {
  if (self->thermal.scaleReady && ((self->pid.researchFreezeMask &
                                    VP37_RESEARCH_FREEZE_DRIVE_MASK) != 0U)) {
    // Keep the applied multiplier too: holding only its source can still slew.
    return;
  }
  const float target = VP37_thermalSource(self);
  if (!self->thermal.scaleReady) {
    self->thermal.scale = target;
    self->thermal.scaleReady = true;
    self->thermal.scaleHeld = false;
  } else if (hold) {
    if (!self->thermal.scaleHeld) {
      self->thermal.scaleHeldBase = self->thermal.scale;
      self->thermal.scaleHeldFloor = target;
      self->thermal.scaleHeld = true;
    } else {
      self->thermal.scaleHeldFloor =
          fminf(self->thermal.scaleHeldFloor, target);
    }
    // The estimate settling after the approach only falls; coil heating
    // raises it. The command passes the rise above the lowest value on.
    self->thermal.scale =
        self->thermal.scaleHeldBase + (target - self->thermal.scaleHeldFloor);
  } else if (self->thermal.scaleHeld) {
    // The target has moved: the moving actuator takes the multiplier it would
    // have had without the hold, as its estimate swings with the motion.
    self->thermal.scale = target;
    self->thermal.scaleHeld = false;
  } else {
    const float step = VP37_THERMAL_SCALE_SLEW_PER_S * dt;
    const float delta = target - self->thermal.scale;
    if (delta > step) {
      self->thermal.scale += step;
    } else if (delta < -step) {
      self->thermal.scale -= step;
    } else {
      self->thermal.scale = target;
    }
  }
}
