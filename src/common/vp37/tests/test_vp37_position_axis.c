/* The position axis of the VP37 module: the signed position it reads from the
 * Adjustometer, the calibration on that axis and its stored reference,
 * control around limits below zero, and limits that hold as the fuel warms.
 * The fake board models the actuator: during calibration the position
 * follows the command, later the test places it. */
#include "vp37_internal.h"
#include "vp37_pump_setup.h"
#include <hal/storage/hal_eeprom.h>
#include <hal/storage/hal_kv.h>
#include <hal/usb/hal_usb.h>
#include <stdlib.h>
#include <string.h>

/* After the HAL headers: Unity's noreturn macro would rename their
 * attribute. */
#include "unity.h"

/* After the HAL configuration: the CAN part of the bridge needs it. */
#include "../../tests/hal_mock_c_bridge.h"

/** Baseline of the fake Adjustometer [Hz]. */
#define AXIS_BASELINE_HZ 412345U
/** Published magnitude below which the Adjustometer holds zero [Hz]. */
#define AXIS_ZERO_HOLD_HZ 50

static VP37Pump pump;

static struct {
  int32_t lastPwm;
  bool valveOpen;              /* The stop valve output as it reads back. */
  bool valveOpenRequested;     /* Last state the module asked the valve for. */
  bool valveOpenRefused;       /* The valve never opens, as with a dead bus. */
  uint32_t liftsWithValveOpen; /* Calibration commands above zero, or samples
                                  under one, while the valve was open. */
  uint32_t liftedReadsUnpermitted; /* Samples under a calibration command
                                      above zero after permission ended. */
  bool followCommand; /* Calibration: rest at PWM 0, top otherwise. */
  int32_t rest;       /* Positions the calibration finds [Hz]. */
  int32_t top;
  int16_t restFuelTempC; /* Fuel temperature while at rest and at the top. */
  int16_t topFuelTempC;
  int32_t position; /* Position once the test places the actuator [Hz]. */
  int16_t fuelTempC;
  uint8_t status;
  bool signalDropped; /* A lost signal also zeroes the published frequency. */
  uint32_t number;
  uint32_t transfers;
  bool extension;
  bool tornExtension;
  int16_t chipTempDeciC;
  uint32_t baselineHz;
  uint32_t sweeps;
  uint32_t denyAtSweep;
  bool denyOneLift;
  int32_t sweepOffset[3];
  uint32_t returnedAtMs;
  int32_t returnOffset;
} board;

/* The calibration must never lift the actuator while the pump can deliver
 * fuel. */
static void noteLiftWithValveOpen(void) {
  if (board.followCommand && board.valveOpen && (board.lastPwm > 0)) {
    ++board.liftsWithValveOpen;
  }
}
static void writeQuantity(int32_t value) {
  if ((value > 0) && (board.lastPwm == 0)) {
    ++board.sweeps;
  }
  if ((value == 0) && (board.lastPwm > 0)) {
    board.returnedAtMs = hal_millis();
  }
  board.lastPwm = value;
  noteLiftWithValveOpen();
}
static void writeTiming(int32_t value) { (void)value; }
static void setStopValve(bool open) {
  board.valveOpenRequested = open;
  board.valveOpen = open && !board.valveOpenRefused;
  noteLiftWithValveOpen();
}
static bool stopValveOpen(void) { return board.valveOpen; }

/* One fast frame as the Adjustometer publishes it: the filtered frequency
 * falls as the actuator lifts and pulseHz is its zero-held magnitude. */
static hal_status_t transfer(uint8_t reg, uint8_t *out, size_t length) {
  board.transfers++;
  noteLiftWithValveOpen();
  if (board.followCommand && (board.lastPwm > 0) &&
      (board.sweeps >= board.denyAtSweep)) {
    ++board.liftedReadsUnpermitted;
  }
  if (((size_t)reg + length) > ADJUSTOMETER_TOTAL_REG_COUNT) {
    return HAL_EBUS;
  }
  const bool atTop = board.followCommand && (board.lastPwm > 0);
  int32_t position =
      board.followCommand ? (atTop ? board.top : board.rest) : board.position;
  if (atTop && (board.sweeps <= COUNTOF(board.sweepOffset))) {
    position += board.sweepOffset[board.sweeps - 1U];
  }
  if (board.followCommand && !atTop && (board.sweeps != 0U) &&
      !hal_elapsed_u32(hal_millis(), board.returnedAtMs,
                       VP37_CALIBRATION_MIN_SETTLE_MS + 1U)) {
    position += board.returnOffset;
  }
  const int32_t magnitude = (position < 0) ? -position : position;
  adjustometer_feedback_t sample = {0};
  sample.baselineHz = board.baselineHz;
  sample.filteredHz = board.signalDropped
                          ? 0U
                          : (uint32_t)((int32_t)board.baselineHz - position);
  sample.rawHz = sample.filteredHz;
  sample.pulseHz = (int16_t)((magnitude <= AXIS_ZERO_HOLD_HZ) ? 0 : magnitude);
  sample.voltage = 140U;
  sample.fuelTemp = board.followCommand
                        ? (atTop ? board.topFuelTempC : board.restFuelTempC)
                        : board.fuelTempC;
  sample.status = board.status;
  sample.number = ++board.number;
  sample.measuredUs = hal_micros();
  uint8_t registers[ADJUSTOMETER_TOTAL_REG_COUNT] = {0};
  adjustometer_feedback_encode(registers + ADJUSTOMETER_FEEDBACK_START, &sample,
                               2U);
  if (board.extension) {
    registers[ADJUSTOMETER_REG_EXT_VERSION] = ADJUSTOMETER_EXT_VERSION;
    registers[ADJUSTOMETER_REG_EXT_SEQ_BEGIN] = 6U;
    registers[ADJUSTOMETER_REG_EXT_SEQ_END] = board.tornExtension ? 8U : 6U;
    registers[ADJUSTOMETER_REG_EXT_FLAGS] =
        ADJUSTOMETER_EXT_FLAG_CHIP_TEMP_VALID;
    /* Deliberately older position data in the slow publication. */
    jh_store_be32(registers + ADJUSTOMETER_REG_SIGNAL_HZ,
                  AXIS_BASELINE_HZ - 900U);
    jh_store_be32(registers + ADJUSTOMETER_REG_BASELINE_HZ, AXIS_BASELINE_HZ);
    jh_store_be16(registers + ADJUSTOMETER_REG_CHIP_TEMP_DECI_C,
                  (uint16_t)board.chipTempDeciC);
  }
  memcpy(out, registers + reg, length);
  return HAL_OK;
}

