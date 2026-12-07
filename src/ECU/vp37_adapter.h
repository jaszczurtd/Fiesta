#ifndef VP37_ADAPTER_H
#define VP37_ADAPTER_H

/**
 * @file vp37_adapter.h
 * @brief The ECU side of the VP37 module: the board services the pump runs
 * through, its start and what the ECU takes from its published status.
 */

#include "../common/vp37/vp37.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The ECU's board services: the PWM channels without the DTC store,
 * the PCF8574 enable output, the engine speed guard, the watchdog and the
 * bench test context.
 */
const VP37Callbacks *vp37AdapterCallbacks(void);

/** @brief Where the pump stands for the configurator. */
typedef enum {
  /** Core 0 holds the pump: a calibration attempt runs, a repeat waits for a
   * still engine, or a forced calibration waits for core 1 to let go. */
  VP37_ADAPTER_CAL_CALIBRATING = 0,
  VP37_ADAPTER_CAL_READY,  /**< Core 1 runs the calibrated pump. */
  VP37_ADAPTER_CAL_STOPPED /**< Core 1 holds a pump that does not run: its
                              start failed or a stop command ended it. */
} VP37AdapterCalState;

/** @brief The start-up calibration as the configurator reports it. */
typedef struct {
  VP37AdapterCalState state;
  bool attempted;        /**< An attempt ran since power-up. */
  VP37InitStatus result; /**< Result of the latest attempt. */
  uint8_t attempts;      /**< Attempts of the current start or forced run. */
  bool stored;           /**< Flash holds a reference this build accepts. */
  /** Source of the axis installed by the latest attempt that ended a run;
   * VP37_CAL_SOURCE_NONE when that run left the pump stopped. */
  VP37CalibrationSource source;
  int32_t min;    /**< Installed bottom of the stroke [Hz]. */
  int32_t middle; /**< Installed middle of the stroke [Hz]. */
  int32_t max;    /**< Installed top of the stroke [Hz]. */
  /** Reference behind a learned or reused axis: resting and top
   * Adjustometer frequencies [Hz] and their fuel temperature [0.1 C]. */
  int32_t restHz;
  int32_t topHz;
  int16_t ftDeciC;
} VP37AdapterCalInfo;

/**
 * @brief Run the first start-up attempt: check the drive outputs, install the
 * board services, wait for the Adjustometer baseline and calibrate the stroke.
 * @param pump Pump owned by core 0 since power-up.
 * @return VP37_INIT_OUTPUT_UNAVAILABLE without both PWM channels, which also
 * raises DTC_PWM_CHANNEL_NOT_INIT; otherwise the VP37_initWithCalibration()
 * result.
 * @note Core 0, once, before core 1 controls the pump. vp37AdapterService()
 * repeats an attempt ECU_VP37_START_RETRY_MS after the last one, once the
 * engine is still for the interlock (RPM_calibrationAllowed()). A calibration
 * the interlock interrupted repeats without limit; any other failed or
 * interrupted calibration ECU_VP37_START_RETRIES times at most. Without a
 * repeat the pump goes to core 1, running or stopped.
 */
VP37InitStatus vp37AdapterStartupBegin(VP37Pump *pump);

/**
 * @brief Repeat a start-up calibration and run a forced one when they are due.
 * @param pump Pump of vp37AdapterStartupBegin().
 * @note Core 0, every loop pass after vp37AdapterStartupBegin(). An attempt
 * blocks this core for its duration, as the first one does: about 1.5 s for
 * the full sweeps, up to about 12 s when their windows time out, and up to
 * 8 s more while the Adjustometer baseline is not ready.
 */
void vp37AdapterService(VP37Pump *pump);

/**
 * @brief Whether core 1 controls the pump in this pass.
 * @param pump Pump of vp37AdapterStartupBegin().
 * @return False while core 0 holds the pump. When core 0 asked for it back,
 * stops the running test and the pump, publishes the stop, hands the pump to
 * core 0 and returns false.
 * @note Core 1, at the start of every control pass, before any pump or test
 * call.
 */
bool vp37AdapterControlOwnsPump(VP37Pump *pump);

/**
 * @brief Whether core 1 controls the pump and keeps it.
 * @return False while core 0 holds the pump or has asked for it back; test
 * commands then wait for nothing and are refused.
 * @note Either core.
 */
bool vp37AdapterControllerReady(void);

