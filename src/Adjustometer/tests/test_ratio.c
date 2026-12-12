#include "adjustometer_ratio.h"
#include "include/adj_scan_fixture.h"
#include "unity.h"
#include <string.h>

/* The layout of the firmware: 50 periods in 624 frames, so a period takes
 * 12.48 frames and 312 frames visit every place of it once. */
#define BLOCK 156U
#define CYCLE 312U
#define PERIODS 25U
#define PERIOD_FRAMES 12.48
#define TOLERANCE 3

static uint16_t samples[BLOCK * 8U];
static adjustometer_ratio_t ratio;
static uint16_t lastExcitation;

void setUp(void) { (void)memset(&ratio, 0, sizeof(ratio)); }
void tearDown(void) {}

static adjustometer_ratio_config_t layout(uint8_t pins, uint8_t excitationPos,
                                          uint8_t sensePos) {
  const adjustometer_ratio_config_t config = {
      .pinCount = pins,
      .excitationPos = excitationPos,
      .sensePos = sensePos,
      .cycleFrames = CYCLE,
      .periodsPerCycle = PERIODS,
      .gainNum = EXCITATION_DIVIDER_NUM,
      .gainDen = EXCITATION_DIVIDER_DEN,
      .axisDegrees = ADJUSTOMETER_DETECTION_AXIS_DEG,
      .countsPerUnit = ADJUSTOMETER_COUNTS_PER_UNIT,
      .shapeOrigin = 0,
      .shapeSpan = 1000U,
      .shapePermille = 0,
      .minExcitation = 300U,
      .maxExcitation = 900U,
      .maxMeanMismatch = 400U,
  };
  return config;
}

/* Sum @p blocks consecutive blocks of @p wave that start at @p firstFrame. */
static void collect(const adj_test_wave_t *wave, uint32_t firstFrame,
                    uint32_t blocks, adjustometer_ratio_sums_t *window) {
  const adjustometer_ratio_config_t *const config = &ratio.config;
  (void)memset(window, 0, sizeof(*window));
  for (uint32_t i = 0U; i < blocks; ++i) {
    const uint32_t start = firstFrame + (i * BLOCK);
    adj_test_scan_fill(samples, BLOCK, config->pinCount, config->excitationPos,
                       config->sensePos, PERIOD_FRAMES, start, wave);
    adjustometer_ratio_sums_t sums;
    TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_accumulate(
                                      &ratio, samples, BLOCK, start, &sums));
    TEST_ASSERT_EQUAL_UINT32(BLOCK, sums.frames);
    adjustometer_ratio_add(window, &sums);
  }
}

static hal_status_t measure(const adjustometer_ratio_config_t *config,
                            const adj_test_wave_t *wave, uint32_t firstFrame,
                            uint32_t *signal, int32_t *across) {
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, config));
  adjustometer_ratio_sums_t window;
  collect(wave, firstFrame, 2U, &window);
  adjustometer_ratio_detail_t detail = {0, 0U};
  const hal_status_t status =
      adjustometer_ratio_signal(&ratio, &window, signal, &detail);
  if ((status == HAL_OK) && (across != NULL)) {
    *across = detail.across;
  }
  lastExcitation = detail.excitation;
  return status;
}

static uint32_t published(int32_t position) {
  return (uint32_t)((int32_t)ADJUSTOMETER_RATIO_CENTER - position);
}

/* The published value is the reference minus the position along the axis; the
 * component across it comes out separately and does not move the position. */
static void test_position_follows_the_ratio_along_the_axis(void) {
  static const int32_t positions[] = {-4170, -1500, 0, 2200, 4017};
  static const int32_t sideways[] = {-900, -400, 0, 700};
  const adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  for (size_t i = 0U; i < (sizeof(positions) / sizeof(positions[0])); ++i) {
    for (size_t k = 0U; k < (sizeof(sideways) / sizeof(sideways[0])); ++k) {
      adj_test_wave_t wave = adj_test_wave_raw(positions[i]);
      wave.across = sideways[k];
      uint32_t signal = 0U;
      int32_t across = 12345;
      TEST_ASSERT_EQUAL_INT(HAL_OK,
                            measure(&config, &wave, 0U, &signal, &across));
      TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(positions[i]), signal);
      TEST_ASSERT_INT32_WITHIN(TOLERANCE, sideways[k], across);
      TEST_ASSERT_UINT16_WITHIN(2U, wave.endAmplitude, lastExcitation);
    }
  }
}

