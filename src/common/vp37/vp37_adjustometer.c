// VP37 Adjustometer reader: the fast feedback frame, the diagnostic
// extension and the start-up baseline wait. The bus
// transfer is the board's adjustometerTransfer service; everything the frames
// mean is decided here.

#include "vp37_internal.h"

#include <hal/core/jh_endian.h>
/** Transfers of a fast frame that arrived torn between two publications. */
#define VP37_ADJ_FEEDBACK_ATTEMPTS 3U
/** Transfers of the diagnostic extension before it is given up. */
#define VP37_ADJ_EXTENDED_ATTEMPTS 2U
/** Pause between two baseline polls [ms]. */
#define VP37_ADJ_BASELINE_POLL_MS 10U
/* Read both published blocks in one transaction. The console never owns
 * the feedback bus; optional diagnostics cannot add transfers or retries. */
#define VP37_ADJ_READ_BYTES                                                    \
  (ADJUSTOMETER_TOTAL_REG_COUNT - ADJUSTOMETER_EXT_REG_START)

static bool VP37_decodeExtended(const uint8_t *buf,
                                adjustometer_reading_t *out);

/* A failed transfer blocks the control step: a write phase that ends just
 * before its timeout, a read phase that times out and the recovery after it.
 * It must end within the communication cutoff, which the HAL default timeout
 * does not. */
#if VP37_ADJ_TRANSFER_MAX_US >= (VP37_ADJ_COMM_CUTOFF_MS * 1000U)
#error "A failed feedback transfer can pass the cutoff: see vp37_hal_config.h"
#endif

adjustometer_reading_t VP37_readAdjustometer(VP37Pump *self) {
  const uint32_t startedUs = hal_micros();
  uint8_t retries = 0U;
  uint8_t frame[VP37_ADJ_READ_BYTES];
  adjustometer_feedback_t decoded = {0};
  hal_status_t status = HAL_EBUS;
  bool tornFrame = true;
  for (uint8_t attempt = 0U;
       (attempt < VP37_ADJ_FEEDBACK_ATTEMPTS) && tornFrame; attempt++) {
    // While control runs, a repeat that could still fail at its full length
    // must end before the cutoff of the last frame received; otherwise the
    // read stops torn. Calibration and a stopped pump have no such cutoff.
    if ((attempt != 0U) && self->vp37Initialized &&
        self->feedback.acceptedValid &&
        hal_elapsed_u32(hal_micros() + VP37_ADJ_TRANSFER_MAX_US,
                        self->feedback.acceptedUs,
                        VP37_ADJ_COMM_CUTOFF_MS * 1000U)) {
      break;
    }
    retries = attempt;
    status = self->callbacks.adjustometerTransfer(ADJUSTOMETER_EXT_REG_START,
                                                  frame, COUNTOF(frame));
    tornFrame = false;
    if (status == HAL_OK) {
      status = adjustometer_feedback_decode(
          &frame[ADJUSTOMETER_FEEDBACK_START - ADJUSTOMETER_EXT_REG_START],
          &decoded);
      tornFrame = (status == HAL_EAGAIN);
    }
  }
  const uint32_t nowUs = hal_micros();
  adjustometer_reading_t snapshot = self->adjustometer.last;
  snapshot.readStatus = status;
  snapshot.readUs = nowUs - startedUs;
  snapshot.readRetries = retries;
  snapshot.feedbackFresh = false;
  snapshot.extendedTelemetryValid = false;
  snapshot.commOk = status == HAL_OK;
  if (status == HAL_OK) {
    /* The fast frame below owns all control fields. The older diagnostic
     * publication contributes only its temperature and validity flags. */
    (void)VP37_decodeExtended(frame, &snapshot);
    const bool tracked = self->adjustometer.sampleTracked;
    const bool advanced = !tracked || (decoded.number != snapshot.sampleNumber);
    const bool clockBackwards =
        tracked && ((decoded.measuredUs - snapshot.measuredUs) >= 0x80000000U);
    /* Charge publication age and the whole read to the same budget. Later
     * publications may shorten that budget, but never renew the same sample. */
    if (advanced ||
        !hal_elapsed_u32(startedUs, self->adjustometer.sampleAgeOriginUs,
                         decoded.ageUs)) {
      self->adjustometer.sampleAgeOriginUs = startedUs - decoded.ageUs;
    }
    snapshot.feedbackFresh =
        !clockBackwards &&
        (decoded.ageUs <= ADJUSTOMETER_FEEDBACK_MAX_AGE_US) &&
        !hal_elapsed_u32(nowUs, self->adjustometer.sampleAgeOriginUs,
                         ADJUSTOMETER_FEEDBACK_MAX_AGE_US);
    self->adjustometer.sampleTracked = true;
    snapshot.pulseHz = decoded.pulseHz;
    snapshot.voltageRaw = decoded.voltage;
    snapshot.fuelTempC = decoded.fuelTemp;
    snapshot.status = decoded.status;
    snapshot.rawHz = decoded.rawHz;
    snapshot.signalHz = decoded.filteredHz;
    snapshot.baselineHz = decoded.baselineHz;
    snapshot.signedDeltaHz =
        (int32_t)decoded.filteredHz - (int32_t)decoded.baselineHz;
    snapshot.sampleNumber = decoded.number;
    snapshot.measuredUs = decoded.measuredUs;
    snapshot.ageUs = decoded.ageUs;
  }
  self->adjustometer.last = snapshot;
  return snapshot;
}