/**
 * @brief Give up the start-up calibration repeats: the pump goes to core 1
 * stopped, as after its last failed attempt.
 * @param pump Pump of vp37AdapterStartupBegin().
 * @return HAL_OK when core 0 held the pump or a forced calibration still
 * waited for it; HAL_ESTATE when core 1 controls it and stops it itself.
 * @note Core 0; the console stop command `X` comes here first.
 */
hal_status_t vp37AdapterCancelStartup(VP37Pump *pump);

/**
 * @brief Ask for a calibration that ignores the stored reference.
 * @return HAL_OK when queued, HAL_EPERM unless the engine has been still for
 * the calibration interlock, HAL_EBUSY while a calibration is in progress or
 * a test runs.
 * @note Core 0. Core 1 stops the pump at its next pass; core 0 then learns
 * the axis from agreeing sweeps and stores it, with the repeats of a start-up.
 * A failed run keeps the earlier record and leaves the pump stopped.
 */
hal_status_t vp37AdapterRequestCalibration(void);

/**
 * @brief Delete the stored reference; the next start learns it again.
 * @return HAL_OK (also when there was none), HAL_EPERM unless the engine has
 * been still for the calibration interlock, or the storage failure.
 * @note Core 0. The running pump keeps its axis.
 */
hal_status_t vp37AdapterClearCalibration(void);

/**
 * @brief Report the start-up calibration.
 * @param pump Pump of vp37AdapterStartupBegin(); only its published status
 * is read.
 * @param out Non-NULL destination.
 * @note Core 0.
 */
void vp37AdapterReadCalibration(const VP37Pump *pump, VP37AdapterCalInfo *out);

/**
 * @brief Copy the fuel temperature and supply of a new Adjustometer frame from
 * the published status into F_FUEL_TEMP and F_VOLTS, and report lasting fuel
 * sensor and supply faults.
 * @param pump Pump; only its published status is read.
 * @note Core 0, every loop pass: the control core never waits on the global
 * values. Without a valid fuel temperature (sensor fault, lost link, no frame
 * yet) F_FUEL_TEMP is 0 and isFuelTempValid() false. A fault reported by every
 * good frame for ECU_FUEL_TEMP_FAULT_CONFIRM_MS raises
 * DTC_ADJ_FUEL_TEMP_BROKEN; the first good frame without it clears the active
 * flag. A supply fault every status of a running pump reports for
 * ECU_SUPPLY_FAULT_CONFIRM_MS raises its DTC (VP37_SUPPLY_FAULT_LOCAL:
 * DTC_SYSTEM_VOLTAGE_MALFUNCTION, VP37_SUPPLY_FAULT_OVERVOLTAGE:
 * DTC_SYSTEM_VOLTAGE_HIGH, VP37_SUPPLY_FAULT_ADJUSTOMETER:
 * DTC_ADJ_VOLTAGE_BAD); the first status without it clears the active flag. A
 * stopped pump neither raises nor clears them.
 */
void vp37AdapterPublish(const VP37Pump *pump);

/**
 * @brief Whether F_FUEL_TEMP holds a measurement.
 * @return False after a fuel sensor fault, a lost Adjustometer link or before
 * the first good frame; CAN and OBD then send no fuel temperature.
 * @note Core 0, like vp37AdapterPublish().
 */
bool isFuelTempValid(void);

#ifdef UNIT_TEST
/** @brief Forget what earlier tests published, the start-up state and the
 * owner of the pump: core 0 holds it again. */
void vp37AdapterResetForTest(void);
/** @brief Calibration entry point a test puts in place of
 * VP37_initWithCalibration(); NULL restores it. */
typedef VP37InitStatus (*VP37AdapterInitFn)(
    VP37Pump *pump, const VP37CalibrationStorage *storage);
void vp37AdapterSetInitForTest(VP37AdapterInitFn init);
/** @brief Core 1 controls the pump, as after a start-up that handed it over,
 * without running one; the start-up state is forgotten. */
void vp37AdapterGiveToControlForTest(void);
#endif

/**
 * @brief Allow core-1 services outside the upcoming VP37 deadline guard.
 * @param pump Controller owned by core 1; NULL is rejected.
 * @param nowUs Current MCU time in microseconds, modulo 2^32.
 * @return True when VP37 is stopped, outside the guard, or after a started
 * controller is already due.
 * @note An overloaded controller must still receive demand and stop commands.
 */
bool vp37AdapterCanServiceCore1(const VP37Pump *pump, uint32_t nowUs);

#ifdef __cplusplus
}
#endif

#endif