/* The scan and the excitation start at any phase to each other. */
static void test_start_phase_does_not_matter(void) {
  const adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  const adj_test_wave_t wave = adj_test_wave_raw(3100);
  for (uint32_t first = 0U; first < 700U; first += 37U) {
    uint32_t signal = 0U;
    TEST_ASSERT_EQUAL_INT(HAL_OK,
                          measure(&config, &wave, first, &signal, NULL));
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(3100), signal);
  }
}

/* A block summed against a reference that restarts gives another phasor: the
 * frame number has to run on through the window. */
static void test_blocks_share_one_time_axis(void) {
  const adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &config));
  const adj_test_wave_t wave = adj_test_wave_raw(-2000);
  adjustometer_ratio_sums_t first;
  adjustometer_ratio_sums_t second;
  adj_test_scan_fill(samples, BLOCK, 4U, 0U, 1U, PERIOD_FRAMES, BLOCK, &wave);
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_accumulate(
                                    &ratio, samples, BLOCK, BLOCK, &first));
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_accumulate(
                                    &ratio, samples, BLOCK, 0U, &second));
  /* Half a cycle apart the reference has turned by half a period. */
  TEST_ASSERT_INT64_WITHIN(first.excitationCos / 100, -first.excitationCos,
                           second.excitationCos);
  /* A start frame beyond one cycle wraps onto the same reference. */
  adjustometer_ratio_sums_t wrapped;
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_accumulate(&ratio, samples, BLOCK,
                                            BLOCK + (7U * CYCLE), &wrapped));
  TEST_ASSERT_EQUAL_INT64(first.excitationCos, wrapped.excitationCos);
  TEST_ASSERT_EQUAL_INT64(first.senseSin, wrapped.senseSin);
}

/* The common point is converted at another instant than the driven end; the
 * frame positions tell by how much, in either order. */
static void test_conversion_order_is_compensated(void) {
  static const uint8_t layouts[][3] = {
      {2U, 0U, 1U}, {4U, 0U, 1U}, {4U, 0U, 3U}, {4U, 2U, 0U}, {8U, 5U, 1U}};
  const adj_test_wave_t wave = adj_test_wave_raw(2600);
  for (size_t i = 0U; i < (sizeof(layouts) / sizeof(layouts[0])); ++i) {
    const adjustometer_ratio_config_t config =
        layout(layouts[i][0], layouts[i][1], layouts[i][2]);
    uint32_t signal = 0U;
    int32_t across = 0;
    TEST_ASSERT_EQUAL_INT(HAL_OK,
                          measure(&config, &wave, 5U, &signal, &across));
    TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(2600), signal);
    TEST_ASSERT_INT32_WITHIN(TOLERANCE, wave.across, across);
  }
}

/* The divider on the monitored end scales the ratio; so does the scale of the
 * published counts, and the axis picks the direction. */
