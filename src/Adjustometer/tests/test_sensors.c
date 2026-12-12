#include "../../common/tests/hal_mock_c_bridge.h"
#include "include/adj_scan_fixture.h"
#include "unity.h"

#define BLOCK_US                                                               \
  (ADJ_TEST_BLOCK_FRAMES * ADJUSTOMETER_SCAN_CONVERSION_NS *                   \
   ADJ_TEST_SCAN_PINS / 1000U)
#define WINDOW_FRAMES (ADJ_TEST_BLOCK_FRAMES * ADJUSTOMETER_WINDOW_BLOCKS)
#define WIRE_STATUS (ADJ_STATUS_SIGNAL_LOST | ADJ_STATUS_BASELINE_PENDING)
#define TOLERANCE 3
#define RAW_BLOCKS ADJ_TEST_RAW_BLOCKS

void setUp(void) {
  fiesta_test_adc_inject(JH_HW_NODE_SUPPLY_VOLTAGE_PIN_IN, 2600);
  fiesta_test_adc_inject(JH_HW_NODE_FUEL_TEMPERATURE_PIN_IN, 2000);
  adj_test_set_micros(1000U);
  initSensors();
  /* Reading the slow inputs before the scan took its time. */
  adj_test_set_micros(1000U);
  adj_test_scan_restart();
}

void tearDown(void) {}

static adjustometer_feedback_t feedback(void) {
  adjustometer_feedback_t sample = {0};
  TEST_ASSERT_EQUAL_INT(HAL_OK, getAdjustometerFeedback(&sample));
  return sample;
}

static uint32_t expected(int32_t position) {
  return (uint32_t)((int32_t)ADJUSTOMETER_RATIO_BASELINE - position);
}

static void step(int32_t position) {
  adj_test_scan_complete(position);
  updateAdjustometerMeasurement();
}

/* Both coil ends switch at one frequency, half a period each, in antiphase.
 * Every scan block holds whole periods, and a period is not a whole number of
 * scan frames. */
static void test_excitation_drives_the_coils_in_antiphase(void) {
  adj_test_pwm_t pwm[2];
  adj_test_excitation(pwm);
  TEST_ASSERT_EQUAL_UINT8(JH_HW_NODE_EXCITATION_A_PIN_OUT, pwm[0].pin);
  TEST_ASSERT_EQUAL_UINT8(JH_HW_NODE_EXCITATION_B_PIN_OUT, pwm[1].pin);
  TEST_ASSERT_EQUAL_UINT32(pwm[0].frequencyHz, pwm[1].frequencyHz);
  TEST_ASSERT_TRUE(pwm[0].running);
  TEST_ASSERT_TRUE(pwm[1].running);
  TEST_ASSERT_FALSE(pwm[0].inverted);
  TEST_ASSERT_TRUE(pwm[1].inverted);
  TEST_ASSERT_EQUAL_INT(pwm[0].duty, pwm[1].duty);
  /* Counts of the 125 MHz mock timer: 500 a frame. Twice the duty is the
   * whole period, so both halves are equally long. */
  const uint32_t frameCounts =
      (ADJUSTOMETER_SCAN_CONVERSION_NS * ADJ_TEST_SCAN_PINS) / 8U;
  const uint32_t periodCounts = 2U * (uint32_t)pwm[0].duty;
  TEST_ASSERT_EQUAL_UINT32(frameCounts * WINDOW_FRAMES,
                           periodCounts * ADJUSTOMETER_EXCITATION_PERIODS);
  TEST_ASSERT_EQUAL_UINT32(pwm[0].frequencyHz, 125000000U / periodCounts);
  TEST_ASSERT_EQUAL_UINT32(10400U, periodCounts);
  TEST_ASSERT_NOT_EQUAL(0U, periodCounts % frameCounts);
  TEST_ASSERT_EQUAL_UINT32(0U, (frameCounts * ADJ_TEST_BLOCK_FRAMES) %
                                   periodCounts);
}

