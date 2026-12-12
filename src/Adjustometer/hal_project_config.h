#pragma once

/**
 * @file hal_project_config.h
 * @brief JaszczurHAL module configuration for the Adjustometer project.
 *
 * Opt-in model (HAL >= 1.6.0): only HAL_ENABLE_* modules listed here are
 * compiled in. Core APIs (GPIO, ADC, timer, micros/millis, watchdog,
 * soft_timer, debug) are always available.
 */

/* ── Modules used by Adjustometer ────────────────────────────────────── */

#define HAL_ENABLE_I2C_SLAVE /* I2C slave register map - ECU link  */
// cppcheck-suppress misra-c2012-2.5 ; DR-013: build-system macro
#define HAL_ENABLE_I2C_SLAVE_SNAPSHOT
#define HAL_ENABLE_RGB_LED /* NeoPixel status LED                */
// cppcheck-suppress misra-c2012-2.5 ; DR-013: build-system macro
#define HAL_ENABLE_APP_TASK1
#define HAL_I2C_SLAVE_REG_MAP_SIZE 64U
/* Debug may drop output instead of delaying the auxiliary core. */
#define HAL_USB_CDC_WRITE_TIMEOUT_MS 0U

/* Native RP system stacks, in bytes. */
// cppcheck-suppress misra-c2012-2.5 ; DR-013: build-system macro
#define HAL_RP_CORE0_STACK_SIZE 4096u
// cppcheck-suppress misra-c2012-2.5 ; DR-013: build-system macro
#define HAL_RP_CORE1_STACK_SIZE 4096u

#define HAL_ENABLE_ADC_SCAN /* coil ends and auxiliary inputs      */
#define HAL_ENABLE_PWM_FREQ /* antiphase coil excitation            */
