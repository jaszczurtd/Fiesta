#include "adjustometer_ratio.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#define RATIO_MAX_PINS 8U
#define RATIO_MAX_GAIN 100U
#define RATIO_MAX_FRAMES 4096U
#define RATIO_MAX_SAMPLE 4095U
#define RATIO_REFERENCE_ONE 2048.0f
#define RATIO_TWO_PI 6.28318530717958647692f
/* Two connected coils keep the ratio well inside this magnitude; an open or
 * shorted winding puts it at one. */
#define RATIO_LIMIT_SQUARED 0.81f
#define RATIO_FULL_TURN_DEGREES 360U
#define RATIO_MAX_SHAPE 900
#define RATIO_SHAPE_ONE 1000.0f
/* The bend divides by 1 + q n; outside the stroke it must stay away from
 * zero. */
#define RATIO_SHAPE_MIN_DIVISOR 0.05f

static bool ratioConfigValid(const adjustometer_ratio_config_t *config) {
  return (config != NULL) && (config->pinCount >= 2U) &&
         (config->pinCount <= RATIO_MAX_PINS) &&
         (config->excitationPos < config->pinCount) &&
         (config->sensePos < config->pinCount) &&
         (config->excitationPos != config->sensePos) &&
         (config->cycleFrames >= 4U) &&
         (config->cycleFrames <= ADJUSTOMETER_RATIO_MAX_CYCLE) &&
         (config->periodsPerCycle >= 1U) &&
         ((2U * (uint32_t)config->periodsPerCycle) < config->cycleFrames) &&
         (config->gainNum >= 1U) && (config->gainNum <= RATIO_MAX_GAIN) &&
         (config->gainDen >= 1U) && (config->gainDen <= RATIO_MAX_GAIN) &&
         (config->axisDegrees < RATIO_FULL_TURN_DEGREES) &&
         (config->countsPerUnit >= 1U) &&
         (config->countsPerUnit < ADJUSTOMETER_RATIO_CENTER) &&
         (config->shapeSpan >= 1U) &&
         (config->shapePermille >= -RATIO_MAX_SHAPE) &&
         (config->shapePermille <= RATIO_MAX_SHAPE) &&
         (config->minExcitation <= config->maxExcitation);
}

hal_status_t
adjustometer_ratio_prepare(adjustometer_ratio_t *self,
                           const adjustometer_ratio_config_t *config) {
  if ((self == NULL) || !ratioConfigValid(config)) {
    return HAL_EINVAL;
  }
  self->config = *config;
  const float cycle = (float)config->cycleFrames;
  const float periods = (float)config->periodsPerCycle;
  for (uint32_t frame = 0U; frame < config->cycleFrames; ++frame) {
    const float phase = (RATIO_TWO_PI * periods * (float)frame) / cycle;
    self->cosine[frame] = (int16_t)lroundf(RATIO_REFERENCE_ONE * cosf(phase));
    self->sine[frame] = (int16_t)lroundf(RATIO_REFERENCE_ONE * sinf(phase));
  }
  /* The converter takes the common point this part of a frame after the
   * monitored end; the detection axis absorbs that delay. */
  const float delayFrames =
      ((float)config->sensePos - (float)config->excitationPos) /
      (float)config->pinCount;
  const float delay = (RATIO_TWO_PI * periods * delayFrames) / cycle;
  const float axis = (RATIO_TWO_PI * (float)config->axisDegrees) /
                     (float)RATIO_FULL_TURN_DEGREES;
  self->axisCos = cosf(axis + delay);
  self->axisSin = sinf(axis + delay);
  return HAL_OK;
}

hal_status_t adjustometer_ratio_accumulate(const adjustometer_ratio_t *self,
                                           const uint16_t *samples,
                                           uint32_t frames, uint32_t startFrame,
                                           adjustometer_ratio_sums_t *sums) {
  if ((self == NULL) || (samples == NULL) || (sums == NULL) || (frames == 0U) ||
      (frames > ADJUSTOMETER_RATIO_MAX_BLOCK_FRAMES)) {
    return HAL_EINVAL;
  }
  const adjustometer_ratio_config_t *const config = &self->config;
  const uint32_t pins = config->pinCount;
  const uint32_t cycle = config->cycleFrames;
  /* One block stays inside 32 bits: 255 frames of 4095 times 2048. */
  int32_t excitationCos = 0;
  int32_t excitationSin = 0;
  int32_t senseCos = 0;
  int32_t senseSin = 0;
  uint32_t excitationSum = 0U;
  uint32_t senseSum = 0U;
  uint32_t place = startFrame % cycle;
  for (uint32_t frame = 0U; frame < frames; ++frame) {
    const uint32_t base = frame * pins;
    const uint16_t excitation = samples[base + config->excitationPos];
    const uint16_t sense = samples[base + config->sensePos];
    if ((excitation > RATIO_MAX_SAMPLE) || (sense > RATIO_MAX_SAMPLE)) {
      return HAL_EINVAL;
    }
    const int32_t cosine = (int32_t)self->cosine[place];
    const int32_t sine = (int32_t)self->sine[place];
    const int32_t end = (int32_t)excitation;
    const int32_t common = (int32_t)sense;
    excitationCos += end * cosine;
    excitationSin += end * sine;
    senseCos += common * cosine;
    senseSin += common * sine;
    excitationSum += excitation;
    senseSum += sense;
    ++place;
    if (place == cycle) {
      place = 0U;
    }
  }
  sums->excitationCos = (int64_t)excitationCos;
  sums->excitationSin = (int64_t)excitationSin;
  sums->senseCos = (int64_t)senseCos;
  sums->senseSin = (int64_t)senseSin;
  sums->excitationSum = excitationSum;
  sums->senseSum = senseSum;
  sums->frames = frames;
  return HAL_OK;
}