static const VP37Callbacks callbacks = {
    .writeQuantityPwm = writeQuantity,
    .writeTimingPwm = writeTiming,
    .setStopValveOpen = setStopValve,
    .stopValveOpen = stopValveOpen,
    .adjustometerTransfer = transfer,
};

static struct {
  VP37CalibrationReference reference;
  hal_status_t loadStatus;
  hal_status_t saveStatus;
  uint32_t saves;
} calibration;

static hal_status_t loadCalibration(VP37CalibrationReference *reference) {
  *reference = calibration.reference;
  return calibration.loadStatus;
}

static hal_status_t saveCalibration(const VP37CalibrationReference *reference) {
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
  TEST_ASSERT_FALSE(board.valveOpen);
  calibration.reference = *reference;
  ++calibration.saves;
  return calibration.saveStatus;
}

static bool calibrationPermitted(void) {
  if (board.denyOneLift && board.lastPwm > 0) {
    board.denyOneLift = false;
    return false;
  }
  return board.sweeps < board.denyAtSweep;
}

/* The ECU's rule: the start closes the stop valve for the calibration. */
static const VP37CalibrationStorage calibrationStorage = {
    .load = loadCalibration,
    .save = saveCalibration,
    .calibrationPermitted = calibrationPermitted,
    .closesStopValve = true,
};

/* Feed the ECU supply divider @p volts; 0 leaves the reading missing. */
static void injectEcuSupply(float volts) {
  const float ratio = ((float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_HIGH_OHMS +
                       (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS) /
                      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS;
  fiesta_test_adc_inject(JH_HW_NODE_VP37_PIN_SUPPLY_ADC,
                         (int)(volts / ratio * 4095.0f / 3.3f + 0.5f));
}

void setUp(void) {
  fiesta_test_set_millis(0U);
  memset(&board, 0, sizeof(board));
  memset(&pump, 0, sizeof(pump));
  memset(&calibration, 0, sizeof(calibration));
  board.baselineHz = AXIS_BASELINE_HZ;
  board.denyAtSweep = UINT32_MAX;
  calibration.loadStatus = HAL_ENOENT;
  calibration.saveStatus = HAL_OK;
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setCallbacks(&pump, &callbacks));
  injectEcuSupply(14.0f);
}

#if VP37_TELEMETRY_ENABLED
static uint32_t takeCalibrationTraces(void) {
  VP37CalibrationSample sample;
  VP37CalibrationResult result;
  uint32_t traces = 0U;
  uint32_t samples = 0U;
  for (;;) {
    while (VP37_readCalibrationTrace(&sample) == HAL_OK) {
      samples++;
    }
    if (VP37_takeCalibrationResult(&result) != HAL_OK) {
      return traces;
    }
    TEST_ASSERT_EQUAL_UINT32(samples, result.samples);
    traces++;
    samples = 0U;
  }
}

static VP37CalibrationResult takeCalibrationWindows(uint8_t expected) {
  VP37CalibrationSample sample;
  VP37CalibrationResult result;
  uint8_t phases = 0U;
  uint32_t samples = 0U;
  while (VP37_readCalibrationTrace(&sample) == HAL_OK) {
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(VP37_CAL_PHASE_RETURN, sample.phase);
    phases |= (uint8_t)(1U << sample.phase);
    ++samples;
  }
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_takeCalibrationResult(&result));
  TEST_ASSERT_EQUAL_UINT8(expected, phases);
  TEST_ASSERT_EQUAL_UINT32(samples, result.samples);
  TEST_ASSERT_FALSE(result.overflow);
  return result;
}
#endif

/** @brief Free the controller a previous init created and clear the pump. */
static void releasePump(void) {
  if (pump.pid.controller != NULL) {
    hal_pid_controller_destroy(pump.pid.controller);
  }
  memset(&pump, 0, sizeof(pump));
}

void tearDown(void) {
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
  releasePump();
  TEST_ASSERT_EQUAL_UINT32(0U, board.liftsWithValveOpen);
}

/* Top of a reused axis one degree above the reference: the stored width of
 * 8132 holds. */
#define REUSED_WARMER_MAX 8118

static void configureCalibrationStand(void) {
  board.followCommand = true;
  board.rest = -130;
  board.top = 8000;
  board.restFuelTempC = 26;
  board.topFuelTempC = 26;
}

static void
test_learn_reference_and_reuse_with_new_baseline_and_temperature(void) {
  configureCalibrationStand();
  board.sweepOffset[1] = 4;
  board.returnOffset = 7;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(2U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(1U, calibration.saves);
  TEST_ASSERT_EQUAL_INT32((int32_t)AXIS_BASELINE_HZ + 130,
                          calibration.reference.restHz);
  TEST_ASSERT_EQUAL_INT32((int32_t)AXIS_BASELINE_HZ - 8002,
                          calibration.reference.topHz);
  TEST_ASSERT_EQUAL_INT16(260, calibration.reference.fuelTempDeciC);
  TEST_ASSERT_EQUAL_INT32(-123, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8009, VP37_sensorMax(&pump.feedback));
#if VP37_TELEMETRY_ENABLED
  const uint8_t startupPhase = 1U << VP37_CAL_PHASE_START;
  const uint8_t sweepPhases = (1U << VP37_CAL_PHASE_MIN) |
                              (1U << VP37_CAL_PHASE_MAX) |
                              (1U << VP37_CAL_PHASE_RETURN);
  const VP37CalibrationResult check = takeCalibrationWindows(startupPhase);
  TEST_ASSERT_TRUE(check.startupCheck);
  TEST_ASSERT_TRUE(check.restSettled);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_NONE, check.axisSource);
  const VP37CalibrationResult first = takeCalibrationWindows(sweepPhases);
  TEST_ASSERT_EQUAL_INT32(8000, first.maximum);
  const VP37CalibrationResult learned = takeCalibrationWindows(sweepPhases);
  TEST_ASSERT_EQUAL_INT32(-130, learned.minimum);
  TEST_ASSERT_EQUAL_INT32(8004, learned.maximum);
  TEST_ASSERT_TRUE(learned.restSettled);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_LEARNED, learned.axisSource);
  TEST_ASSERT_EQUAL_INT32(learned.restPosition, learned.axisMin);
  TEST_ASSERT_EQUAL_INT32(8009, learned.axisMax);
  TEST_ASSERT_EQUAL_INT32(calibration.reference.topHz, learned.referenceTopHz);
