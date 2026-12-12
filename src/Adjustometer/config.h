#pragma once

#include "../common/adjustometer_protocol.h"
#include "../common/vp37_drive_config.h"
#include "adjustometer_ratio.h"
#include "hardwareConfig.h"

#define WATCHDOG_TIME 4000
#define CORE_OPERATION_DELAY 1
/* Core 0 has to take every scan block before the next one is complete. */
#define CORE0_POLL_US 100U
/* Averaging window: one period of the actuator drive, so its ripple cancels. */
#ifndef ADJUSTOMETER_PWM_FILTER_US
#define ADJUSTOMETER_PWM_FILTER_US (1000000U / VP37_PWM_FREQUENCY_HZ)
#endif
#if ADJUSTOMETER_PWM_FILTER_US < 1000 || ADJUSTOMETER_PWM_FILTER_US > 20000
#error "ADJUSTOMETER_PWM_FILTER_US must be 1000..20000 us"
#endif
#define ADJUSTOMETER_EXT_UPDATE_MS 10U

// Minimum spacing of fast I2C publications; status changes bypass this limit.
#ifndef ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS
#define ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS 0U
#endif
#if ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS < 0 ||                                \
    ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS > 5
#error "ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS must be in 0..5 ms"
#endif

#define DEBUG_DEEP 1

/* The converter needs at least this long per conversion on RP2040 and
 * RP2350. */
#define ADJUSTOMETER_SCAN_CONVERSION_NS 2000U

/* Whole excitation periods in the averaging window. 60 periods in 1248
 * frames give 20.8 frames a period (12.019 kHz at 4 us a frame): the sampling
 * instants visit 104 evenly spaced places of the period before they repeat,
 * and a scan block of 208 frames holds two such cycles. Both the 125 MHz and
 * the 150 MHz timer clock give this period in whole counts. */
#define ADJUSTOMETER_EXCITATION_PERIODS 60U

/* The window is this many scan blocks; a new result follows every block, so
 * the ECU reads a sample at most one block old. */
#define ADJUSTOMETER_WINDOW_BLOCKS 6U

/* The fuel temperature and supply inputs are read this often, in a pause of
 * the scan shorter than one block [ms]. */
#define ADJUSTOMETER_AUX_PERIOD_MS 250U

/* Value published as the zero reference. The ECU takes position as this
 * reference minus the signal, as it did with the oscillator. */
#define ADJUSTOMETER_RATIO_BASELINE ADJUSTOMETER_RATIO_CENTER

/* Direction in which the ring moves the ratio of the common point to the
 * driven end [deg], and published counts per unit of that ratio. Bench
 * 2026-12-12 at 12.02 kHz with the 57/47 divider: the stroke runs from rest
 * to top at 17 deg, within 0.1 deg, and is 0.711 units long, so 11550 counts
 * per unit make it about 8210 counts, close to the span the oscillator gave
 * in hertz, and the control settings keep their scale. Between the ends the
 * path bows up to 0.024 units off this direction. */
#define ADJUSTOMETER_DETECTION_AXIS_DEG 17U
#define ADJUSTOMETER_COUNTS_PER_UNIT 11550U

/* Shape of the position axis. The ratio along the axis rises faster than the
 * oscillator frequency fell: the same holding current puts a mid-stroke hold
 * further up the ratio stroke than the oscillator read. The bend restores
 * that scale, so the positions the ECU maps and settings refer to stay where
 * they were. Bench 2026-12-12 at 12.02 kHz (holding current of 30 holds
 * against 268 oscillator holds): stroke from -0.358 over 0.711 along the
 * axis, bend -0.263, residual 1.2 % of the stroke. */
#define ADJUSTOMETER_AXIS_ORIGIN_PERMILLE (-358)
#define ADJUSTOMETER_AXIS_SPAN_PERMILLE 711U
#define ADJUSTOMETER_AXIS_BEND_PERMILLE (-263)

/* Plausibility limits in ADC counts at the coil end. Bench 2026-12-12: the
 * excitation amplitude is 834 at rest, 1043 at 86 % of the stroke and about
 * 1080 at the top; the means lie within 20 counts at rest. A broken winding
 * lets the driven end swing over the whole supply; a broken common wire
 * leaves that pin at half the supply. */
#define ADJUSTOMETER_EXCITATION_MIN 450U
#define ADJUSTOMETER_EXCITATION_MAX 1350U
#define ADJUSTOMETER_MEAN_MISMATCH_MAX 400U

/* No new valid window for this long reports signal loss [us]. */
#define ADJUSTOMETER_SIGNAL_LOSS_US 10000U

// ADC EMA filter: alpha = 1/(2^SHIFT).  SHIFT=3 -> 12.5% new, 87.5% old,
// one step per reading of the slow inputs. Fuel temp and voltage change
// slowly, so heavy smoothing is fine.
#define ADC_EMA_SHIFT 3U
