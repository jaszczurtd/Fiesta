#include "include/adj_scan_fixture.h"
#include "hal/impl/.mock/hal_mock.h"
#include "utils/unity.h"
#include <cmath>

static const double kPi = 3.14159265358979323846;
static uint32_t nextFrame;
static double frameShift;

static const double kOrigin = ADJUSTOMETER_AXIS_ORIGIN_PERMILLE / 1000.0;
static const double kSpan = ADJUSTOMETER_AXIS_SPAN_PERMILLE / 1000.0;
static const double kBend = ADJUSTOMETER_AXIS_BEND_PERMILLE / 1000.0;

extern "C" double adj_test_shape(double along) {
  const double part = (along / ADJUSTOMETER_COUNTS_PER_UNIT - kOrigin) / kSpan;
  const double shaped = part * (1.0 + kBend) / (1.0 + kBend * part);
  return (kOrigin + kSpan * shaped) * ADJUSTOMETER_COUNTS_PER_UNIT;
}

extern "C" double adj_test_unshape(double position) {
  const double shaped =
      (position / ADJUSTOMETER_COUNTS_PER_UNIT - kOrigin) / kSpan;
  const double part = shaped / ((1.0 + kBend) - kBend * shaped);
  return (kOrigin + kSpan * part) * ADJUSTOMETER_COUNTS_PER_UNIT;
}

extern "C" adj_test_wave_t adj_test_wave(int32_t position) {
  return adj_test_wave_raw((int32_t)std::lround(adj_test_unshape(position)));
}

extern "C" adj_test_wave_t adj_test_wave_raw(int32_t position) {
  adj_test_wave_t wave;
  wave.position = position;
  wave.across = -400;
  // The bench pump at rest (R16/R18 47k): amplitude and means of the coil end
  // and of the common point.
  wave.endAmplitude = 834U;
  wave.endMean = 1129U;
  wave.commonMean = 1111U;
  return wave;
}

extern "C" void adj_test_scan_fill(uint16_t *samples, uint32_t frames,
                                   uint8_t pins, uint8_t excitationPos,
                                   uint8_t sensePos, double periodFrames,
                                   uint32_t firstFrame,
                                   const adj_test_wave_t *wave) {
  const double axis = kPi * ADJUSTOMETER_DETECTION_AXIS_DEG / 180.0;
  const double along = (double)wave->position / ADJUSTOMETER_COUNTS_PER_UNIT;
  const double across = (double)wave->across / ADJUSTOMETER_COUNTS_PER_UNIT;
  /* ratio = (along + j across) * exp(j axis) */
  const double real = along * std::cos(axis) - across * std::sin(axis);
  const double imaginary = along * std::sin(axis) + across * std::cos(axis);
  const double omega = 2.0 * kPi / periodFrames;
  const double delay = ((double)sensePos - (double)excitationPos) / pins;
  for (uint32_t frame = 0U; frame < frames; ++frame) {
    const double t = (double)(firstFrame + frame) + frameShift;
    const double tc = t + delay;
    /* Monitored end behind the divider of the board. */
    const double end = wave->endMean +
                       wave->endAmplitude * std::cos(omega * t) +
                       150.0 * std::cos(3.0 * omega * t + 0.7);
    const double common =
        wave->commonMean +
        wave->endAmplitude *
            (real * std::cos(omega * tc) - imaginary * std::sin(omega * tc)) +
        60.0 * std::cos(3.0 * omega * tc + 1.9);
    for (uint8_t pin = 0U; pin < pins; ++pin) {
      samples[frame * pins + pin] = 2000U;
    }
    samples[frame * pins + excitationPos] = (uint16_t)std::lround(
        end * EXCITATION_DIVIDER_DEN / EXCITATION_DIVIDER_NUM);
    samples[frame * pins + sensePos] = (uint16_t)std::lround(common);
  }
}

extern "C" double adj_test_period_frames(void) {
  TEST_ASSERT_NOT_NULL(excitationA);
  const uint32_t clockHz =
      hal_pwm_freq_source_clock_hz(JH_HW_NODE_EXCITATION_A_PIN_OUT);
  const double frameCounts =
      (double)clockHz * (ADJUSTOMETER_SCAN_CONVERSION_NS * ADJ_TEST_SCAN_PINS) /
      1e9;
  return 2.0 * hal_mock_pwm_freq_get_value(excitationA) / frameCounts;
}

static void complete(const uint16_t *samples) {
  hal_mock_advance_micros(ADJ_TEST_BLOCK_FRAMES *
                          ADJUSTOMETER_SCAN_CONVERSION_NS * ADJ_TEST_SCAN_PINS /
                          1000U);
  TEST_ASSERT_EQUAL(HAL_OK,
                    hal_mock_adc_scan_complete(samples, ADJ_TEST_BLOCK_FRAMES));
  nextFrame += ADJ_TEST_BLOCK_FRAMES;
}

extern "C" void adj_test_scan_restart(void) {
  nextFrame = 0U;
  frameShift = 0.0;
}
extern "C" void adj_test_scan_shift(double frames) { frameShift += frames; }

extern "C" void adj_test_scan_complete_wave(const adj_test_wave_t *wave) {
  static uint16_t samples[ADJ_TEST_BLOCK_FRAMES * ADJ_TEST_SCAN_PINS];
  adj_test_scan_fill(samples, ADJ_TEST_BLOCK_FRAMES, ADJ_TEST_SCAN_PINS, 0U, 1U,
                     adj_test_period_frames(), nextFrame, wave);
  complete(samples);
}

extern "C" void adj_test_scan_complete(int32_t position) {
  const adj_test_wave_t wave = adj_test_wave(position);
  adj_test_scan_complete_wave(&wave);
}

extern "C" void adj_test_scan_skip(void) {
  /* The scan finishes a block that nobody takes; the next one replaces it.
   * Its content must not reach the result. */
  static uint16_t samples[ADJ_TEST_BLOCK_FRAMES * ADJ_TEST_SCAN_PINS];
  for (uint32_t i = 0U; i < ADJ_TEST_BLOCK_FRAMES * ADJ_TEST_SCAN_PINS; ++i) {
    samples[i] = 3000U;
  }
  complete(samples);
}

extern "C" void adj_test_scan_complete_flat(void) {
  static uint16_t samples[ADJ_TEST_BLOCK_FRAMES * ADJ_TEST_SCAN_PINS];
  for (uint32_t i = 0U; i < ADJ_TEST_BLOCK_FRAMES * ADJ_TEST_SCAN_PINS; ++i) {
    samples[i] = 2000U;
  }
  complete(samples);
}

extern "C" void adj_test_set_micros(uint32_t us) { hal_mock_set_micros(us); }
extern "C" void adj_test_advance_micros(uint32_t us) {
  hal_mock_advance_micros(us);
}

extern "C" void adj_test_excitation(adj_test_pwm_t out[2]) {
  const hal_pwm_freq_channel_t channels[2] = {excitationA, excitationB};
  for (int i = 0; i < 2; ++i) {
    TEST_ASSERT_NOT_NULL(channels[i]);
    out[i].pin = hal_mock_pwm_freq_get_pin(channels[i]);
    out[i].frequencyHz = hal_mock_pwm_freq_get_frequency(channels[i]);
    out[i].duty = hal_mock_pwm_freq_get_value(channels[i]);
    out[i].running = hal_mock_pwm_freq_is_running(channels[i]);
    TEST_ASSERT_EQUAL(HAL_OK,
                      hal_pwm_freq_get_inverted(channels[i], &out[i].inverted));
  }
}
