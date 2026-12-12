#pragma once

#include "../common/canDefinitions/canDefinitions.h"
#include <stdbool.h>
#include <stdint.h>

/* Fiesta-project firmware identity for the configurator HELLO response. */
#ifndef FW_VERSION
#define FW_VERSION "0.1.0"
#endif

#ifndef BUILD_ID
#define BUILD_ID (__DATE__ " " __TIME__)
#endif

#define vehicle_Vin "WF0BXXGAJB1R32583"
#define ecu_Name "JASZCZUR FORD FIESTA"

// ECU identification strings (Ford EEC-V / KWP2000 / UDS)
#define ecu_CalibrationId "YS6F-12A650-FA"
#define ecu_PartNumber "YS6F-12A650-FA"
#define ecu_SwVersion "1.00"
#define ecu_SwDate "20101201"
#define ecu_HardwareId "H1.0"
#define ecu_Model "EEC-V"
#define ecu_Type "DEM"
#define ecu_SubType "VP37"
#define ecu_Copyright "FORD MOTOR CO"
#define ecu_CatchCode "FD18A3C5"

// Build metadata (updated automatically at compile time).
#define ecu_BuildDate __DATE__
#define ecu_BuildTime __TIME__
#define ecu_BuildDateTime ecu_BuildDate " " ecu_BuildTime

/* ============================================================================
 * NON-TWEAKABLE PARAMETERS (compile-time only)
 * ==========================================================================*/

// BASIC CONTROL VALUES
#define VP37

#define WATCHDOG_TIME 4000
#define UNSYNCHRONIZE_TIME 15
#define CORE_OPERATION_DELAY 1

// how many main loop cycles between next sensor's read (high importance values)
#define HIGH_READ_CYCLES_AMOUNT 8

#define MINIMUM_FUEL_AMOUNT_PERCENTAGE 10

/**
 * @brief Enable the ECU start/idle supervisor when producing position demand.
 * @note With zero, the application forwards driver demand directly. Both
 * configurations use the same VP37 position API and control loop.
 */
#ifndef ECU_ENGINE_CONTROL_ENABLED
#define ECU_ENGINE_CONTROL_ENABLED 0
#endif

/**
 * @brief Refuse functional tests from the configurator while the engine runs.
 * @note With 1, SerialConfigurator cannot start a test above
 * ECU_SC_TESTS_RPM_LIMIT, and a test it started stops once the engine speed
 * rises above it. 0 turns the interlock off for a bench whose RPM input is
 * driven by a signal generator. Console tests are never interlocked.
 */
#ifndef ECU_SC_TESTS_RPM_INTERLOCK
#define ECU_SC_TESTS_RPM_INTERLOCK 0
#endif
/** Engine speed above which the configurator test interlock applies [rpm]. */
#ifndef ECU_SC_TESTS_RPM_LIMIT
#define ECU_SC_TESTS_RPM_LIMIT RPM_MIN
#endif
/**
 * @brief Longest silence from the configurator during a test it started [ms].
 * @note The host polls SC_TEST_STATUS while such a test runs. The session has
 * no timeout of its own, so without this a crashed host or a pulled cable
 * would leave the actuator driven by a test nobody watches.
 */
#ifndef ECU_SC_TESTS_KEEPALIVE_MS
#define ECU_SC_TESTS_KEEPALIVE_MS 3000U
#endif

/** @brief Pause between two VP37 start-up calibration attempts [ms]. */
#define ECU_VP37_START_RETRY_MS 1000U
/**
 * @brief Repeats of a VP37 start-up calibration that failed, or that a
 * sensor, the drive, the stop valve readback or a transient stopped.
 * @note An attempt costs core 0 about 1.5 s; one whose sweep windows time out
 * up to about 12 s and three 80 % PWM sweeps, so the repeats are bounded;
 * after the last one the pump stays stopped until a forced calibration or the
 * next start. An attempt that ends with the ECU supply out of the calibration
 * range is not counted; the next one waits for the supply.
 */
#define ECU_VP37_START_RETRIES 2U

/** Supervisor demand descent step [percentage points] per update interval. */
#define ENGINE_OP_DEMAND_RAMP_DOWN_STEP 2.9f
/** Supervisor demand descent update interval [ms]. */
#define ENGINE_OP_DEMAND_RAMP_DOWN_INTERVAL_MS 20