/* The first complete window makes the module ready; before it the frame
 * reports both pending and lost. */
static void test_first_window_publishes_the_position(void) {
  TEST_ASSERT_EQUAL_HEX8(WIRE_STATUS, feedback().status & WIRE_STATUS);
  for (uint32_t i = 0U; i < (ADJUSTOMETER_WINDOW_BLOCKS - 1U); ++i) {
    step(3000);
    TEST_ASSERT_FALSE(isAdjustometerReady());
  }
  step(3000);
  TEST_ASSERT_TRUE(isAdjustometerReady());

  const adjustometer_feedback_t sample = feedback();
  TEST_ASSERT_EQUAL_HEX8(0U, sample.status & WIRE_STATUS);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(3000), sample.filteredHz);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(3000), sample.rawHz);
  TEST_ASSERT_EQUAL_UINT32(ADJUSTOMETER_RATIO_BASELINE, sample.baselineHz);
  /* The ECU position is the reference minus the signal. */
  TEST_ASSERT_INT32_WITHIN(
      TOLERANCE, 3000, (int32_t)sample.baselineHz - (int32_t)sample.filteredHz);
  TEST_ASSERT_INT16_WITHIN(TOLERANCE, 3000, sample.pulseHz);
  TEST_ASSERT_INT32_WITHIN(TOLERANCE, adj_test_wave(0).across,
                           getAdjustometerAcross());
  TEST_ASSERT_UINT32_WITHIN(2U, adj_test_wave(0).endAmplitude,
                            getAdjustometerExcitation());
  TEST_ASSERT_EQUAL_UINT32(1000U + (ADJUSTOMETER_WINDOW_BLOCKS * BLOCK_US),
                           sample.measuredUs);
  TEST_ASSERT_EQUAL_UINT16(0U, sample.ageUs);
  TEST_ASSERT_EQUAL_UINT32(1U, sample.number);
}

/* The position below the reference comes out as well; its magnitude feeds
 * the diagnostic pulse field. */
static void test_rest_position_lies_below_the_reference(void) {
  adj_test_scan_window(-4170);
  const adjustometer_feedback_t sample = feedback();
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(-4170), sample.filteredHz);
  TEST_ASSERT_TRUE(sample.filteredHz > sample.baselineHz);
  TEST_ASSERT_INT16_WITHIN(TOLERANCE, 4170, sample.pulseHz);
}

/* The published position of a window in which @p changed of @p blocks
 * already carry @p to and the rest still @p from: the ratio averages, then
 * the axis is bent. */
static uint32_t mixed(int32_t from, int32_t to, uint32_t changed,
                      uint32_t blocks) {
  const double a = adj_test_unshape((double)from);
  const double b = adj_test_unshape((double)to);
  const double mean =
      ((a * (double)(blocks - changed)) + (b * (double)changed)) /
      (double)blocks;
  return expected((int32_t)(adj_test_shape(mean) + 0.5));
}

/* After the first window every block gives a new sample: the newer half of
 * the window in the raw field, the whole window in the filtered one. Every
 * block holds whole reference cycles, so a window of two positions is their
 * exact mean. */
static void test_each_block_slides_the_window(void) {
  adj_test_scan_window(0);
  for (uint32_t i = 1U; i <= ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    step(2000);
    const adjustometer_feedback_t sample = feedback();
    TEST_ASSERT_EQUAL_UINT32(1U + i, sample.number);
    const uint32_t recent = (i < RAW_BLOCKS) ? i : RAW_BLOCKS;
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, mixed(0, 2000, recent, RAW_BLOCKS),
                              sample.rawHz);
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE,
                              mixed(0, 2000, i, ADJUSTOMETER_WINDOW_BLOCKS),
                              sample.filteredHz);
  }
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(2000), feedback().filteredHz);
}

