#ifndef T_HARDWARECONFIG
#define T_HARDWARECONFIG

#include <libConfig.h>

// Pins come from the selected assembly of device_tree.json; the code reads
// the JH_HW_* macros of the generated jh_hardware.h directly.

// The ECU is the bus master; the module answers at ADJUSTOMETER_I2C_ADDR.
// hal_i2c_slave_init() starts the default bus 0.
#if JH_HW_BUS_ECU_INDEX != 0
#error "the Adjustometer answers the ECU on I2C bus 0"
#endif

// Both excitation outputs count on one PWM slice, so they share its period
// and stay in exact antiphase.
#if (JH_HW_NODE_EXCITATION_A_PIN_OUT / 2) !=                                   \
    (JH_HW_NODE_EXCITATION_B_PIN_OUT / 2)
#error "the excitation outputs must be the two outputs of one PWM slice"
#endif

// Divider on the monitored coil end: R13 = 10k in series, R16 = 47k to ground,
// so the converter sees 47/57 of the coil end. R17/R18 load the other end
// the same way. The common point reaches the converter undivided.
#define EXCITATION_DIVIDER_NUM 57U
#define EXCITATION_DIVIDER_DEN 47U

#define R_VP37_FUEL_A 2300 // sensor
#define R_VP37_FUEL_B 3300

// Supply voltage divider: R1=47k (high-side), R2=10k (low-side).
// Ratio = (R1+R2)/R2 = 5.7, max measurable ≈ 18.8 V.
#define VDIV_R1_KOHM 47
#define VDIV_R2_KOHM 10

#endif