// Engine-operation demand shaping (idle + start).
#define ENGINE_OP_IDLE_BASE_DEMAND_PERCENT MINIMUM_FUEL_AMOUNT_PERCENTAGE
#define ENGINE_OP_CRANKING_RPM_MIN 10
#define ENGINE_OP_IDLE_DEMAND_MIN 6
#define ENGINE_OP_IDLE_DEMAND_MAX 45
#define ENGINE_OP_IDLE_P_GAIN 0.03f
#define ENGINE_OP_IDLE_I_GAIN 0.0005f
#define ENGINE_OP_IDLE_I_LIMIT 15.0f
#define ENGINE_OP_IDLE_UPDATE_INTERVAL_MS 50

#define ENGINE_OP_START_DEMAND_MIN ENGINE_OP_IDLE_BASE_DEMAND_PERCENT
#define ENGINE_OP_START_DEMAND_MAX 35
#define ENGINE_OP_START_DEMAND_STEP 1.0f
#define ENGINE_OP_START_RAMP_INTERVAL_MS 100

#define ENGINE_OP_AFTERSTART_ADD_MIN 0.0f
#define ENGINE_OP_AFTERSTART_ADD_MAX 8.0f
#define ENGINE_OP_AFTERSTART_DURATION_WARM_MS 0
#define ENGINE_OP_AFTERSTART_DURATION_COLD_MS 4000
#define ENGINE_OP_AFTERSTART_TEMP_LOW TEMP_COLD_ENGINE
#define ENGINE_OP_AFTERSTART_TEMP_HIGH TEMP_OK_LO

// minimum temp value for oil and coolant
#define TEMP_MIN 45

// minimum working temp value for oil and coolant
#define TEMP_OK_LO 70

// oil temp values
#define TEMP_OIL_MAX 140
#define TEMP_OIL_OK_HI 115

// coolant temp values
#define TEMP_MAX 125
#define TEMP_OK_HI 105

#define TEMP_LOWEST -70
#define TEMP_HIGHEST 170

// EGT temperatures definitions
#define TEMP_EGT_OK_HI 950
#define TEMP_EGT_MAX 1600
#define TEMP_EGT_MIN 100

/* ============================================================================
 * NON-TWEAKABLE PARAMETERS (compile-time only) - CONTINUED
 * ==========================================================================*/

// Supply window for the engine heater and heated windows [V]: a load starts
// from HEATING_VOLTS_ON and keeps running down to HEATING_VOLTS_OFF, so the
// drop it causes itself, or the ripple of the rail, does not cycle it.
#define HEATING_VOLTS_ON 13.2
#define HEATING_VOLTS_OFF 12.8

// how long heated windows should heats? (in seconds)
#define HEATED_WINDOWS_TIME 4

// values from ADC
#define THROTTLE_MIN 1795
#define THROTTLE_MAX 3605

// values from ADC
#define FUEL_MAX 320
#define FUEL_MIN 1280

// hella turbo actuator PWM percent: min/max values (percentage)
#define TURBO_ACTUATOR_LOW ((2.45) * PWM_RESOLUTION / 100.0)
#define TURBO_ACTUATOR_HIGH ((95.75) * PWM_RESOLUTION / 100.0)

// for graphic gauge
#define TURBO_MIN_PRESSURE_FOR_SPINNING 0.15

// Equal-spaced rising edges per crankshaft revolution.
#define RPM_PULSES_PER_REVOLUTION 32u

// maximum RPM for engine
#define RPM_MAX_EVER 5000

/**
 * @brief Consecutive accepted Hall periods above RPM_MAX_EVER that confirm an
 * overspeed and stop the VP37 drive.
 * @note A single glitch edge gives at most two short periods and a late Hall
 * interrupt one more, so even both together stay below this count. At
 * RPM_MAX_EVER the confirmation takes 1.5 ms, less than one VP37 control
 * step.
 */
#define RPM_OVERSPEED_CONFIRM_PERIODS 4u

#define COLD_RPM_VALUE 1000
#define REGEN_RPM_VALUE 1100
#define PRESSED_PEDAL_RPM_VALUE 1300