/* The result does not depend on where in the excitation period the scan
 * began, nor on how long it has run. */
static void test_position_holds_over_many_windows(void) {
  for (uint32_t i = 0U; i < 7U; ++i) {
    adj_test_scan_skip();
  }
  for (uint32_t i = 0U; i < 40U; ++i) {
    step(-1234);
    if (i >= (ADJUSTOMETER_WINDOW_BLOCKS - 1U)) {
      const adjustometer_feedback_t sample = feedback();
      TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(-1234), sample.filteredHz);
      TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(-1234), sample.rawHz);
    }
  }
}

/* For a block the consumer missed, the block one drive period earlier stays
 * in the window: it stays whole and the next block publishes at once. */
static void test_missed_block_is_bridged(void) {
  adj_test_scan_window(1500);
  adj_test_scan_window(1500);
  const adjustometer_feedback_t before = feedback();
  for (uint32_t missed = 1U; missed < RAW_BLOCKS; ++missed) {
    for (uint32_t i = 0U; i < missed; ++i) {
      adj_test_scan_skip();
    }
    const adjustometer_feedback_t last = feedback();
    step(1500);
    const adjustometer_feedback_t sample = feedback();
    TEST_ASSERT_EQUAL_UINT32(last.number + 1U, sample.number);
    TEST_ASSERT_EQUAL_HEX8(0U, sample.status & WIRE_STATUS);
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), sample.filteredHz);
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), sample.rawHz);
    TEST_ASSERT_EQUAL_UINT16(0U, sample.ageUs);
    adj_test_scan_window(1500);
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), feedback().filteredHz);
  }
  TEST_ASSERT_TRUE(feedback().number > before.number);

  /* The stand-in is the block of the previous drive period: after a move it
   * still carries the old position, between two blocks of the new one. */
  adj_test_scan_window(0);
  step(2000);
  adj_test_scan_skip();
  step(2000);
  const adjustometer_feedback_t moved = feedback();
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, mixed(0, 2000, 2U, RAW_BLOCKS),
                            moved.rawHz);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE,
                            mixed(0, 2000, 2U, ADJUSTOMETER_WINDOW_BLOCKS),
                            moved.filteredHz);
}

/* A gap as long as the raw value leaves too little measured: the window
 * starts again, and the last sample stays published until it is full. */
static void test_long_gap_restarts_the_window(void) {
  adj_test_scan_window(0);
  adj_test_scan_window(0);
  const adjustometer_feedback_t before = feedback();
  for (uint32_t i = 0U; i < RAW_BLOCKS; ++i) {
    adj_test_scan_skip();
  }
  for (uint32_t i = 0U; i < (ADJUSTOMETER_WINDOW_BLOCKS - 1U); ++i) {
    step(2000);
  }
  adjustometer_feedback_t sample = feedback();
  TEST_ASSERT_EQUAL_UINT32(before.number, sample.number);
  TEST_ASSERT_EQUAL_UINT32(before.filteredHz, sample.filteredHz);
  step(2000);
  sample = feedback();
  TEST_ASSERT_EQUAL_UINT32(before.number + 1U, sample.number);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(2000), sample.filteredHz);
}

/* The slow inputs are read in a pause of the scan. The new scan begins at
 * another instant of the excitation period and a whole block after the old
 * one; its blocks continue the window over the bridged one. */
