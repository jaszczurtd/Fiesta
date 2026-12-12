#pragma once

/**
 * @file vp37_hal_config.h
 * @brief HAL settings every firmware driving the VP37 module needs.
 *
 * Included from the board's hal_project_config.h, before hal_config.h applies
 * its defaults. vp37_adjustometer.c stops the build when the bound is missing.
 */

/* Bound failed feedback transfers. The read phase of the 48-byte frame takes
 * about 1.35 ms at 400 kHz with the Adjustometer's clock stretching, and the
 * bench saw whole transfers of up to about 2.05 ms; 4 ms per phase leaves
 * about 2 ms for a late slave. */
#define HAL_RP_I2C_TIMEOUT_US 4000U