#endif

  VP37_stop(&pump);
  calibration.loadStatus = HAL_OK;
  board.baselineHz += 100U;
  board.rest = -14;
  board.restFuelTempC = 27;
  board.sweeps = 0U;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(1U, calibration.saves);
  TEST_ASSERT_EQUAL_INT32(-14, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(REUSED_WARMER_MAX, VP37_sensorMax(&pump.feedback));
  TEST_ASSERT_EQUAL_INT16(270, pump.feedback.calibrationFtDeciC);
#if VP37_TELEMETRY_ENABLED
  const VP37CalibrationResult reused = takeCalibrationWindows(startupPhase);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_REUSED, reused.axisSource);
  TEST_ASSERT_EQUAL_INT32(-14, reused.restPosition);
  TEST_ASSERT_EQUAL_INT32(REUSED_WARMER_MAX, reused.axisMax);
  TEST_ASSERT_EQUAL_INT32(calibration.reference.restHz, reused.referenceRestHz);
  TEST_ASSERT_EQUAL_INT16(260, reused.referenceFtDeciC);
  TEST_ASSERT_EQUAL_UINT32(0U, takeCalibrationTraces());
#endif
}

/* A stored reference is replaced only on command. A rest position away from
 * it is a fault: no sweep, nothing saved, the pump stays stopped. */
static void test_mismatched_reference_keeps_the_pump_stopped(void) {
  configureCalibrationStand();
  calibration.loadStatus = HAL_OK;
  calibration.reference = (VP37CalibrationReference){
      .restHz = (int32_t)AXIS_BASELINE_HZ + 130 +
                VP37_REFERENCE_REST_TOLERANCE_HZ + 1,
      .topHz = (int32_t)AXIS_BASELINE_HZ - 7780,
      .fuelTempDeciC = 260,
  };
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_FAILED,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
  TEST_ASSERT_FALSE(VP37_isReady(&pump));
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif

  /* At the edge of the band the same reference is taken, whatever the fuel
   * temperature and with the fuel sensor broken. */
  calibration.reference.restHz -= 1;
  board.restFuelTempC = 71;
  board.status = ADJ_STATUS_FUEL_TEMP_BROKEN;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT32(-130, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(
      -130 + (calibration.reference.restHz - calibration.reference.topHz),
      VP37_sensorMax(&pump.feedback));
  TEST_ASSERT_FALSE(pump.feedback.calibrationFtValid);
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
}

/* Bench, 2026-12-12: the rest position spanned 0.74 units/C of the fuel
 * temperature over heating and cooling. A reference stored at the hot end of
 * the fuel range (120 C) applies at a start at the cold end (-40 C), where the
 * rest sits 119 units lower, with 28 units of spread at one temperature on
 * top. */
static void test_reference_from_the_hot_end_applies_at_a_cold_start(void) {
  configureCalibrationStand();
  board.restFuelTempC = -40;
  board.topFuelTempC = -40;
  calibration.loadStatus = HAL_OK;
  calibration.reference = (VP37CalibrationReference){
      .restHz = (int32_t)AXIS_BASELINE_HZ + 130 - 119 - 28,
      .topHz = (int32_t)AXIS_BASELINE_HZ - 7780,
      .fuelTempDeciC = 1200,
  };
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT32(-130, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(
      -130 + (calibration.reference.restHz - calibration.reference.topHz),
      VP37_sensorMax(&pump.feedback));
  TEST_ASSERT_EQUAL_INT16(-400, pump.feedback.calibrationFtDeciC);
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
}

static void test_mismatched_reference_uses_third_sweep_as_tie_breaker(void) {
  configureCalibrationStand();
  board.sweepOffset[1] = -150;
  board.sweepOffset[2] = 20;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(3U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(1U, calibration.saves);
  TEST_ASSERT_EQUAL_INT32(8010, VP37_sensorMax(&pump.feedback));
#if VP37_TELEMETRY_ENABLED
  TEST_ASSERT_EQUAL_UINT32(4U, takeCalibrationTraces());
#endif
}

static void test_no_reference_saved_after_inconsistent_sweeps(void) {
  configureCalibrationStand();
  board.sweepOffset[1] = -150;
  board.sweepOffset[2] = 150;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_FAILED,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(3U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
  TEST_ASSERT_FALSE(board.valveOpen);
  TEST_ASSERT_FALSE(VP37_isReady(&pump));
}

static void test_calibration_aborts_when_permission_is_lost(void) {
  configureCalibrationStand();
  board.denyAtSweep = 1U;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(1U, board.sweeps);
  // The lift ends on the first sample after the refusal, not with its window.
  TEST_ASSERT_EQUAL_UINT32(0U, board.liftedReadsUnpermitted);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
  TEST_ASSERT_FALSE(board.valveOpen);
}

static void test_one_refusal_during_max_ends_this_attempt(void) {
  configureCalibrationStand();
  board.denyOneLift = true;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_FALSE(board.denyOneLift);
  TEST_ASSERT_EQUAL_UINT32(1U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
  TEST_ASSERT_FALSE(board.valveOpen);
}

static void test_calibration_without_permission_does_not_start(void) {
  // A stored reference is not even checked: reuse and learning alike wait
  // for the board, which on the ECU means a stop valve read back closed.
  configureCalibrationStand();
  calibration.loadStatus = HAL_OK;
  calibration.reference = (VP37CalibrationReference){
      .restHz = (int32_t)AXIS_BASELINE_HZ + 130,
      .topHz = (int32_t)AXIS_BASELINE_HZ - 8000,
      .fuelTempDeciC = 260,
  };
  board.denyAtSweep = 0U;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
  TEST_ASSERT_EQUAL_INT(VP37_CAL_SOURCE_NONE, pump.feedback.calibrationSource);
  TEST_ASSERT_TRUE(pump.feedback.calibrationInterrupted);
  TEST_ASSERT_FALSE(VP37_isReady(&pump));
  TEST_ASSERT_FALSE(board.valveOpen);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
}

static void test_calibration_closes_an_open_stop_valve_first(void) {
  // A valve left open, by a running engine or a retry, closes before the
  // first window and opens only on the qualified axis.
  configureCalibrationStand();
  board.valveOpen = true;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(2U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(0U, board.liftsWithValveOpen);
  TEST_ASSERT_TRUE(board.valveOpen);
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(&pump));
}

/* The bench saves in either valve state; saveCalibration() wants it shut. */
static hal_status_t
saveWithAnyValve(const VP37CalibrationReference *reference) {
  calibration.reference = *reference;
  ++calibration.saves;
  return calibration.saveStatus;
}

/* Sweeps of a start without a usable record: the reference is learned from
 * two sweeps whatever the fuel sensor does. */
#define SWEEPS_WITH_BROKEN_FT 2U

static void test_storage_without_the_valve_rule_leaves_the_valve_alone(void) {
  // The bench's rule: the calibration runs in either valve state and the
  // start neither switches the valve nor waits for its readback.
  const VP37CalibrationStorage bench = {
      .load = loadCalibration,
      .save = saveWithAnyValve,
      .calibrationPermitted = calibrationPermitted,
  };
  configureCalibrationStand();
  board.valveOpen = true;
  board.status = ADJ_STATUS_FUEL_TEMP_BROKEN;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, VP37_initWithCalibration(&pump, &bench));
  TEST_ASSERT_EQUAL_UINT32(SWEEPS_WITH_BROKEN_FT, board.sweeps);
  TEST_ASSERT_TRUE(board.valveOpen);
  TEST_ASSERT_GREATER_THAN_UINT32(0U, board.liftsWithValveOpen);
  board.liftsWithValveOpen = 0U; // allowed here, unlike under the ECU rule

  VP37_stop(&pump);
  releasePump();
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setCallbacks(&pump, &callbacks));
  board.sweeps = 0U;
  // A closed valve that nobody opens stops nothing either; no call may
  // change these two.
  board.valveOpen = false;
  board.valveOpenRequested = true;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, VP37_initWithCalibration(&pump, &bench));
  TEST_ASSERT_EQUAL_UINT32(SWEEPS_WITH_BROKEN_FT, board.sweeps);
  TEST_ASSERT_TRUE(board.valveOpenRequested);
  TEST_ASSERT_FALSE(board.valveOpen);
  TEST_ASSERT_TRUE(VP37_isReady(&pump));
}

/* The reference does not depend on the fuel temperature: a broken fuel
 * sensor neither blocks learning it nor using it at the next start. */
static void
test_broken_fuel_sensor_still_learns_and_reuses_the_reference(void) {
  configureCalibrationStand();
  board.status = ADJ_STATUS_FUEL_TEMP_BROKEN;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(2U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(1U, calibration.saves);
  TEST_ASSERT_FALSE(pump.feedback.calibrationFtValid);
  const int32_t learnedMax = VP37_sensorMax(&pump.feedback);
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif

  VP37_stop(&pump);
  calibration.loadStatus = HAL_OK;
  board.sweeps = 0U;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(1U, calibration.saves);
  TEST_ASSERT_EQUAL_INT32(learnedMax, VP37_sensorMax(&pump.feedback));
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
}

static void test_cold_start_learns_and_uses_the_flash_record_passively(void) {
  const VP37CalibrationStorage kv = {
      .load = VP37_loadCalibrationFromKv,
      .save = VP37_saveCalibrationToKv,
      .calibrationPermitted = calibrationPermitted,
      .closesStopValve = true,
  };
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_eeprom_init(HAL_EEPROM_FLASH, 8192U, 0U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  configureCalibrationStand();
  board.restFuelTempC = -8;
  board.topFuelTempC = -8;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, VP37_initWithCalibration(&pump, &kv));
  TEST_ASSERT_EQUAL_UINT32(2U, board.sweeps);
  VP37CalibrationReference record;
  TEST_ASSERT_EQUAL_INT(HAL_OK, kv.load(&record));
  TEST_ASSERT_EQUAL_INT16(-80, record.fuelTempDeciC);
  VP37_stop(&pump);
#if VP37_TELEMETRY_ENABLED
  TEST_ASSERT_EQUAL_UINT32(3U, takeCalibrationTraces());
#endif
  // Reload the store and change the Adjustometer boot baseline. A retained
  // reference only needs a passive MIN; no sweep runs.
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  board.baselineHz += 100U;
  board.rest += 100;
  board.sweeps = 0U;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, VP37_initWithCalibration(&pump, &kv));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_INT32(-30, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8100, VP37_sensorMax(&pump.feedback));

  // Without permission even the passive check stays off.
  VP37_stop(&pump);
  board.denyAtSweep = 0U;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                        VP37_initWithCalibration(&pump, &kv));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_FALSE(board.valveOpen);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif

  board.denyAtSweep = UINT32_MAX;
  board.restFuelTempC = -2;
  board.rest += 97; // An extrapolated model would accept this MIN.
  board.topFuelTempC = -2;
  // The record holds at any temperature: a rest inside the plausibility band
  // takes it without a sweep and leaves it as it was.
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, VP37_initWithCalibration(&pump, &kv));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_EQUAL_INT32(67, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8197, VP37_sensorMax(&pump.feedback));
  TEST_ASSERT_EQUAL_INT(HAL_OK, kv.load(&record));
  TEST_ASSERT_EQUAL_INT16(-80, record.fuelTempDeciC);

  VP37_stop(&pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_clearCalibrationFromKv());
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, kv.load(&record));
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_clearCalibrationFromKv());
}