static void test_auxiliary_pause_keeps_the_window(void) {
  adj_test_scan_window(1500);
  updateAuxiliarySensors();
  const adjustometer_feedback_t before = feedback();
  fiesta_test_adc_inject(JH_HW_NODE_FUEL_TEMPERATURE_PIN_IN, 1012);
  adj_test_advance_micros(ADJUSTOMETER_AUX_PERIOD_MS * 1000U);
  /* This block is still of the old scan; the pause follows it. */
  step(1500);
  TEST_ASSERT_EQUAL_UINT32(before.number + 1U, feedback().number);
  adj_test_scan_shift(7.37);
  for (uint32_t i = 1U; i <= ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    step(1500);
    const adjustometer_feedback_t sample = feedback();
    TEST_ASSERT_EQUAL_UINT32(before.number + 1U + i, sample.number);
    TEST_ASSERT_EQUAL_HEX8(0U, sample.status & WIRE_STATUS);
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), sample.filteredHz);
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), sample.rawHz);
  }

  /* The pause delivered the new reading: one filter step towards 40 C. */
  updateAuxiliarySensors();
  TEST_ASSERT_TRUE(feedback().fuelTemp > before.fuelTemp);

  /* The pause costs one block; a block the consumer misses after it is
   * bridged as well. */
  adj_test_advance_micros(ADJUSTOMETER_AUX_PERIOD_MS * 1000U);
  step(1500);
  adj_test_scan_shift(3.81);
  adj_test_scan_skip();
  adjustometer_feedback_t last = feedback();
  step(1500);
  TEST_ASSERT_EQUAL_UINT32(last.number + 1U, feedback().number);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), feedback().filteredHz);

  /* Two missed blocks on top of the pause are as much as the raw value:
   * the window starts again. */
  adj_test_scan_window(1500);
  adj_test_advance_micros(ADJUSTOMETER_AUX_PERIOD_MS * 1000U);
  step(1500);
  last = feedback();
  adj_test_scan_skip();
  adj_test_scan_skip();
  for (uint32_t i = 1U; i < ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    step(1500);
    TEST_ASSERT_EQUAL_UINT32(last.number, feedback().number);
  }
  step(1500);
  TEST_ASSERT_EQUAL_UINT32(last.number + 1U, feedback().number);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1500), feedback().filteredHz);
}

/* A gap before the first window is full restarts it as well. */
static void test_gap_in_the_first_window_restarts_it(void) {
  for (uint32_t i = 0U; i < (ADJUSTOMETER_WINDOW_BLOCKS - 1U); ++i) {
    step(700);
  }
  adj_test_scan_skip();
  step(700);
  TEST_ASSERT_FALSE(isAdjustometerReady());
  for (uint32_t i = 1U; i < ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    TEST_ASSERT_FALSE(isAdjustometerReady());
    step(700);
  }
  TEST_ASSERT_TRUE(isAdjustometerReady());
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(700), feedback().filteredHz);
}

/* A stopped excitation is reported at once and clears with the next valid
 * window; readiness, once reached, stays. */
static void test_missing_excitation_reports_signal_loss(void) {
  adj_test_scan_window(3000);
  adj_test_scan_complete_flat();
  updateAdjustometerMeasurement();
  adjustometer_feedback_t sample = feedback();
  TEST_ASSERT_EQUAL_HEX8(ADJ_STATUS_SIGNAL_LOST, sample.status & WIRE_STATUS);
  TEST_ASSERT_EQUAL_INT16(0, sample.pulseHz);
  TEST_ASSERT_TRUE(isAdjustometerReady());

  for (uint32_t i = 0U; i < (ADJUSTOMETER_WINDOW_BLOCKS - 1U); ++i) {
    step(3000);
    TEST_ASSERT_BITS_HIGH(ADJ_STATUS_SIGNAL_LOST, getAdjustometerStatus());
  }
  step(3000);
  sample = feedback();
  TEST_ASSERT_EQUAL_HEX8(0U, sample.status & WIRE_STATUS);
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(3000), sample.filteredHz);
}

/* A broken wire to the sensor shows in the waveform, not in a missing one:
 * the common pin at its bias, or the driven end swinging over the supply.
 * Within one window the fault is reported. */
