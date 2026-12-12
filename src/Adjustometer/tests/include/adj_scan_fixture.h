#pragma once
#include "sensors.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Scan layout of sensors.c: the two coil nodes. */
#define ADJ_TEST_SCAN_PINS 2U
/* Blocks in the raw value: the newer half of the window. */
#define ADJ_TEST_RAW_BLOCKS (ADJUSTOMETER_WINDOW_BLOCKS / 2U)
#define ADJ_TEST_BLOCK_FRAMES                                                  \
  ((ADJUSTOMETER_PWM_FILTER_US * 1000U) /                                      \
   (ADJUSTOMETER_WINDOW_BLOCKS * ADJUSTOMETER_SCAN_CONVERSION_NS *             \
    ADJ_TEST_SCAN_PINS))

/** Coil waveform of one scan block. Positions are the ratio along and across
 * the detection axis in published counts, before the axis is bent; levels
 * are ADC codes at the coil end. */
typedef struct {
  int32_t position;      /**< Along the axis. */
  int32_t across;        /**< Across the axis. */
  uint16_t endAmplitude; /**< Fundamental of the driven end. */
  uint16_t endMean;      /**< Mean of the driven end. */
  uint16_t commonMean;   /**< Mean of the common point. */
} adj_test_wave_t;

/** The waveform of a healthy sensor with the ratio @p along the axis. */
adj_test_wave_t adj_test_wave_raw(int32_t along);
/** The waveform that the firmware publishes as @p position. */
adj_test_wave_t adj_test_wave(int32_t position);
/** The bend of the firmware's position axis and its inverse, in counts. */
double adj_test_shape(double along);
double adj_test_unshape(double position);

/**
 * Fill one block. The driven end carries its fundamental and a third
 * harmonic, the common point the same shape scaled by the complex ratio that
 * gives @p wave, each taken at its own conversion instant.
 * @param periodFrames Excitation period in scan frames.
 * @param firstFrame Number of the first frame on the common time axis.
 */
void adj_test_scan_fill(uint16_t *samples, uint32_t frames, uint8_t pins,
                        uint8_t excitationPos, uint8_t sensePos,
                        double periodFrames, uint32_t firstFrame,
                        const adj_test_wave_t *wave);

/** Excitation period the firmware set up, in scan frames. */
double adj_test_period_frames(void);

/** Restart the common time axis of the completed blocks. */
void adj_test_scan_restart(void);
/** Move the common time axis by a part of a frame and whole frames, as a
 * scan started at another instant of the excitation period does. */
void adj_test_scan_shift(double frames);
/** Hand the running scan the next block and advance the clock by its length.
 */
void adj_test_scan_complete(int32_t position);
void adj_test_scan_complete_wave(const adj_test_wave_t *wave);
/** Let the scan finish one block that the firmware never takes. */
void adj_test_scan_skip(void);
/** Hand the running scan one block of a stopped excitation. */
void adj_test_scan_complete_flat(void);
void adj_test_set_micros(uint32_t us);
void adj_test_advance_micros(uint32_t us);

/** One excitation output as the PWM driver was left by initSensors(). */
typedef struct {
  uint8_t pin;
  uint32_t frequencyHz;
  int duty;
  bool inverted;
  bool running;
} adj_test_pwm_t;
/** Read both excitation outputs: [0] is output A, [1] is output B. */
void adj_test_excitation(adj_test_pwm_t out[2]);

/** Complete and process one full averaging window. */
static inline void adj_test_scan_window(int32_t position) {
  for (uint32_t i = 0U; i < ADJUSTOMETER_WINDOW_BLOCKS; ++i) {
    adj_test_scan_complete(position);
    updateAdjustometerMeasurement();
  }
}

#ifdef __cplusplus
}
#endif