static void test_gain_scale_and_axis(void) {
  const adj_test_wave_t wave = adj_test_wave_raw(3000);
  adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  uint32_t signal = 0U;
  int32_t across = 0;
  /* The fixture puts the end behind the divider of the board; a config
   * that does not undo it sees the ratio grown by that divider. */
  config.gainNum = 1U;
  config.gainDen = 1U;
  config.minExcitation = 150U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(2 * TOLERANCE,
                            published((3000 * (int32_t)EXCITATION_DIVIDER_NUM) /
                                      (int32_t)EXCITATION_DIVIDER_DEN),
                            signal);
  config.gainNum = EXCITATION_DIVIDER_NUM;
  config.gainDen = EXCITATION_DIVIDER_DEN;
  config.minExcitation = 300U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(3000), signal);

  config = layout(4U, 0U, 1U);
  config.countsPerUnit = ADJUSTOMETER_COUNTS_PER_UNIT / 3U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, &across));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(1000), signal);
  TEST_ASSERT_INT32_WITHIN(TOLERANCE, wave.across / 3, across);

  /* Turned a quarter, the axis reads what was across as position and the
   * position as minus across. */
  config = layout(4U, 0U, 1U);
  config.axisDegrees = ADJUSTOMETER_DETECTION_AXIS_DEG + 90U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, &across));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(wave.across), signal);
  TEST_ASSERT_INT32_WITHIN(TOLERANCE, -3000, across);
}

/* The bend keeps both ends of the stroke and moves the positions between
 * them: n (1 + q) / (1 + q n) of the stroke. */
static void test_axis_bend_keeps_the_ends_of_the_stroke(void) {
  adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  config.shapeOrigin = -481;
  config.shapeSpan = 944U;
  config.shapePermille = -281;
  const double unit = ADJUSTOMETER_COUNTS_PER_UNIT;
  const double origin = -0.481 * unit;
  const double span = 0.944 * unit;
  static const double parts[] = {-0.1, 0.0, 0.25, 0.45, 0.675, 1.0, 1.1};
  for (size_t i = 0U; i < (sizeof(parts) / sizeof(parts[0])); ++i) {
    const double n = parts[i];
    const double bent = (n * (1.0 - 0.281)) / (1.0 - (0.281 * n));
    const adj_test_wave_t wave =
        adj_test_wave_raw((int32_t)(origin + (span * n)));
    uint32_t signal = 0U;
    int32_t across = 0;
    TEST_ASSERT_EQUAL_INT(HAL_OK,
                          measure(&config, &wave, 0U, &signal, &across));
    TEST_ASSERT_UINT32_WITHIN(
        TOLERANCE, published((int32_t)(origin + (span * bent))), signal);
    /* The component across the axis is not bent. */
    TEST_ASSERT_INT32_WITHIN(TOLERANCE, wave.across, across);
  }
  /* 45 % of the ratio stroke reads 37 %, as the holding current showed. */
  const adj_test_wave_t mid =
      adj_test_wave_raw((int32_t)(origin + (span * 0.45)));
  uint32_t signal = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &mid, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(
      TOLERANCE, published((int32_t)(origin + (span * 0.37039))), signal);
  /* A positive bend lifts the middle instead. */
  config.shapePermille = 400;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &mid, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(
      TOLERANCE, published((int32_t)(origin + (span * (0.45 * 1.4 / 1.18)))),
      signal);
}

/* Far outside the stroke a strong bend has a pole; the result is refused
 * before it, and so is a position beyond the published range. */