static void test_broken_sensor_wire_reports_signal_loss(void) {
  adj_test_scan_window(1000);
  TEST_ASSERT_BITS_LOW(ADJ_STATUS_SIGNAL_LOST, getAdjustometerStatus());
  adj_test_wave_t wave = adj_test_wave(1000);
  wave.commonMean = 2048U;
  for (uint32_t i = 0U; i < ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    adj_test_scan_complete_wave(&wave);
    updateAdjustometerMeasurement();
  }
  TEST_ASSERT_BITS_HIGH(ADJ_STATUS_SIGNAL_LOST, getAdjustometerStatus());
  /* The first good block still shares its window with faulty ones; a whole
   * window after it the position is back. */
  adj_test_scan_window(1000);
  adj_test_scan_window(1000);
  TEST_ASSERT_BITS_LOW(ADJ_STATUS_SIGNAL_LOST, getAdjustometerStatus());
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, expected(1000), feedback().filteredHz);

  /* A broken winding: the driven end swings over nearly the whole converter
   * range behind the divider, both means still agree. */
  wave = adj_test_wave(1000);
  wave.endAmplitude = 2200U;
  wave.endMean = 2400U;
  wave.commonMean = 2400U;
  for (uint32_t i = 0U; i < ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    adj_test_scan_complete_wave(&wave);
    updateAdjustometerMeasurement();
  }
  TEST_ASSERT_BITS_HIGH(ADJ_STATUS_SIGNAL_LOST, getAdjustometerStatus());
  TEST_ASSERT_EQUAL_INT32(0, getAdjustometerPulses());
}

/* Without new blocks the last sample ages into signal loss. */
static void test_stale_measurement_reports_signal_loss(void) {
  adj_test_scan_window(0);
  adj_test_advance_micros(ADJUSTOMETER_SIGNAL_LOSS_US);
  TEST_ASSERT_BITS_LOW(ADJ_STATUS_SIGNAL_LOST, getAdjustometerStatus());
  adj_test_advance_micros(1U);
  const adjustometer_feedback_t sample = feedback();
  TEST_ASSERT_BITS_HIGH(ADJ_STATUS_SIGNAL_LOST, sample.status);
  TEST_ASSERT_EQUAL_UINT16(ADJUSTOMETER_SIGNAL_LOSS_US + 1U, sample.ageUs);
  TEST_ASSERT_EQUAL_INT32(0, getAdjustometerPulses());
}

/* The auxiliary inputs keep their own status bits beside the position. */
static void test_auxiliary_status_joins_the_frame(void) {
  updateAuxiliarySensors();
  adj_test_scan_window(0);
  TEST_ASSERT_EQUAL_HEX8(ADJ_STATUS_OK, feedback().status);

  /* Without a new reading the conversion keeps its result. */
  fiesta_test_adc_inject(JH_HW_NODE_FUEL_TEMPERATURE_PIN_IN, 4090);
  updateAuxiliarySensors();
  TEST_ASSERT_EQUAL_HEX8(ADJ_STATUS_OK, feedback().status);
  readAuxiliaryInputs();
  updateAuxiliarySensors();
  TEST_ASSERT_EQUAL_HEX8(ADJ_STATUS_FUEL_TEMP_BROKEN, feedback().status);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_excitation_drives_the_coils_in_antiphase);
  RUN_TEST(test_first_window_publishes_the_position);
  RUN_TEST(test_rest_position_lies_below_the_reference);
  RUN_TEST(test_each_block_slides_the_window);
  RUN_TEST(test_position_holds_over_many_windows);
  RUN_TEST(test_missed_block_is_bridged);
  RUN_TEST(test_long_gap_restarts_the_window);
  RUN_TEST(test_auxiliary_pause_keeps_the_window);
  RUN_TEST(test_gap_in_the_first_window_restarts_it);
  RUN_TEST(test_missing_excitation_reports_signal_loss);
  RUN_TEST(test_broken_sensor_wire_reports_signal_loss);
  RUN_TEST(test_stale_measurement_reports_signal_loss);
  RUN_TEST(test_auxiliary_status_joins_the_frame);
  return UNITY_END();
}