static bool VP37_decodeExtended(const uint8_t *buf,
                                adjustometer_reading_t *out) {
  const uint8_t version =
      buf[ADJUSTOMETER_REG_EXT_VERSION - ADJUSTOMETER_EXT_REG_START];
  const uint8_t seqBegin =
      buf[ADJUSTOMETER_REG_EXT_SEQ_BEGIN - ADJUSTOMETER_EXT_REG_START];
  const uint8_t seqEnd =
      buf[ADJUSTOMETER_REG_EXT_SEQ_END - ADJUSTOMETER_EXT_REG_START];
  if ((version != ADJUSTOMETER_EXT_VERSION) || (seqBegin != seqEnd) ||
      ((seqBegin & 1U) != 0U)) {
    return false;
  }
  out->extendedFlags =
      buf[ADJUSTOMETER_REG_EXT_FLAGS - ADJUSTOMETER_EXT_REG_START];
  out->signalHz = jh_load_be32(
      &buf[ADJUSTOMETER_REG_SIGNAL_HZ - ADJUSTOMETER_EXT_REG_START]);
  out->baselineHz = jh_load_be32(
      &buf[ADJUSTOMETER_REG_BASELINE_HZ - ADJUSTOMETER_EXT_REG_START]);
  out->signedDeltaHz = (int32_t)out->signalHz - (int32_t)out->baselineHz;
  out->chipTempDeciC = (int16_t)jh_load_be16(
      &buf[ADJUSTOMETER_REG_CHIP_TEMP_DECI_C - ADJUSTOMETER_EXT_REG_START]);
  out->extendedTelemetryValid = true;
  return true;
}

static bool VP37_readExtendedOnce(const VP37Pump *self,
                                  adjustometer_reading_t *out) {
  uint8_t buf[ADJUSTOMETER_EXT_REG_COUNT];
  return (self->callbacks.adjustometerTransfer(ADJUSTOMETER_EXT_REG_START, buf,
                                               COUNTOF(buf)) == HAL_OK) &&
         VP37_decodeExtended(buf, out);
}

bool VP37_readAdjustometerExtended(const VP37Pump *self,
                                   adjustometer_reading_t *reading) {
  bool received = false;
  if ((self != NULL) && (reading != NULL) &&
      (self->callbacks.adjustometerTransfer != NULL)) {
    for (uint8_t attempt = 0U;
         (attempt < VP37_ADJ_EXTENDED_ATTEMPTS) && !received; attempt++) {
      received = VP37_readExtendedOnce(self, reading);
    }
  }
  return received;
}

bool VP37_waitForAdjustometerBaseline(VP37Pump *self) {
  const uint32_t start = hal_millis();
  while ((hal_millis() - start) < VP37_ADJUSTOMETER_BASELINE_WAIT_MS) {
    const adjustometer_reading_t r = VP37_readAdjustometer(self);
    // A failed transfer means the Adjustometer may still be booting.
    if (r.commOk &&
        ((r.status & (ADJ_STATUS_BASELINE_PENDING | ADJ_STATUS_SIGNAL_LOST)) ==
         0U) &&
        r.feedbackFresh) {
      deb("Adjustometer baseline ready (%lu ms)",
          (unsigned long)(hal_millis() - start));
      return true;
    }
    hal_delay_ms(VP37_ADJ_BASELINE_POLL_MS);
    self->callbacks.feedWatchdog();
  }
  derr("Adjustometer baseline timeout (%u ms)",
       (unsigned)VP37_ADJUSTOMETER_BASELINE_WAIT_MS);
  return false;
}