static void test_axis_bend_is_bounded(void) {
  adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  config.shapeOrigin = -100;
  config.shapeSpan = 100U;
  config.shapePermille = -900;
  uint32_t signal = 4242U;
  /* part 1.0 leaves a divisor of 0.1; part 1.06 of 0.046. */
  adj_test_wave_t wave = adj_test_wave_raw(0);
  wave.across = 0;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(0), signal);
  signal = 4242U;
  wave = adj_test_wave_raw((int32_t)(0.006 * ADJUSTOMETER_COUNTS_PER_UNIT));
  wave.across = 0;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_EQUAL_UINT32(4242U, signal);
  /* A bend that stretches the far end beyond the published range. */
  config = layout(4U, 0U, 1U);
  config.countsPerUnit = 32000U;
  config.shapeOrigin = -800;
  config.shapeSpan = 100U;
  config.shapePermille = 900;
  wave = adj_test_wave_raw((int32_t)(0.85 * ADJUSTOMETER_COUNTS_PER_UNIT));
  wave.across = 0;
  wave.endMean = 1500U;
  wave.commonMean = 1500U;
  /* part 16.5: -0.8 + 0.1 * 16.5 * 1.9 / 15.85 = -0.602, inside. */
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  config.shapeOrigin = 0;
  config.shapeSpan = 1000U;
  config.shapePermille = -900;
  /* part 0.85: 0.85 * 0.1 / 0.235 = 0.362, inside; countsPerUnit keeps it. */
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  config.shapePermille = 900;
  config.shapeSpan = 400U;
  /* part 2.125: 0.4 * 2.125 * 1.9 / 2.9125 = 0.5545 -> 17745 counts, inside. */
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(2 * TOLERANCE, published(17745), signal);
  /* Near the pole the bend stretches the position past the published range:
   * part 1.0 gives 0.8 of a unit, part 1.055 gives 1.67. */
  config.shapeOrigin = 0;
  config.shapeSpan = 800U;
  config.shapePermille = -900;
  wave = adj_test_wave_raw((int32_t)(0.80 * ADJUSTOMETER_COUNTS_PER_UNIT));
  wave.across = 0;
  wave.endMean = 1500U;
  wave.commonMean = 1500U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(60U, published(25600), signal);
  wave.position = (int32_t)(0.844 * ADJUSTOMETER_COUNTS_PER_UNIT);
  signal = 4242U;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_EQUAL_UINT32(4242U, signal);
  config.shapeOrigin = 800;
  config.shapeSpan = 10U;
  config.shapePermille = -900;
  /* part 5 would need a divisor of -3.5. */
  signal = 4242U;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_EQUAL_UINT32(4242U, signal);
}

/* One cycle summed against a reference that began at another instant of
 * the excitation period, as after a restart of the scan. */
static void collectRestarted(const adj_test_wave_t *wave, uint32_t offset,
                             adjustometer_ratio_sums_t *cycle) {
  const adjustometer_ratio_config_t *const config = &ratio.config;
  (void)memset(cycle, 0, sizeof(*cycle));
  for (uint32_t start = 0U; start < CYCLE; start += BLOCK) {
    adj_test_scan_fill(samples, BLOCK, config->pinCount, config->excitationPos,
                       config->sensePos, PERIOD_FRAMES, offset + start, wave);
    adjustometer_ratio_sums_t sums;
    TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_accumulate(
                                      &ratio, samples, BLOCK, start, &sums));
    adjustometer_ratio_add(cycle, &sums);
  }
}

/* Cycles of two scans do not share a reference phase. Aligned to their own
 * excitation they add up: the same position stays, two positions average. */
static void test_aligned_cycles_add_up_across_scans(void) {
  const adjustometer_ratio_config_t config = layout(2U, 0U, 1U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &config));
  const adj_test_wave_t wave = adj_test_wave_raw(2600);
  adjustometer_ratio_sums_t first;
  adjustometer_ratio_sums_t second;
  collectRestarted(&wave, 0U, &first);
  adj_test_scan_shift(0.41);
  collectRestarted(&wave, 97U, &second);

  /* As summed, the second cycle has turned against the first: the phasors
   * cancel in part and the excitation seems weaker than it is. */
  adjustometer_ratio_sums_t window = first;
  adjustometer_ratio_add(&window, &second);
  uint32_t signal = 0U;
  adjustometer_ratio_detail_t detail = {0, 0U};
  const hal_status_t unaligned =
      adjustometer_ratio_signal(&ratio, &window, &signal, &detail);
  TEST_ASSERT_TRUE((unaligned != HAL_OK) ||
                   (detail.excitation < (wave.endAmplitude - 50U)));

  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_align(&ratio, &first));
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_align(&ratio, &second));
  TEST_ASSERT_EQUAL_INT64(0, first.excitationSin);
  TEST_ASSERT_TRUE(first.excitationCos > 0);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_signal(&ratio, &first, &signal, &detail));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(2600), signal);
  TEST_ASSERT_INT32_WITHIN(TOLERANCE, wave.across, detail.across);
  TEST_ASSERT_UINT16_WITHIN(2U, wave.endAmplitude, detail.excitation);
  window = first;
  adjustometer_ratio_add(&window, &second);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_signal(&ratio, &window, &signal, &detail));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(2600), signal);
  TEST_ASSERT_UINT16_WITHIN(2U, wave.endAmplitude, detail.excitation);

  const adj_test_wave_t other = adj_test_wave_raw(-1400);
  adj_test_scan_shift(0.23);
  collectRestarted(&other, 211U, &second);
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_align(&ratio, &second));
  window = first;
  adjustometer_ratio_add(&window, &second);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_signal(&ratio, &window, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(600), signal);
  adj_test_scan_restart();
}