static void test_failed_reference_write_keeps_current_calibration(void) {
  configureCalibrationStand();
  calibration.saveStatus = HAL_EIO;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(2U, board.sweeps);
  TEST_ASSERT_EQUAL_UINT32(1U, calibration.saves);
  TEST_ASSERT_TRUE(VP37_isReady(&pump));
}

static void test_bad_supply_keeps_calibration_passive(void) {
  // The ECU reading decides: below 8 V and from 17 V the calibration does
  // not start, whatever the Adjustometer reports.
  static const float rails[] = {7.5f, 17.4f};
  for (size_t i = 0U; i < COUNTOF(rails); i++) {
    releasePump();
    TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setCallbacks(&pump, &callbacks));
    configureCalibrationStand();
    injectEcuSupply(rails[i]);
    TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                          VP37_initWithCalibration(&pump, &calibrationStorage));
    TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
    TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
    TEST_ASSERT_FALSE(board.valveOpen);
  }
  // Without an ECU reading the calibration does not start either, with the
  // Adjustometer's flag set or clear.
  static const uint8_t flags[] = {ADJ_STATUS_VOLTAGE_BAD, ADJ_STATUS_OK};
  for (size_t i = 0U; i < COUNTOF(flags); i++) {
    releasePump();
    TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setCallbacks(&pump, &callbacks));
    configureCalibrationStand();
    injectEcuSupply(0.0f);
    board.status = flags[i];
    TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                          VP37_initWithCalibration(&pump, &calibrationStorage));
    TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
    TEST_ASSERT_EQUAL_UINT32(0U, calibration.saves);
    TEST_ASSERT_FALSE(board.valveOpen);
  }
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
}

static void test_charging_rail_above_the_adjustometer_range_calibrates(void) {
  // 15.9 V is a normal charging rail; the Adjustometer flags its 15.6 V
  // reading against its own 15 V limit, which only reports.
  configureCalibrationStand();
  injectEcuSupply(15.9f);
  board.status = ADJ_STATUS_VOLTAGE_BAD;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(2U, board.sweeps);
  TEST_ASSERT_TRUE(VP37_isReady(&pump));
  TEST_ASSERT_TRUE(board.valveOpen);
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
}