#define ACCELERATE_MIN_PERCENTAGE_THROTTLE_VALUE 4
#define ACCELLERATE_RPM_PERCENT_VALUE 90
#define MAX_RPM_PERCENT_VALUE 100
#define MIN_RPM_PERCENT_VALUE 20
#define MAX_RPM_DIFFERENCE 30 // max difference for engine nominal RPM

// max BAR turbo pressure
#define MAX_BOOST_PRESSURE 1.9

// The Adjustometer flags one failed or out-of-range fuel temperature
// conversion at once (10 ms auxiliary update). DTC_ADJ_FUEL_TEMP_BROKEN rises
// once every good frame reported the fault for this long [ms], so a single
// glitch never becomes a stored code; a good frame without the fault clears it.
#define ECU_FUEL_TEMP_FAULT_CONFIRM_MS 1000u
#if (ECU_FUEL_TEMP_FAULT_CONFIRM_MS < 100u) ||                                 \
    (ECU_FUEL_TEMP_FAULT_CONFIRM_MS > 10000u)
#error "ECU_FUEL_TEMP_FAULT_CONFIRM_MS must be in 100..10000 ms"
#endif

// VP37 compares the ECU supply reading with the Adjustometer's on every
// control step (VP37_SUPPLY_FAULT_*). A fault the published status reports
// for this long [ms] raises its DTC: P0560 for the ECU reading, P0563 for a
// rail above 17 V, U190B for the Adjustometer reading; a status without it
// clears the active code. The lower end stays above the time the Adjustometer
// filter trails a fast supply change (about 50 ms). The codes only report and
// never change the drive.
#define ECU_SUPPLY_FAULT_CONFIRM_MS 500u
#if (ECU_SUPPLY_FAULT_CONFIRM_MS < 100u) ||                                    \
    (ECU_SUPPLY_FAULT_CONFIRM_MS > 10000u)
#error "ECU_SUPPLY_FAULT_CONFIRM_MS must be in 100..10000 ms"
#endif

// Fiesta_clock sends its RTC time (0x130) every second; a received time stays
// usable for DTC timestamps this long.
#define RTC_TIME_MAX_AGE_MS 3000u
#if (RTC_TIME_MAX_AGE_MS <= 1000u) || (RTC_TIME_MAX_AGE_MS > 3000u)
#error                                                                         \
    "RTC_TIME_MAX_AGE_MS must outlast the 1 s 0x130 period and stay within 3 s"
#endif

// Core 1 starts no other work (Turbo, RPM, test demand) when the next VP37
// step is due within this time [us]; it waits for the deadline instead. An
// already due step still allows those services to avoid starving demand/stop
// processing when the configured period is shorter than the work. The guard has
// to cover the longest such piece of work: the `late` field of the VP37 CFG
// line shows how far that work ran past a deadline with the value in use.
#define CORE1_VP37_GUARD_US 400u
#if (CORE1_VP37_GUARD_US < 100u) || (CORE1_VP37_GUARD_US > 2000u)
#error "CORE1_VP37_GUARD_US must be in 100..2000 us"
#endif
// Keep DMA retention running during the outer guard; only this final part
// is a pure RAM spin. A non-due VP37_process() takes about 65 us on the bench.
#define CORE1_VP37_SPIN_US 80u
#if (CORE1_VP37_SPIN_US < 1u) || (CORE1_VP37_SPIN_US > CORE1_VP37_GUARD_US)
#error "CORE1_VP37_SPIN_US must fit inside the work guard"
#endif

// min-max value for indicator
#define VOLTS_MIN_VAL 11.6
#define VOLTS_MAX_VAL 14.7

// glow plugs values
#define MAX_GLOW_PLUGS_TIME SECONDS_IN_MINUTE

// glow plugs threshold temperature definitions
#define TEMP_VERY_LOW                                                          \
  -25.0 // Very low temperature, requiring the maximum glow plug lamp time
#define TEMP_MINIMUM_FOR_GLOW_PLUGS                                            \
  TEMP_COLD_ENGINE // Minimum temperature, at which the lamp lights for the
                   // minimum time

// glow plugs lamp time definitions
#define MAX_LAMP_TIME 10 // Maximum lamp time in seconds
#define MIN_LAMP_TIME 1  // Minimum lamp time in seconds

/* ============================================================================
 * TWEAKABLE PARAMETERS (runtime-calibrated)
 * ==========================================================================*/