hal_status_t adjustometer_ratio_align(const adjustometer_ratio_t *self,
                                      adjustometer_ratio_sums_t *sums) {
  if ((self == NULL) || (sums == NULL) || (sums->frames == 0U) ||
      ((sums->frames % self->config.cycleFrames) != 0U)) {
    return HAL_EINVAL;
  }
  const float endCos = (float)sums->excitationCos;
  const float endSin = (float)sums->excitationSin;
  const float commonCos = (float)sums->senseCos;
  const float commonSin = (float)sums->senseSin;
  const float magnitude = sqrtf((endCos * endCos) + (endSin * endSin));
  if (magnitude < 1.0f) {
    return HAL_EIO;
  }
  /* S conj(E) / |E| with E = endCos - j endSin, S = commonCos - j commonSin:
   * the driven end becomes real and the common point keeps its ratio. */
  const float real = ((commonCos * endCos) + (commonSin * endSin)) / magnitude;
  const float imaginary =
      ((commonCos * endSin) - (commonSin * endCos)) / magnitude;
  sums->excitationCos = (int64_t)llroundf(magnitude);
  sums->excitationSin = 0;
  sums->senseCos = (int64_t)llroundf(real);
  sums->senseSin = -(int64_t)llroundf(imaginary);
  return HAL_OK;
}

void adjustometer_ratio_add(adjustometer_ratio_sums_t *total,
                            const adjustometer_ratio_sums_t *part) {
  if ((total == NULL) || (part == NULL)) {
    return;
  }
  total->excitationCos += part->excitationCos;
  total->excitationSin += part->excitationSin;
  total->senseCos += part->senseCos;
  total->senseSin += part->senseSin;
  total->excitationSum += part->excitationSum;
  total->senseSum += part->senseSum;
  total->frames += part->frames;
}

hal_status_t adjustometer_ratio_signal(const adjustometer_ratio_t *self,
                                       const adjustometer_ratio_sums_t *sums,
                                       uint32_t *signal,
                                       adjustometer_ratio_detail_t *detail) {
  if ((self == NULL) || (sums == NULL) || (signal == NULL) ||
      (sums->frames == 0U) || (sums->frames > RATIO_MAX_FRAMES)) {
    return HAL_EINVAL;
  }
  const adjustometer_ratio_config_t *const config = &self->config;
  if ((sums->frames % config->cycleFrames) != 0U) {
    return HAL_EINVAL;
  }
  const float frames = (float)sums->frames;
  const float gain = (float)config->gainNum / (float)config->gainDen;
  /* The driven end and the common point sit on one winding path, so their
   * means agree while both coils are connected. */
  const float endMean = ((float)sums->excitationSum * gain) / frames;
  const float commonMean = (float)sums->senseSum / frames;
  if (fabsf(endMean - commonMean) > (float)config->maxMeanMismatch) {
    return HAL_EIO;
  }
  const float endCos = (float)sums->excitationCos * gain;
  const float endSin = (float)sums->excitationSin * gain;
  const float commonCos = (float)sums->senseCos;
  const float commonSin = (float)sums->senseSin;
  const float power = (endCos * endCos) + (endSin * endSin);
  const float amplitude =
      (2.0f * sqrtf(power)) / (frames * RATIO_REFERENCE_ONE);
  if ((amplitude < (float)config->minExcitation) ||
      (amplitude > (float)config->maxExcitation) || (power <= 0.0f)) {
    return HAL_EIO;
  }
  /* Phasors E = endCos - j endSin and S = commonCos - j commonSin; the ratio
   * is S conj(E) / |E|^2. */
  const float real = ((commonCos * endCos) + (commonSin * endSin)) / power;
  const float imaginary = ((commonCos * endSin) - (commonSin * endCos)) / power;
  if (((real * real) + (imaginary * imaginary)) > RATIO_LIMIT_SQUARED) {
    return HAL_EIO;
  }
  const float scale = (float)config->countsPerUnit;
  const float along = (real * self->axisCos) + (imaginary * self->axisSin);
  const float sideways = (imaginary * self->axisCos) - (real * self->axisSin);
  /* Bend the axis between the two ends of the stroke. */
  const float origin = (float)config->shapeOrigin / RATIO_SHAPE_ONE;
  const float span = (float)config->shapeSpan / RATIO_SHAPE_ONE;
  const float bend = (float)config->shapePermille / RATIO_SHAPE_ONE;
  const float part = (along - origin) / span;
  const float divisor = 1.0f + (bend * part);
  if (divisor < RATIO_SHAPE_MIN_DIVISOR) {
    return HAL_EIO;
  }
  const float shaped = origin + ((span * part * (1.0f + bend)) / divisor);
  const float position = shaped * scale;
  const float limit = (float)ADJUSTOMETER_RATIO_CENTER - 1.0f;
  if ((position > limit) || (position < -limit)) {
    return HAL_EIO;
  }
  const int32_t value =
      (int32_t)ADJUSTOMETER_RATIO_CENTER - (int32_t)lroundf(position);
  *signal = (uint32_t)value;
  if (detail != NULL) {
    detail->across = (int32_t)lroundf(sideways * scale);
    detail->excitation = (uint16_t)lroundf(amplitude);
  }
  return HAL_OK;
}