static void
test_stop_valve_that_does_not_open_keeps_a_reused_axis_stopped(void) {
  configureCalibrationStand();
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  VP37_stop(&pump);
  calibration.loadStatus = HAL_OK;
  board.sweeps = 0U;
  // The expander bus is dead while the Adjustometer bus is healthy: the
  // stored axis passes its passive check on good frames, but the stop valve
  // output never opens.
  board.valveOpenRefused = true;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_CALIBRATION_INTERRUPTED,
                        VP37_initWithCalibration(&pump, &calibrationStorage));
  TEST_ASSERT_EQUAL_UINT32(0U, board.sweeps);
  TEST_ASSERT_FALSE(VP37_isReady(&pump));
  // The request is withdrawn, so the next expander write cannot open the
  // valve, and the command stays at zero.
  TEST_ASSERT_FALSE(board.valveOpenRequested);
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
  (void)VP37_setPositionDemandPercentage(&pump, 90.0f);
  for (uint32_t i = 0U; i < 30U; i++) {
    fiesta_test_set_millis(hal_millis() + 5U);
    VP37_process(&pump);
  }
  TEST_ASSERT_EQUAL_INT(0, board.lastPwm);
#if VP37_TELEMETRY_ENABLED
  (void)takeCalibrationTraces();
#endif
}

/* Start the pump against an actuator that rests at @p rest and reaches @p top
 * under the calibration command; afterwards it stands at the rest. */
static void startPump(int32_t rest, int32_t top, int16_t restFuelTempC,
                      int16_t topFuelTempC, uint8_t status) {
  board.followCommand = true;
  board.rest = rest;
  board.top = top;
  board.restFuelTempC = restFuelTempC;
  board.topFuelTempC = topFuelTempC;
  board.status = status;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, VP37_init(&pump));
  board.followCommand = false;
  board.position = rest;
  board.fuelTempC = topFuelTempC;
}

static void
test_normalized_scale_spans_the_axis_and_respects_demand_limit(void) {
  uint16_t value = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, VP37_readPositionNormalized(&pump, &value));
  startPump(-130, 8000, 26, 26, 0);
  board.position = -500;
  TEST_ASSERT_TRUE(VP37_updateAdjustometerPosition(&pump));
  VP37_publish(&pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_readPositionNormalized(&pump, &value));
  TEST_ASSERT_EQUAL_UINT16(0U, value);
  // The middle of the sensor axis -130..8000 is the middle of the stroke.
  board.position = 3935;
  TEST_ASSERT_TRUE(VP37_updateAdjustometerPosition(&pump));
  VP37_publish(&pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_readPositionNormalized(&pump, &value));
  TEST_ASSERT_EQUAL_UINT16(VP37_POSITION_NORMALIZED_MAX / 2U, value);
  TEST_ASSERT_EQUAL_INT32(VP37_STROKE_UNITS / 2, pump.feedback.position);
  board.position = 9000;
  TEST_ASSERT_TRUE(VP37_updateAdjustometerPosition(&pump));
  VP37_publish(&pump);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_readPositionNormalized(&pump, &value));
  TEST_ASSERT_EQUAL_UINT16(VP37_POSITION_NORMALIZED_MAX, value);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandNormalized(
                                    &pump, VP37_POSITION_NORMALIZED_MAX / 2U));
  TEST_ASSERT_EQUAL_INT32(VP37_STROKE_UNITS / 2, pump.demand.target);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandNormalized(
                                    &pump, VP37_POSITION_NORMALIZED_MAX));
  TEST_ASSERT_EQUAL_INT32(VP37_getPositionDemandMaxValue(&pump),
                          pump.demand.target);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, VP37_setPositionDemandNormalized(
                  &pump, VP37_getPositionDemandLimitNormalized(&pump)));
  TEST_ASSERT_EQUAL_INT32(VP37_getPositionDemandMaxValue(&pump),
                          pump.demand.target);
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        VP37_setPositionDemandNormalized(
                            &pump, VP37_POSITION_NORMALIZED_MAX + 1U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandNormalized(&pump, 0U));
  TEST_ASSERT_EQUAL_INT32(0, pump.demand.target);
}

static void step(void) {
  fiesta_test_set_millis(hal_millis() + 5U);
  VP37_process(&pump);
}

/* The reading the board gives for a position on the stroke: the inverse of
 * the module's conversion, on the sensor ends in effect. */
static int32_t sensorOf(int32_t stroke) {
  const int64_t width = (int64_t)VP37_sensorMax(&pump.feedback) -
                        (int64_t)VP37_sensorMin(&pump.feedback);
  const int64_t span =
      (int64_t)pump.feedback.adjustMax - (int64_t)pump.feedback.adjustMin;
  TEST_ASSERT_GREATER_THAN_INT64(0, span);
  const double scaled =
      (double)((int64_t)stroke - (int64_t)pump.feedback.adjustMin) *
      (double)width / (double)span;
  return VP37_sensorMin(&pump.feedback) + (int32_t)llround(scaled);
}

/* Control steps with the actuator on the ramp, one step behind it. */
static void track(uint32_t steps) {
  for (uint32_t i = 0U; i < steps; i++) {
    board.position = sensorOf(pump.demand.desired);
    step();
  }
}

/* The newest reading on the sensor scale. */
static int32_t readPosition(void) {
  TEST_ASSERT_TRUE(VP37_updateAdjustometerPosition(&pump));
  return pump.feedback.sensorPosition;
}

static void
test_feedback_caches_diagnostics_without_using_their_position(void) {
  board.extension = true;
  board.chipTempDeciC = -125;
  board.position = 4500;
  const uint32_t transfers = board.transfers;
  TEST_ASSERT_EQUAL_INT32(4500, readPosition());
  TEST_ASSERT_EQUAL_UINT32(transfers + 1U, board.transfers);
  TEST_ASSERT_TRUE(pump.adjustometer.last.extendedTelemetryValid);
  TEST_ASSERT_EQUAL_INT16(-125, pump.adjustometer.last.chipTempDeciC);
  TEST_ASSERT_EQUAL_INT32(-4500, pump.adjustometer.last.signedDeltaHz);
  TEST_ASSERT_EQUAL_UINT32(AXIS_BASELINE_HZ - 4500U,
                           pump.adjustometer.last.signalHz);
  board.tornExtension = true;
  board.position = 4600;
  TEST_ASSERT_EQUAL_INT32(4600, readPosition());
  TEST_ASSERT_EQUAL_UINT32(transfers + 2U, board.transfers);
  TEST_ASSERT_FALSE(pump.adjustometer.last.extendedTelemetryValid);
  TEST_ASSERT_TRUE(pump.adjustometer.last.feedbackFresh);
}