/* The alignment needs whole cycles and an excitation; a refused call leaves
 * the sums as they were. */
static void test_alignment_is_validated(void) {
  const adjustometer_ratio_config_t config = layout(2U, 0U, 1U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &config));
  const adj_test_wave_t wave = adj_test_wave_raw(500);
  adjustometer_ratio_sums_t cycle;
  collect(&wave, 0U, 2U, &cycle);
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_align(NULL, &cycle));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_align(&ratio, NULL));

  adjustometer_ratio_sums_t part;
  collect(&wave, 0U, 1U, &part);
  const adjustometer_ratio_sums_t partBefore = part;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_align(&ratio, &part));
  TEST_ASSERT_EQUAL_MEMORY(&partBefore, &part, sizeof(part));
  part.frames = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_align(&ratio, &part));

  adjustometer_ratio_sums_t silent = cycle;
  silent.excitationCos = 0;
  silent.excitationSin = 0;
  const adjustometer_ratio_sums_t silentBefore = silent;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, adjustometer_ratio_align(&ratio, &silent));
  TEST_ASSERT_EQUAL_MEMORY(&silentBefore, &silent, sizeof(silent));
}

/* Whole cycles reject the means and the folded harmonics; anything else is
 * refused instead of giving a value that depends on the start phase. */
static void test_signal_needs_whole_cycles(void) {
  const adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &config));
  const adj_test_wave_t wave = adj_test_wave_raw(1000);
  adjustometer_ratio_sums_t window;
  uint32_t signal = 777U;
  collect(&wave, 0U, 1U, &window);
  TEST_ASSERT_EQUAL_INT(
      HAL_EINVAL, adjustometer_ratio_signal(&ratio, &window, &signal, NULL));
  collect(&wave, 0U, 3U, &window);
  TEST_ASSERT_EQUAL_INT(
      HAL_EINVAL, adjustometer_ratio_signal(&ratio, &window, &signal, NULL));
  TEST_ASSERT_EQUAL_UINT32(777U, signal);
  collect(&wave, 0U, 4U, &window);
  TEST_ASSERT_EQUAL_UINT32(4U * BLOCK, window.frames);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_signal(&ratio, &window, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(TOLERANCE, published(1000), signal);
  window.frames = 4096U + CYCLE;
  TEST_ASSERT_EQUAL_INT(
      HAL_EINVAL, adjustometer_ratio_signal(&ratio, &window, &signal, NULL));
  window.frames = 0U;
  TEST_ASSERT_EQUAL_INT(
      HAL_EINVAL, adjustometer_ratio_signal(&ratio, &window, &signal, NULL));
}

/* What two connected, driven coils cannot give is an error, and an error
 * leaves the outputs alone. */
