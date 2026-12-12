#pragma once

#include <hal/core/hal_status.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file adjustometer_ratio.h
 * @brief Position of the short-circuit ring sensor from ADC scan frames.
 *
 * The two coil ends are driven in antiphase. One scanned pin carries the
 * voltage of one driven end, another the common point of the coils. The
 * estimator detects both at the excitation frequency and divides the
 * common-point phasor by the phasor of the driven end. The ring moves this
 * complex ratio along a line; the published value is its projection on that
 * line, so a component across it (loss in the windings, mismatch of the two
 * drivers) does not move the position.
 *
 * The ratio is not proportional to the ring travel. With n the part of the
 * stroke along the axis (0 at shapeOrigin, 1 at shapeOrigin + shapeSpan) and
 * q = shapePermille / 1000 the published position follows
 *
 *   n * (1 + q) / (1 + q * n),
 *
 * which keeps both ends of the stroke and bends the axis between them. It is
 * the same family as the step from this ratio to the ratio of the two coil
 * impedances; a negative q compresses the lower part.
 *
 * The excitation period is not a whole number of frames. After `cycleFrames`
 * frames the sampling instants have visited that many evenly spaced places of
 * the period and the reference repeats. Sums of whole cycles therefore reject
 * the mean of the inputs and the harmonics that a shorter stretch would fold
 * onto the excitation frequency. Aligned to their own excitation phase, such
 * sums also add up across a restart of the scan.
 */

/** @brief Published value at a zero detected ratio; full scale is twice it. */
#define ADJUSTOMETER_RATIO_CENTER 32768U
/** @brief Longest reference cycle [frames]. */
#define ADJUSTOMETER_RATIO_MAX_CYCLE 512U
/** @brief Longest block one accumulate call takes [frames]. */
#define ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES 255U

/** @brief Frame layout, reference and plausibility limits. Amplitudes and
 * means are raw ADC codes referred to the coil end. */
typedef struct {
  uint8_t pinCount;         /**< Samples per frame, 2..8. */
  uint8_t excitationPos;    /**< Frame position of the monitored coil end. */
  uint8_t sensePos;         /**< Frame position of the common point. */
  uint16_t cycleFrames;     /**< Frames after which the reference repeats,
                               4..ADJUSTOMETER_RATIO_MAX_CYCLE. */
  uint16_t periodsPerCycle; /**< Excitation periods in one cycle,
                               1..cycleFrames/2 - 1. */
  uint16_t gainNum;         /**< Monitored end divider: true = adc * num/den,
                               each 1..100. */
  uint16_t gainDen;
  uint16_t axisDegrees;     /**< Direction in which the ring moves the ratio,
                               0..359. */
  uint16_t countsPerUnit;   /**< Published counts per unit of the detected
                               ratio, 1..32767. */
  int16_t shapeOrigin;      /**< Ratio along the axis at the start of the
                               stroke, in 1/1000. */
  uint16_t shapeSpan;       /**< Length of the stroke along the axis, in
                               1/1000, at least 1. */
  int16_t shapePermille;    /**< Bend of the position axis, -900..900; 0 keeps
                               it straight. */
  uint16_t minExcitation;   /**< Least amplitude of the coil end. */
  uint16_t maxExcitation;   /**< Largest amplitude of the coil end. */
  uint16_t maxMeanMismatch; /**< Largest |end mean - common mean|. */
} adjustometer_ratio_config_t;

/** @brief Reference prepared from a configuration. */
typedef struct {
  adjustometer_ratio_config_t config;
  float axisCos; /**< Detection axis with the converter delay folded in. */
  float axisSin;
  int16_t cosine[ADJUSTOMETER_RATIO_MAX_CYCLE]; /**< Q11. */
  int16_t sine[ADJUSTOMETER_RATIO_MAX_CYCLE];   /**< Q11. */
} adjustometer_ratio_t;

/** @brief Sums of one or more blocks; add them to widen the window. */
typedef struct {
  int64_t excitationCos; /**< Monitored end times the reference. */
  int64_t excitationSin;
  int64_t senseCos; /**< Common point times the reference. */
  int64_t senseSin;
  uint32_t excitationSum; /**< Sum of monitored-end samples. */
  uint32_t senseSum;      /**< Sum of common-point samples. */
  uint32_t frames;        /**< Frames summed. */
} adjustometer_ratio_sums_t;

/** @brief Diagnostic values of one result. */
typedef struct {
  int32_t across;      /**< Ratio across the axis, in position counts. */
  uint16_t excitation; /**< Amplitude of the coil end, ADC codes. */
} adjustometer_ratio_detail_t;

/**
 * @brief Build the reference for @p config.
 * @param self Non-NULL destination; unchanged on error.
 * @param config Non-NULL layout; positions distinct and below pinCount.
 * @return HAL_OK or HAL_EINVAL.
 */
hal_status_t
adjustometer_ratio_prepare(adjustometer_ratio_t *self,
                           const adjustometer_ratio_config_t *config);

/**
 * @brief Sum one block of frame-major samples.
 * @param self Non-NULL prepared reference.
 * @param samples Non-NULL block, frames * pinCount samples below 4096.
 * @param frames Frames in the block, 1..ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES.
 * @param startFrame Number of the first frame, counted without gaps from any
 * origin shared by the blocks of one window.
 * @param sums Non-NULL destination, overwritten; unchanged on error.
 * @return HAL_OK or HAL_EINVAL.
 */
hal_status_t adjustometer_ratio_accumulate(const adjustometer_ratio_t *self,
                                           const uint16_t *samples,
                                           uint32_t frames, uint32_t startFrame,
                                           adjustometer_ratio_sums_t *sums);

/**
 * @brief Refer the sums of whole cycles to their own excitation phase.
 *
 * The reference of a scan has an arbitrary phase against the excitation, and
 * a restarted scan has another one. After this step the driven end is real,
 * so blocks of different scans add up into one window.
 * @param self Non-NULL prepared reference.
 * @param sums Non-NULL sums of a whole number of cycles; unchanged on error.
 * @return HAL_OK, HAL_EINVAL, or HAL_EIO without any excitation.
 */
hal_status_t adjustometer_ratio_align(const adjustometer_ratio_t *self,
                                      adjustometer_ratio_sums_t *sums);

/** @brief Add @p part to @p total; both non-NULL. */
void adjustometer_ratio_add(adjustometer_ratio_sums_t *total,
                            const adjustometer_ratio_sums_t *part);

/**
 * @brief Turn the sums of whole cycles into the published value.
 * @param self Non-NULL prepared reference.
 * @param sums Non-NULL sums of a whole number of cycles, at most 4096 frames.
 * @param signal Non-NULL destination: CENTER minus the shaped ratio along the
 * axis times countsPerUnit, in 1..2*CENTER-1; unchanged on error.
 * @param detail Destination for the diagnostic values, or NULL; unchanged on
 * error.
 * @return HAL_OK, HAL_EINVAL, or HAL_EIO when the excitation is missing or too
 * large, the common-point mean disagrees with the driven end, or the ratio
 * lies outside what two connected coils can give.
 */
hal_status_t adjustometer_ratio_signal(const adjustometer_ratio_t *self,
                                       const adjustometer_ratio_sums_t *sums,
                                       uint32_t *signal,
                                       adjustometer_ratio_detail_t *detail);

#ifdef __cplusplus
}
#endif