/* Position a percent demand stands for on the stroke in effect. */
static int32_t percentTarget(float percent) {
  return (int32_t)hal_math_map_f32(
      percent, 0.0f, 100.0f, (float)VP37_getPositionDemandMinValue(&pump),
      (float)VP37_getPositionDemandMaxValue(&pump));
}

// ── Stroke units ────────────────────────────────────────────────────────────

/* A reading turns into stroke units on arrival: the calibrated rest is 0, the
 * calibrated top VP37_STROKE_UNITS, and readings beyond either end keep their
 * distance in proportion. Without a stroke the position stays 0. */
static void test_reading_converts_onto_the_stroke(void) {
  board.position = 1234;
  TEST_ASSERT_EQUAL_INT32(1234, readPosition());
  TEST_ASSERT_EQUAL_INT32(0, pump.feedback.position);
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  const struct {
    int32_t sensor;
    int32_t stroke;
  } cases[] = {
      {-130, 0},  {8000, VP37_STROKE_UNITS},       {3935, 4096},  {-129, 1},
      {-131, -1}, {8130, VP37_STROKE_UNITS + 131}, {-1000, -877}, {2000, 2146},
  };
  for (size_t i = 0U; i < COUNTOF(cases); i++) {
    board.position = cases[i].sensor;
    TEST_ASSERT_EQUAL_INT32(cases[i].sensor, readPosition());
    TEST_ASSERT_EQUAL_INT32(cases[i].stroke, pump.feedback.position);
  }
}

// ── Signed position ─────────────────────────────────────────────────────────

static void test_position_above_the_baseline_reads_negative(void) {
  // A rest 130 Hz above a stale baseline: the Adjustometer publishes the
  // magnitude, the position keeps the sign.
  board.position = -130;
  TEST_ASSERT_EQUAL_INT32(-130, readPosition());
  TEST_ASSERT_TRUE(pump.feedback.positionValid);
  TEST_ASSERT_EQUAL_INT16(130, pump.adjustometer.last.pulseHz);
  board.position = 4500;
  TEST_ASSERT_EQUAL_INT32(4500, readPosition());
}

static void test_position_near_the_baseline_keeps_its_signed_value(void) {
  // The published magnitude is held at zero here; the position is not.
  const int32_t positions[] = {-50, -45, -1, 0, 1, 30, 45, 50};
  for (size_t i = 0U; i < COUNTOF(positions); i++) {
    board.position = positions[i];
    TEST_ASSERT_EQUAL_INT32(positions[i], readPosition());
    TEST_ASSERT_EQUAL_INT16(0, pump.adjustometer.last.pulseHz);
  }
}

static void test_signal_loss_and_pending_baseline_keep_the_last_position(void) {
  board.position = 2000;
  board.signalDropped = true;
  board.status = ADJ_STATUS_SIGNAL_LOST;
  (void)readPosition();
  TEST_ASSERT_FALSE(pump.feedback.positionValid);
  board.signalDropped = false;
  board.status = ADJ_STATUS_OK;
  TEST_ASSERT_EQUAL_INT32(2000, readPosition());
  TEST_ASSERT_TRUE(pump.feedback.positionValid);
  board.position = 2600;
  board.signalDropped = true;
  board.status = ADJ_STATUS_SIGNAL_LOST;
  TEST_ASSERT_EQUAL_INT32(2000, readPosition());
  board.signalDropped = false;
  board.status = ADJ_STATUS_BASELINE_PENDING;
  TEST_ASSERT_EQUAL_INT32(2000, readPosition());
  TEST_ASSERT_TRUE(pump.feedback.positionValid);
}

static void test_signal_loss_still_stops_the_running_pump(void) {
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  (void)VP37_setPositionDemandPercentage(&pump, 40.0f);
  track(20U);
  TEST_ASSERT_GREATER_THAN_INT32(0, board.lastPwm);
  const int32_t position = pump.feedback.position;
  board.signalDropped = true;
  board.status = ADJ_STATUS_SIGNAL_LOST;
  step();
  TEST_ASSERT_FALSE(pump.vp37Initialized);
  TEST_ASSERT_EQUAL_INT32(0, board.lastPwm);
  TEST_ASSERT_EQUAL_INT32(position, pump.feedback.position);
}

static void test_full_diagnostic_queue_cannot_delay_the_signal_loss_stop(void) {
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  (void)VP37_setPositionDemandPercentage(&pump, 40.0f);
  track(20U);
  TEST_ASSERT_GREATER_THAN_INT32(0, board.lastPwm);
  VP37_printEvents(&pump);
  for (unsigned i = 0U; i < COUNTOF(pump.diagnostics.records); ++i) {
    VP37_setStopValveOpen(&pump, true);
  }
  deb("diagnostic-stop sentinel");
  board.signalDropped = true;
  board.status = ADJ_STATUS_SIGNAL_LOST;
  step();
  TEST_ASSERT_FALSE(pump.vp37Initialized);
  TEST_ASSERT_FALSE(board.valveOpen);
  TEST_ASSERT_EQUAL_INT32(0, board.lastPwm);
  TEST_ASSERT_EQUAL_STRING("diagnostic-stop sentinel",
                           fiesta_test_debug_last_line());
  TEST_ASSERT_EQUAL_UINT32(2U,
                           hal_debug_events_dropped(&pump.diagnostics.queue));
  VP37_printEvents(&pump);
  TEST_ASSERT_NOT_NULL(strstr(fiesta_test_serial_last_line(),
                              "VP37 diagnostic log overflow: 2"));
}

// ── Calibration on the signed axis ──────────────────────────────────────────