static void test_implausible_inputs_are_rejected(void) {
  const adjustometer_ratio_config_t config = layout(4U, 0U, 1U);
  uint32_t signal = 4242U;
  int32_t across = 4343;
  /* Stopped or weak excitation. */
  adj_test_wave_t wave = adj_test_wave_raw(0);
  wave.endAmplitude = 290U;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, &across));
  wave.endAmplitude = 310U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  /* A broken winding lets the end swing over the whole supply. */
  signal = 4242U;
  wave.endAmplitude = 910U;
  wave.endMean = 2000U;
  wave.commonMean = 2000U;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, &across));
  wave.endAmplitude = 890U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  /* A broken common wire leaves that pin at its bias. */
  signal = 4242U;
  wave = adj_test_wave_raw(0);
  wave.commonMean = (uint16_t)(wave.endMean + 410U);
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, &across));
  wave.commonMean = (uint16_t)(wave.endMean - 410U);
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, &across));
  wave.commonMean = (uint16_t)(wave.endMean + 390U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  /* The common point follows one end fully: a shorted or open coil. */
  signal = 4242U;
  wave = adj_test_wave_raw((int32_t)ADJUSTOMETER_COUNTS_PER_UNIT * 92 / 100);
  wave.across = 0;
  wave.endMean = 1500U;
  wave.commonMean = 1500U;
  TEST_ASSERT_EQUAL_INT(HAL_EIO, measure(&config, &wave, 0U, &signal, &across));
  TEST_ASSERT_EQUAL_UINT32(4242U, signal);
  TEST_ASSERT_EQUAL_INT32(4343, across);
  wave.position = (int32_t)ADJUSTOMETER_COUNTS_PER_UNIT * 88 / 100;
  TEST_ASSERT_EQUAL_INT(HAL_OK, measure(&config, &wave, 0U, &signal, NULL));
  TEST_ASSERT_UINT32_WITHIN(2 * TOLERANCE, published(wave.position), signal);
}

static void test_arguments_are_validated(void) {
  const adjustometer_ratio_config_t good = layout(4U, 0U, 1U);
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_prepare(NULL, &good));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_prepare(&ratio, NULL));
  adjustometer_ratio_config_t config = good;
  config.pinCount = 1U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.pinCount = 9U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.sensePos = 4U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.excitationPos = 4U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.sensePos = config.excitationPos;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.cycleFrames = 3U;
  config.periodsPerCycle = 1U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.cycleFrames = ADJUSTOMETER_RATIO_MAX_CYCLE + 1U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.periodsPerCycle = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.periodsPerCycle = CYCLE / 2U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.gainNum = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.gainDen = 101U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.gainNum = 101U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.axisDegrees = 360U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.countsPerUnit = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.countsPerUnit = (uint16_t)ADJUSTOMETER_RATIO_CENTER;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.shapeSpan = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.shapePermille = 901;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.shapePermille = -901;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  config = good;
  config.minExcitation = (uint16_t)(config.maxExcitation + 1U);
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_prepare(&ratio, &config));
  /* The limits themselves are accepted. */
  config = good;
  config.pinCount = 8U;
  config.sensePos = 7U;
  config.cycleFrames = ADJUSTOMETER_RATIO_MAX_CYCLE;
  config.periodsPerCycle = (ADJUSTOMETER_RATIO_MAX_CYCLE / 2U) - 1U;
  config.gainNum = 100U;
  config.gainDen = 100U;
  config.axisDegrees = 359U;
  config.countsPerUnit = (uint16_t)(ADJUSTOMETER_RATIO_CENTER - 1U);
  config.shapeSpan = 1U;
  config.shapePermille = -900;
  config.minExcitation = config.maxExcitation;
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &config));

  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &good));
  const adj_test_wave_t wave = adj_test_wave_raw(0);
  adj_test_scan_fill(samples, BLOCK, 4U, 0U, 1U, PERIOD_FRAMES, 0U, &wave);
  adjustometer_ratio_sums_t sums;
  (void)memset(&sums, 0x5A, sizeof(sums));
  const adjustometer_ratio_sums_t untouched = sums;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_accumulate(
                                        NULL, samples, BLOCK, 0U, &sums));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_accumulate(
                                        &ratio, NULL, BLOCK, 0U, &sums));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_accumulate(
                                        &ratio, samples, BLOCK, 0U, NULL));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_accumulate(
                                        &ratio, samples, 0U, 0U, &sums));
  TEST_ASSERT_EQUAL_INT(
      HAL_EINVAL, adjustometer_ratio_accumulate(
                      &ratio, samples, ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES + 1U,
                      0U, &sums));
  samples[(40U * 4U) + 1U] = 4096U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_accumulate(
                                        &ratio, samples, BLOCK, 0U, &sums));
  samples[(40U * 4U) + 1U] = 1000U;
  samples[40U * 4U] = 4096U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, adjustometer_ratio_accumulate(
                                        &ratio, samples, BLOCK, 0U, &sums));
  TEST_ASSERT_EQUAL_MEMORY(&untouched, &sums, sizeof(sums));
  samples[40U * 4U] = 4095U;
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_accumulate(&ratio, samples, BLOCK, 0U, &sums));

  uint32_t signal = 0U;
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_signal(NULL, &sums, &signal, NULL));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_signal(&ratio, NULL, &signal, NULL));
  TEST_ASSERT_EQUAL_INT(HAL_EINVAL,
                        adjustometer_ratio_signal(&ratio, &sums, NULL, NULL));
  /* NULL sums leave the total alone. */
  adjustometer_ratio_sums_t total = sums;
  adjustometer_ratio_add(&total, NULL);
  adjustometer_ratio_add(NULL, &sums);
  TEST_ASSERT_EQUAL_MEMORY(&sums, &total, sizeof(sums));
}