// coolant temperature when fan should start
#define TEMP_FAN_START 102
// coolant temperature when fan should stop after start
#define TEMP_FAN_STOP 95
// coolant fan start/stop validation bounds
#define ECU_PARAMS_COOLANT_START_MIN 70
#define ECU_PARAMS_COOLANT_START_MAX 130
#define ECU_PARAMS_COOLANT_STOP_MIN 50
#define ECU_PARAMS_COOLANT_STOP_MAX 120

// air temperature when fan should start
#define AIR_TEMP_FAN_START 55
// air temperature when fan should stop after start
#define AIR_TEMP_FAN_STOP 45
// air fan start/stop validation bounds
#define ECU_PARAMS_AIR_START_MIN 20
#define ECU_PARAMS_AIR_START_MAX 90
#define ECU_PARAMS_AIR_STOP_MIN -20
#define ECU_PARAMS_AIR_STOP_MAX 80

// temperature when engine heater should stop heating
#define TEMP_HEATER_STOP 80
// heater stop temperature validation bounds
#define ECU_PARAMS_HEATER_STOP_MIN 40
#define ECU_PARAMS_HEATER_STOP_MAX 100

// nominal idle RPM target in non-cold / non-regen state
#define NOMINAL_RPM_VALUE 890
// nominal idle RPM validation bounds
#define ECU_PARAMS_NOMINAL_RPM_MIN 700
#define ECU_PARAMS_NOMINAL_RPM_MAX 1200

// Odometer value for DID DD01 (TOTDIST), 3-byte unsigned km.
// Approximate mileage for a 2001 Ford Fiesta Mk5.
// Enable OBD_ENABLE_TOTDIST to expose via DID DD01; use getter/setter at
// runtime. Disabled: ForDiag shows hardcoded value with no way to read real
// odometer.
// #define OBD_ENABLE_TOTDIST
#define ecu_TotalDistanceKmDefault 200000u

#include "hardwareConfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  int16_t fanCoolantStartC;
  int16_t fanCoolantStopC;
  int16_t fanAirStartC;
  int16_t fanAirStopC;
  int16_t heaterStopC;
  int16_t nominalRpm;
} ecu_params_values_t;

/**
 * @brief Initialize runtime ECU parameters from persisted KV storage.
 *
 * Defaults are sourced from config.h. If persisted data is missing or invalid,
 * defaults remain active.
 */
void ecuParamsInit(void);

/**
 * @brief Retry loading persisted ECU parameters after transient storage errors.
 *
 * Call from the core-0 service loop after the shared EEPROM/KV recovery poll.
 */
void ecuParamsPoll(void);

/**
 * @brief Return the currently active runtime parameter set.
 * @return Pointer to active immutable runtime parameters.
 */
const ecu_params_values_t *ecuParamsActive(void);

/**
 * @brief Runtime coolant threshold for fan enable.
 * @return Coolant temperature in Celsius.
 */
int16_t ecuParamsFanCoolantStart(void);

/**
 * @brief Runtime coolant threshold for fan disable.
 * @return Coolant temperature in Celsius.
 */
int16_t ecuParamsFanCoolantStop(void);

/**
 * @brief Runtime intake-air threshold for fan enable.
 * @return Intake-air temperature in Celsius.
 */
int16_t ecuParamsFanAirStart(void);

/**
 * @brief Runtime intake-air threshold for fan disable.
 * @return Intake-air temperature in Celsius.
 */
int16_t ecuParamsFanAirStop(void);

/**
 * @brief Runtime coolant threshold for heater stop.
 * @return Coolant temperature in Celsius.
 */
int16_t ecuParamsHeaterStop(void);

/**
 * @brief Runtime nominal idle RPM target (normal mode).
 * @return Nominal RPM value.
 */
int16_t ecuParamsNominalRpm(void);

/**
 * @brief Initialize the minimal serial configurator session context.
 */
void configSessionInit(void);

/**
 * @brief Poll serial RX and process supported session commands.
 */
void configSessionTick(void);

/**
 * @brief Return true if at least one HELLO handshake was completed.
 * @return Session active flag.
 */
bool configSessionActive(void);

/**
 * @brief Return current session id assigned by HELLO handshake.
 * @return Session id, or 0 when inactive.
 */
uint32_t configSessionId(void);

#ifdef __cplusplus
}
#endif
