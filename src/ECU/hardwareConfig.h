#ifndef T_HARDWARECONFIG
#define T_HARDWARECONFIG

#include "../common/adjustometer_protocol.h"
#include "../common/vp37/vp37_config.h"
#include <libConfig.h>

#ifdef VP37
// 130 Hz: the current ripple at this frequency keeps the actuator free of
// the upper end stop and static friction on descents (bench, 2026-09-16);
#include "../common/vp37_drive_config.h"
#define TURBO_PWM_FREQUENCY_HZ 300
#define ANGLE_PWM_FREQUENCY_HZ VP37_TIMING_PWM_FREQUENCY_HZ
#else
#ifndef VP37_PWM_FREQUENCY_HZ
#define VP37_PWM_FREQUENCY_HZ 300
#endif
#define TURBO_PWM_FREQUENCY_HZ 300
#define ANGLE_PWM_FREQUENCY_HZ 300
#endif

// RP flash-backed EEPROM emulation size used by ECU module.
#define ECU_EEPROM_SIZE_BYTES HAL_RP_FLASH_EEPROM_SIZE

#define PWM_WRITE_RESOLUTION VP37_PWM_WRITE_RESOLUTION
#define PWM_RESOLUTION VP37_PWM_RESOLUTION

// Pins, buses and addresses come from the selected assembly of
// device_tree.json (rp2350-plus by default, rp2040-plus on the same PCB); the
// code reads the JH_HW_* macros of the generated jh_hardware.h directly.

// The Adjustometer has the i2c bus to itself; the PCF8574 expander runs on
// i2cExpander at the 100 kHz of its rating, which its binding enforces.
#if JH_HW_NODE_ADJUSTOMETER_BUS_INDEX != JH_HW_BUS_I2C_INDEX
#error "the Adjustometer belongs on the i2c bus of device_tree.json"
#endif
#if JH_HW_NODE_EXPANDER_BUS_INDEX != JH_HW_BUS_I2C_EXPANDER_INDEX
#error "the expander belongs on the i2cExpander bus of device_tree.json"
#endif
#if JH_HW_BUS_I2C_INDEX == JH_HW_BUS_I2C_EXPANDER_INDEX
#error "the Adjustometer and the expander need separate I2C controllers"
#endif
// The Adjustometer firmware answers at the address of its protocol header.
#if JH_HW_NODE_ADJUSTOMETER_ADDRESS != ADJUSTOMETER_I2C_ADDR
#error                                                                         \
    "device_tree.json and adjustometer_protocol.h disagree on the Adjustometer address"
#endif

// 4051 inputs assignments
#define HC4051_I_COOLANT_TEMP 0
#define HC4051_I_OIL_TEMP 1
#define HC4051_I_THROTTLE_POS 2
#define HC4051_I_AIR_TEMP 3
#define HC4051_I_FUEL_LEVEL 4
#define HC4051_I_BAR_PRESSURE 5
// 6 not used ATM
// 7 not used ATM

// real values (resistance) for temperature (coolant/oil) measurement

#define R_TEMP_A 1506 // sensor
#define R_TEMP_B 1500

// Intake air sensor at 21 C [Ohm]. Bench 2026-12-07 (PCB3, ADC_VREF on the
// pull-up rail): 5050 read 16 C beside the coolant, oil and fuel sensors at
// 19.5 C; 5740 puts it there, so the sensor should measure about 6.1 kOhm.
#define R_TEMP_AIR_A 5740
#define R_TEMP_AIR_B 4700

// dividers - analog reads
#define DIVIDER_PRESSURE_BAR 955

#endif
