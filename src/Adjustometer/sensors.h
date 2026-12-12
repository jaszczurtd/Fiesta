
#ifndef T_SENSORS
#define T_SENSORS

#include "../common/adjustometer_feedback.h"
#include "config.h"
#include <libConfig.h>

#include "../common/canDefinitions/canDefinitions.h"
#include <JaszczurHAL.h>

#include "hardwareConfig.h"

#ifdef __cplusplus
extern "C" {
#endif

// in miliseconds, print values into serial
#define DEBUG_UPDATE (250)

/**
 * @brief Initialize the I2C slave interface and default registers.
 */
void initI2C(void);

/**
 * @brief Start the coil excitation and the ADC scan; reset runtime state.
 * @note This module is a project-local G149-like quantity-feedback source for
 * the VP37 control path. A failed start is retried by
 * updateAdjustometerMeasurement().
 */
void initSensors(void);

/** @brief Process a finished scan block on Core0 before publishing feedback. */
void updateAdjustometerMeasurement(void);

/** @brief Read a coherent measurement without ADC or USB I/O.
 * @param out Non-NULL destination; errors leave it unchanged.
 * @return HAL_OK, HAL_EINVAL, or HAL_EAGAIN if the producer keeps updating.
 * @note The frequency-named fields carry the sensor position: rawHz from the
 * newer half of the window, filteredHz from one actuator drive period, both as
 * ADJUSTOMETER_RATIO_BASELINE minus the position; baselineHz is the fixed
 * ADJUSTOMETER_RATIO_BASELINE.
 */
hal_status_t getAdjustometerFeedback(adjustometer_feedback_t *out);
/** @brief Convert and cache the newest voltage/temperature reading on the
 * auxiliary core; without a new reading nothing changes. */
void updateAuxiliarySensors(void);

/**
 * @brief Return the magnitude of the signal's distance from the reference.
 * @return |signal - ADJUSTOMETER_RATIO_BASELINE|, zero on signal loss.
 * @note Diagnostic value; it is not a calibrated mg/stroke value.
 */
int32_t getAdjustometerPulses(void);

/**
 * @brief Return the detected ratio across the stroke direction.
 * @return Counts of the last published window, in the position scale.
 * @note Diagnostic value: the stroke leaves it nearly unchanged, a winding or
 * driver fault moves it.
 */
int32_t getAdjustometerAcross(void);

/**
 * @brief Return the excitation amplitude at the coil end.
 * @return ADC codes of the last published window.
 * @note Diagnostic value for the plausibility limits.
 */
uint32_t getAdjustometerExcitation(void);

/**
 * @brief Return the packed module status bitmask.
 * @return Status register value.
 * @note The flags describe health of the project-local G149-like feedback
 * module, including its G81-like fuel-temperature input.
 */
uint8_t getAdjustometerStatus(void);

/* These are static in firmware; the host tests reach them directly
 * (TESTABLE_STATIC). */
#ifdef UNIT_TEST
/** @brief Excitation outputs A and B; NULL until initSensors() creates them. */
extern hal_pwm_freq_channel_t excitationA;
extern hal_pwm_freq_channel_t excitationB;

/** @brief Read both slow inputs for the auxiliary core; no scan may run. */
void readAuxiliaryInputs(void);
/**
 * @brief Read the filtered supply voltage in tenths of a volt.
 * @return Raw voltage register value.
 */
uint8_t getSupplyVoltageRaw(void);

/**
 * @brief Read the filtered fuel temperature in degrees Celsius.
 * @param out Non-NULL destination in Celsius; errors leave it unchanged.
 * @return HAL_OK, HAL_EINVAL, HAL_EIO or the ADC/conversion error.
 * @note This is the module's G81-like fuel-temperature input.
 */
hal_status_t getFuelTemperatureRaw(int16_t *out);
#endif

/**
 * @brief Check whether a first valid measurement window has been published.
 * @return True from the first valid window on.
 * @note The ECU waits for this state before enabling its N146/G149-like inner
 * loop. The measurement is absolute, so no rest position is needed for it.
 */
bool isAdjustometerReady(void);

#ifdef __cplusplus
}
#endif

#endif
