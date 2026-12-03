
#ifndef T_RPM
#define T_RPM

#include <JaszczurHAL.h>
#include <hal/core/hal_status.h>

#include "config.h"
#include "sensors.h"
#include "tests.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Timestamp capacity: the latest edge and up to eight preceding periods. */
#define RPM_CAPTURE_SAMPLES 9u

/** ISR-owned capture; RPM_process copies or expires it with local IRQs masked.
 * Both functions must execute on the IRQ owner core. Times are microseconds.
 */
typedef struct {
  uint32_t timestamps[RPM_CAPTURE_SAMPLES];
  uint32_t timeoutUs;
  uint32_t sequence;
  uint8_t latest;
  uint8_t count;
} RPMCapture;

// tweakable value:
// by how much percentage should the solenoid position change from RPM?
#define RPM_PERCENTAGE_CORRECTION_VAL 2

// vacuum accumulator fill time before corrections (in milliseconds)
#define RPM_CONTROL_VACUUM_FILL_MS 1200

// simple RPM smoothing window for control (>= 2)
#define RPM_CONTROL_FILTER_WINDOW 4

// PI controller tuning (Q10 scale, percent units)
#define RPM_PI_Q10_SCALE 1024
#define RPM_PI_UPDATE_INTERVAL_MS 400
#define RPM_PI_DEADBAND_RPM 20
#define RPM_PI_KP_Q10 40
#define RPM_PI_KI_Q10 6

// debug log cadence (in milliseconds)
#define RPM_DEBUG_UPDATE_MS 500

// The Hall-sensor IRQ is part of the time-critical core-1 control path.
#define RPM_IRQ_OWNER_CORE 1u

// since solenoid has some time lag we have to compensate it
// values defined as ms
#define RPM_TIME_TO_POSITIVE_CORRECTION_RPM_PERCENTAGE 4000
#define RPM_TIME_TO_NEGATIVE_CORRECTION_RPM_PERCENTAGE 4000

typedef struct {
  volatile int32_t rpmValue;
  volatile RPMCapture capture;
  uint32_t processedSequence;

  int32_t currentRPMSolenoid;
  bool rpmCycle;
#ifndef VP37
  int32_t rpmPercentValue;
  int32_t rpmFiltered;
  int32_t rpmIntegratorQ10;
  bool piInitialized;
  bool wasEngineRunning;
  bool vacuumReady;
  unsigned long vacuumReadyAt;
  hal_soft_timer_t rpmCycleTimer;
#endif
} RPM;

/**
 * @brief Initialize RPM measurement state and related hardware resources.
 * @param self RPM controller instance to initialize.
 * @return HAL_OK on success, or a HAL error propagated from resource/IRQ
 *         initialization.
 * @note The Hall input used here is the project's G28-like engine-speed
 * reference.
 */
hal_status_t RPM_init(RPM *self);

#ifdef VP37
/** @brief Startup sweep interlock: armed input, quiet for at least 500 ms. */
bool RPM_calibrationAllowed(void);
#endif

/**
 * @brief Update RPM value and optional non-VP37 idle-control logic.
 * @param self RPM controller instance to process.
 * @note The underlying speed signal is derived from the project's G28-like
 * crank path: up to eight periods within 25 ms, or one longer period.
 * Call on the IRQ owner core. The published RPM remains readable on core 0.
 */
void RPM_process(RPM *self);

/**
 * @brief Print the current RPM and actuator state for diagnostics.
 * @param self RPM controller instance to report.
 */
void RPM_showDebug(RPM *self);

/**
 * @brief Set the acceleration solenoid command to its maximum configured value.
 * @param self RPM controller instance to update.
 */
void RPM_setAccelMaxRPM(RPM *self);

/**
 * @brief Reserved legacy API for resetting RPM engine state.
 * @param self RPM controller instance to reset.
 */
void RPM_resetRPMEngine(RPM *self);
#ifndef VP37
/**
 * @brief Reserved legacy API for historical non-VP37 idle stabilization.
 * @param self RPM controller instance to update.
 */
void RPM_stabilizeRPM(RPM *self);
#endif

/**
 * @brief Check whether the engine is currently considered running.
 * @param self RPM controller instance to inspect.
 * @return True when RPM is non-zero, otherwise false.
 */
bool RPM_isEngineRunning(const RPM *self);

/**
 * @brief Set the acceleration solenoid command as a PWM percentage.
 * @param self RPM controller instance to update.
 * @param percentage Requested percentage of `PWM_RESOLUTION`.
 */
void RPM_setAccelRPMPercentage(RPM *self, int32_t percentage);

/**
 * @brief Get the current solenoid command used by the RPM controller.
 * @param self RPM controller instance to inspect.
 * @return Current RPM solenoid command value.
 */
int32_t RPM_getCurrentRPMSolenoid(const RPM *self);

/**
 * @brief Capture one rising Hall-sensor edge for G28-like RPM measurement.
 * @param self RPM controller instance to update from the interrupt.
 * @note Rejects intervals below the 20000 rpm capture ceiling. A rejected
 * edge neither shifts the last accepted timestamp nor renews its timeout.
 */
void RPM_interrupt(RPM *self);

/**
 * @brief Clear the temporary RPM correction-cycle state.
 * @param self RPM controller instance to update.
 */
void RPM_resetRPMCycle(RPM *self);

/**
 * @brief Get the most recently calculated engine RPM.
 * @param self RPM controller instance to inspect.
 * @return Current RPM value.
 * @note Returns zero before two accepted edges or after signal loss. Otherwise
 * the rounded value is not clamped to RPM_MAX_EVER, so overspeed protection
 * sees actual RPM. Atomic scalar read, allowed on either core after init.
 */
int32_t RPM_getCurrentRPM(const RPM *self);

/**
 * @brief Get the shared RPM controller instance from ECU context.
 * @return Pointer to the global RPM controller instance.
 */
RPM *getRPMInstance(void);

/**
 * @brief Create and initialize the shared RPM controller instance.
 *
 * Call it from core 1: the Hall interrupt is registered for
 * RPM_IRQ_OWNER_CORE, and a call from the other core fails with HAL_ESTATE
 * instead of moving the interrupt. On failure core 1 stays unstarted and stops
 * feeding its watchdog liveness, core 0 records DTC U190C, and the dual-core
 * watchdog resets the ECU. A FreeRTOS task hosting this path must stay pinned
 * to core 1.
 * @return HAL_OK on success, or the RPM initialization error.
 */
hal_status_t RPM_create(void);

#ifdef __cplusplus
}
#endif

#endif