/* Full-scale samples over the longest block and the longest window stay
 * inside the sums. */
static void test_full_scale_does_not_overflow(void) {
  adjustometer_ratio_config_t config = layout(2U, 0U, 1U);
  config.cycleFrames = 4U;
  config.periodsPerCycle = 1U;
  config.maxExcitation = 65535U;
  config.minExcitation = 0U;
  config.maxMeanMismatch = 65535U;
  TEST_ASSERT_EQUAL_INT(HAL_OK, adjustometer_ratio_prepare(&ratio, &config));
  static uint16_t full[ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES * 2U];
  /* The largest sum: full scale wherever the reference is positive. */
  for (uint32_t frame = 0U; frame < ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES;
       ++frame) {
    full[2U * frame] = ((frame % 4U) == 0U) ? 4095U : 0U;
    full[(2U * frame) + 1U] = ((frame % 4U) == 1U) ? 4095U : 0U;
  }
  adjustometer_ratio_sums_t sums;
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, adjustometer_ratio_accumulate(&ratio, full,
                                            ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES,
                                            0U, &sums));
  /* 64 of the 255 frames sit on the cosine peak, 64 on the sine peak. */
  TEST_ASSERT_EQUAL_INT64(64LL * 4095LL * 2048LL, sums.excitationCos);
  TEST_ASSERT_EQUAL_INT64(64LL * 4095LL * 2048LL, sums.senseSin);
  TEST_ASSERT_EQUAL_UINT32(64U * 4095U, sums.excitationSum);
  adjustometer_ratio_sums_t total;
  (void)memset(&total, 0, sizeof(total));
  for (uint32_t i = 0U; i < 16U; ++i) {
    adjustometer_ratio_add(&total, &sums);
  }
  TEST_ASSERT_EQUAL_INT64(16LL * 64LL * 4095LL * 2048LL, total.excitationCos);
  TEST_ASSERT_EQUAL_UINT32(16U * ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES,
                           total.frames);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_position_follows_the_ratio_along_the_axis);
  RUN_TEST(test_start_phase_does_not_matter);
  RUN_TEST(test_blocks_share_one_time_axis);
  RUN_TEST(test_conversion_order_is_compensated);
  RUN_TEST(test_gain_scale_and_axis);
  RUN_TEST(test_axis_bend_keeps_the_ends_of_the_stroke);
  RUN_TEST(test_axis_bend_is_bounded);
  RUN_TEST(test_aligned_cycles_add_up_across_scans);
  RUN_TEST(test_alignment_is_validated);
  RUN_TEST(test_signal_needs_whole_cycles);
  RUN_TEST(test_implausible_inputs_are_rejected);
  RUN_TEST(test_arguments_are_validated);
  RUN_TEST(test_full_scale_does_not_overflow);
  return UNITY_END();
}