static void test_calibration_keeps_a_rest_above_the_baseline_below_zero(void) {
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  TEST_ASSERT_TRUE(pump.feedback.calibrationDone);
  TEST_ASSERT_EQUAL_INT32(-130, pump.feedback.calibratedMin);
  TEST_ASSERT_EQUAL_INT32(8000, pump.feedback.calibratedMax);
  TEST_ASSERT_EQUAL_INT32(-130, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8000, VP37_sensorMax(&pump.feedback));
  // The axis spans the whole travel, not the travel less twice the rest, and
  // control sees it as the stroke from 0.
  TEST_ASSERT_EQUAL_INT32(8130, VP37_sensorMax(&pump.feedback) -
                                    VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(0, pump.feedback.adjustMin);
  TEST_ASSERT_EQUAL_INT32(VP37_STROKE_UNITS, pump.feedback.adjustMax);
  TEST_ASSERT_EQUAL_INT32(0, VP37_getPositionDemandMinValue(&pump));
  TEST_ASSERT_EQUAL_INT32(0, pump.demand.desired);
  TEST_ASSERT_TRUE(pump.demand.desiredValid);
  TEST_ASSERT_FALSE(pump.demand.targetValid);
#if VP37_TELEMETRY_ENABLED
  VP37CalibrationSample sample;
  uint32_t samples = 0U;
  while (VP37_readCalibrationTrace(&sample) == HAL_OK) {
    samples++;
  }
  VP37CalibrationResult result;
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_takeCalibrationResult(&result));
  TEST_ASSERT_EQUAL_UINT32(samples, result.samples);
  TEST_ASSERT_EQUAL_INT32(-130, result.minimum);
  TEST_ASSERT_EQUAL_INT32(8000, result.maximum);
  TEST_ASSERT_TRUE(result.valid);
  TEST_ASSERT_TRUE(result.fuelTempValid);
  TEST_ASSERT_EQUAL_INT16(250, result.fuelTempDeciC);
#endif
}

static void
test_calibration_takes_the_mean_fuel_temperature_of_both_ends(void) {
  startPump(100, 8200, 25, 26, ADJ_STATUS_OK);
  TEST_ASSERT_TRUE(pump.feedback.calibrationFtValid);
  TEST_ASSERT_EQUAL_INT16(255, pump.feedback.calibrationFtDeciC);
}

static void test_calibration_with_a_broken_fuel_sensor_has_no_reference(void) {
  startPump(100, 8200, 25, 25, ADJ_STATUS_FUEL_TEMP_BROKEN);
  TEST_ASSERT_TRUE(pump.feedback.calibrationDone);
  TEST_ASSERT_FALSE(pump.feedback.calibrationFtValid);
  // Without a reference the limits stay where the calibration put them.
  board.status = ADJ_STATUS_OK;
  board.fuelTempC = 35;
  (void)VP37_setPositionDemandPercentage(&pump, 0.0f);
  for (uint32_t i = 0U; i < 50U; i++) {
    step();
  }
  TEST_ASSERT_EQUAL_INT32(100, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8200, VP37_sensorMax(&pump.feedback));
}

static void test_calibration_accepts_a_stroke_centred_below_zero(void) {
  // Only the travel qualifies the range; its middle may lie anywhere.
  startPump(-6000, 1000, 25, 25, ADJ_STATUS_OK);
  TEST_ASSERT_TRUE(pump.feedback.calibrationDone);
  TEST_ASSERT_EQUAL_INT32(-6000, VP37_sensorMin(&pump.feedback));
  board.position = -2500;
  TEST_ASSERT_TRUE(VP37_updateAdjustometerPosition(&pump));
  TEST_ASSERT_EQUAL_INT32(VP37_STROKE_UNITS / 2, pump.feedback.position);
  TEST_ASSERT_TRUE(VP37_isReady(&pump));
}

// ── Control on a stroke whose bottom lies below the sensor's zero ───────────

static void test_bottom_below_zero_rests_at_zero_demand(void) {
  startPump(-1500, 7000, 25, 25, ADJ_STATUS_OK);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandPercentage(&pump, 0.0f));
  TEST_ASSERT_TRUE(pump.demand.targetValid);
  TEST_ASSERT_EQUAL_INT32(0, pump.demand.target);
  track(3U);
  TEST_ASSERT_TRUE(pump.demand.atRest);
  TEST_ASSERT_EQUAL_INT32(0, board.lastPwm);
  TEST_ASSERT_EQUAL_INT32(0, pump.demand.desired);
  TEST_ASSERT_EQUAL_INT32(-1500, board.position);
}

static void test_negative_target_ramps_holds_and_returns_to_rest(void) {
  startPump(-1500, 7000, 25, 25, ADJ_STATUS_OK);
  // Ten percent of the usable stroke still lies below the sensor's zero.
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandPercentage(&pump, 10.0f));
  const int32_t target = pump.demand.target;
  TEST_ASSERT_EQUAL_INT32(percentTarget(10.0f), target);
  TEST_ASSERT_LESS_THAN_INT32(0, sensorOf(target));
  // A standing ramp: the first step moves part of the way from the bottom.
  track(1U);
  TEST_ASSERT_FALSE(pump.demand.atRest);
  TEST_ASSERT_GREATER_THAN_INT32(0, pump.demand.desired);
  TEST_ASSERT_LESS_THAN_INT32(target, pump.demand.desired);
  TEST_ASSERT_GREATER_THAN_INT32(0, board.lastPwm);
  int32_t previous = pump.demand.desired;
  for (uint32_t i = 0U; (i < 200U) && (pump.demand.desired != target); i++) {
    track(1U);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(previous, pump.demand.desired);
    previous = pump.demand.desired;
  }
  TEST_ASSERT_EQUAL_INT32(target, pump.demand.desired);
  // Held under drive: the current loop qualifies the quiet hold.
  track(100U);
  TEST_ASSERT_EQUAL_INT32(target, pump.demand.desired);
  TEST_ASSERT_GREATER_OR_EQUAL_INT32(VP37_PWM_MIN, board.lastPwm);
  TEST_ASSERT_TRUE(pump.currentControl.driveSettled);
  // Back to zero: a lone falling step, then the release at the bottom.
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandPercentage(&pump, 0.0f));
  TEST_ASSERT_TRUE(pump.demand.targetMoving);
  track(100U);
  TEST_ASSERT_TRUE(pump.demand.atRest);
  TEST_ASSERT_EQUAL_INT32(0, pump.demand.desired);
  TEST_ASSERT_EQUAL_INT32(0, board.lastPwm);
}

static void test_uncalibrated_pump_has_no_position_limits(void) {
  TEST_ASSERT_EQUAL_INT32(VP37_POSITION_NONE,
                          VP37_getPositionDemandMinValue(&pump));
  TEST_ASSERT_EQUAL_INT32(VP37_POSITION_NONE,
                          VP37_getPositionDemandMaxValue(&pump));
  TEST_ASSERT_EQUAL_INT(HAL_ESTATE, VP37_setPositionDemandValue(&pump, -1));
  TEST_ASSERT_FALSE(pump.demand.targetValid);
}

// ── Limits over the fuel temperature ────────────────────────────────────────

/* Calibrated at 25 C with the bottom below zero, resting at zero demand. */
static void startResting(void) {
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandPercentage(&pump, 0.0f));
  track(2U);
  TEST_ASSERT_TRUE(pump.demand.atRest);
}

