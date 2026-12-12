#ifndef VP37_BENCH_ADAPTER_H
#define VP37_BENCH_ADAPTER_H

/**
 * @file vp37_bench_adapter.h
 * @brief The bench side of the VP37 module: the board services the pump runs
 * through on the test stand, its start, and the demand potentiometer.
 */

#include "../common/vp37/vp37.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Full-scale reading of the demand potentiometer (12-bit ADC). */
#define VP37_BENCH_POT_RAW_MAX 4095
/** Pot reading at the start, about 95 % of its travel, from which the start
 * ignores the stored reference and measures the stroke again. */
#define VP37_BENCH_POT_FORCE_CAL_RAW 3890
/** Pot reading, about 5 % of its travel, at or below which a demand held
 * after a forced calibration is released. */
#define VP37_BENCH_POT_REST_RAW 205

/**
 * @brief The bench's board services: the twin power-stage PWM channels, the
 * stop valve output on a plain GPIO, the Adjustometer bus transfer and the
 * watchdog. The drive is always allowed; there is no engine to guard.
 */
const VP37Callbacks *vp37BenchCallbacks(void);

/**
 * @brief Create the drive outputs, install the board services and start the
 * pump (baseline wait and stroke calibration).
 * @param pump Pump to start.
 * @return VP37_INIT_ALREADY_INITIALIZED for a pump that is already running,
 * before anything touches the hardware, so the running pump keeps its drive;
 * VP37_INIT_OUTPUT_UNAVAILABLE when a PWM channel cannot be created;
 * otherwise the VP37_initWithCalibration() result. Without a pump attached the
 * start ends as VP37_INIT_BASELINE_NOT_READY after the baseline timeout and the
 * bench keeps running with the pump stopped. With the pot at the top the start
 * measures the stroke again; see vp37BenchCalibrationForced().
 * @note The calibration neither switches nor reads the stop valve, so it runs
 * whatever the valve does; a pump that started gets the valve open, without a
 * readback check. Call on the core that will run VP37_process(): the scan's
 * completion interrupt belongs to the core that created it.
 */
VP37InitStatus vp37BenchAdapterStart(VP37Pump *pump);

/**
 * @brief Whether the last start found the pot at the top
 * (VP37_BENCH_POT_FORCE_CAL_RAW or more) and therefore ignored the stored
 * reference: it ran the full sweeps and saved the new reference as soon as
 * two of them agreed. A forced run that failed before that left the old
 * reference in flash.
 */
bool vp37BenchCalibrationForced(void);

/**
 * @brief Whether the demand still waits for the pot to come back to rest
 * after a forced calibration. Safe to read from either core.
 */
bool vp37BenchDemandHeld(void);

/**
 * @brief The demand to command: 0 while it is held after a forced
 * calibration, then the pot position as vp37BenchDemandNormalized() maps it.
 * @param limit Upper demand limit on the normalized axis.
 * @return Requested position in 0..limit.
 * @note Core 1, which runs the pump. The pot at or below
 * VP37_BENCH_POT_REST_RAW releases the hold for good; the pot at the top
 * would otherwise drive the actuator to the top as soon as the calibration
 * ends.
 */
uint16_t vp37BenchDemandCommand(uint16_t limit);

/**
 * @brief Map the bench potentiometer onto the usable part of the VP37 axis.
 * @param limit Upper demand limit on the normalized axis.
 * @return Requested position in 0..limit.
 * @note The pot divider feeds the auxiliary scan input, so the reading works
 * the same before the scan starts and while it runs.
 */
uint16_t vp37BenchDemandNormalized(uint16_t limit);

#ifdef UNIT_TEST
/** @brief Start-up call that replaces VP37_initWithCalibration() in host
 * tests, so they see the storage a start chose; NULL restores the module. */
typedef VP37InitStatus (*VP37BenchInitFn)(
    VP37Pump *pump, const VP37CalibrationStorage *storage);
void vp37BenchSetInitForTest(VP37BenchInitFn init);

/** @brief The drive output channels, for the adapter's host tests. */
hal_pwm_freq_channel_t vp37BenchQuantityChannel(void);
hal_pwm_freq_channel_t vp37BenchTimingChannel(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