/* The longest control period the pump accepts [ms], so minutes of control
 * take few steps. */
#define AXIS_SLOW_STEP_MS 100U
/* The fuel warms over minutes [ms]. */
#define AXIS_WARMING_MS 120000U

/* Rest or hold for @p ms of control steps at AXIS_SLOW_STEP_MS, the actuator
 * on the ramp. */
static void trackSlowly(uint32_t ms) {
  pump.pidTimeUpdate = (float)AXIS_SLOW_STEP_MS;
  for (uint32_t elapsed = 0U; elapsed < ms; elapsed += AXIS_SLOW_STEP_MS) {
    board.position = sensorOf(pump.demand.desired);
    fiesta_test_set_millis(hal_millis() + AXIS_SLOW_STEP_MS);
    VP37_process(&pump);
  }
}

/* Both ends of the stroke hold as the fuel warms: the limits and every demand
 * stay where the calibration put them. */
static void test_limits_stay_calibrated_as_the_fuel_warms(void) {
  startResting();
  TEST_ASSERT_TRUE(pump.feedback.calibrationFtValid);
  (void)VP37_setPositionDemandPercentage(&pump, 50.0f);
  board.fuelTempC = 40;
  track(400U);
  TEST_ASSERT_EQUAL_INT32(-130, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8000, VP37_sensorMax(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(percentTarget(50.0f), pump.demand.target);
  board.fuelTempC = 85;
  trackSlowly(AXIS_WARMING_MS);
  TEST_ASSERT_EQUAL_INT32(-130, VP37_sensorMin(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(8000, VP37_sensorMax(&pump.feedback));
  TEST_ASSERT_EQUAL_INT32(percentTarget(50.0f), pump.demand.target);
}

#if VP37_TELEMETRY_ENABLED
// ── Native calibration report ───────────────────────────────────────────────

static void test_report_does_not_access_the_feedback_bus(void) {
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  (void)VP37_setPositionDemandPercentage(&pump, 50.0f);
  track(20U);
  fiesta_test_set_millis(hal_millis() + VP37_TELEMETRY_UPDATE + 1U);
  VP37_publish(&pump);
  static VP37Snapshot snapshot;
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_readSnapshot(&pump, &snapshot));
  const uint32_t transfers = board.transfers;
  VP37_showDebug(&pump, &snapshot);
  TEST_ASSERT_EQUAL_UINT32(transfers, board.transfers);
}

static void test_calibration_report_prints_the_signed_position(void) {
  startPump(-130, 8000, 25, 25, ADJ_STATUS_OK);
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_usb_init());
  fiesta_test_usb_connected(true);
  VP37_showCalibration();
  const char *line = fiesta_test_debug_last_line();
  TEST_ASSERT_NOT_NULL(strstr(line, "VP37 CAL "));
  TEST_ASSERT_NOT_NULL(strstr(line, "phase:MIN"));
  TEST_ASSERT_NOT_NULL(strstr(line, " adj:-130 "));
  TEST_ASSERT_NOT_NULL(strstr(line, " p:130"));
  // Two samples a call: more calls than the trace has samples.
  for (uint32_t i = 0U; i < 128U; i++) {
    VP37_showCalibration();
    line = fiesta_test_debug_last_line();
    if (strstr(line, "VP37 CAL END") != NULL) {
      break;
    }
  }
  TEST_ASSERT_NOT_NULL(strstr(line, "VP37 CAL END"));
  TEST_ASSERT_NOT_NULL(strstr(line, " min:-130 max:8000 "));
  TEST_ASSERT_NOT_NULL(strstr(line, " calft:25.0 calftok:1"));
}
#endif

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_feedback_caches_diagnostics_without_using_their_position);
  RUN_TEST(test_reading_converts_onto_the_stroke);
  RUN_TEST(test_position_above_the_baseline_reads_negative);
  RUN_TEST(test_position_near_the_baseline_keeps_its_signed_value);
  RUN_TEST(test_signal_loss_and_pending_baseline_keep_the_last_position);
  RUN_TEST(test_signal_loss_still_stops_the_running_pump);
  RUN_TEST(test_full_diagnostic_queue_cannot_delay_the_signal_loss_stop);
  RUN_TEST(test_calibration_keeps_a_rest_above_the_baseline_below_zero);
  RUN_TEST(test_learn_reference_and_reuse_with_new_baseline_and_temperature);
  RUN_TEST(test_mismatched_reference_keeps_the_pump_stopped);
  RUN_TEST(test_reference_from_the_hot_end_applies_at_a_cold_start);
  RUN_TEST(test_mismatched_reference_uses_third_sweep_as_tie_breaker);
  RUN_TEST(test_no_reference_saved_after_inconsistent_sweeps);
  RUN_TEST(test_calibration_aborts_when_permission_is_lost);
  RUN_TEST(test_one_refusal_during_max_ends_this_attempt);
  RUN_TEST(test_calibration_without_permission_does_not_start);
  RUN_TEST(test_calibration_closes_an_open_stop_valve_first);
  RUN_TEST(test_storage_without_the_valve_rule_leaves_the_valve_alone);
  RUN_TEST(test_broken_fuel_sensor_still_learns_and_reuses_the_reference);
  RUN_TEST(test_cold_start_learns_and_uses_the_flash_record_passively);
  RUN_TEST(test_failed_reference_write_keeps_current_calibration);
  RUN_TEST(test_bad_supply_keeps_calibration_passive);
  RUN_TEST(test_charging_rail_above_the_adjustometer_range_calibrates);
  RUN_TEST(test_stop_valve_that_does_not_open_keeps_a_reused_axis_stopped);
  RUN_TEST(test_normalized_scale_spans_the_axis_and_respects_demand_limit);
  RUN_TEST(test_calibration_takes_the_mean_fuel_temperature_of_both_ends);
  RUN_TEST(test_calibration_with_a_broken_fuel_sensor_has_no_reference);
  RUN_TEST(test_calibration_accepts_a_stroke_centred_below_zero);
  RUN_TEST(test_bottom_below_zero_rests_at_zero_demand);
  RUN_TEST(test_negative_target_ramps_holds_and_returns_to_rest);
  RUN_TEST(test_uncalibrated_pump_has_no_position_limits);
  RUN_TEST(test_limits_stay_calibrated_as_the_fuel_warms);
#if VP37_TELEMETRY_ENABLED
  RUN_TEST(test_report_does_not_access_the_feedback_bus);
  RUN_TEST(test_calibration_report_prints_the_signed_position);
#endif
  return UNITY_END();
}
