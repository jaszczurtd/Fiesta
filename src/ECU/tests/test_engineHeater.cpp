#include "engineFan.h"
#include "engineHeater.h"
#include "glowPlugs.h"
#include "hal/impl/.mock/hal_mock.h"
#include "hal/storage/hal_eeprom.h"
#include "sensors.h"
#include "unity.h"

#include <string.h>

/*
 * engineHeater unit tests.
 *
 * Relevant constants (config.h / canDefinitions.h):
 *   TEMP_HEATER_STOP       =  80   heater off above this coolant temp
 *   HEATING_VOLTS_ON       = 13.2  an idle heater starts from this voltage
 *   HEATING_VOLTS_OFF      = 12.8  a running heater stops below it
 *   RPM_MIN                = 350   heater off when engine stopped
 *
 * Heater Hi/Lo selection when all conditions allow heating:
 *   coolant <= (int)(80 / 1.5) = 53  -> both Lo and Hi enabled
 *   coolant in (53, 80]             -> Lo only
 *
 * The heater state is not exposed via a public getter.  We observe it
 * through engineHeater::showDebug() which produces:
 *   "heaterStatus: loEnabled:<0|1> hiEnabled:<0|1>"
 * and capture it with hal_mock_deb_last_line().
 */

/* Helper: run process() then showDebug(), return true if lo heater is on */
static bool heaterLoOn(engineHeater *h) {
  engineHeater_process(h);
  engineHeater_showDebug(h);
  return strstr(hal_mock_deb_last_line(), "loEnabled:1") != NULL;
}

/* Helper: return true if hi heater is on (call after heaterLoOn or showDebug)
 */
static bool heaterHiOn(engineHeater *h) {
  engineHeater_process(h);
  engineHeater_showDebug(h);
  return strstr(hal_mock_deb_last_line(), "hiEnabled:1") != NULL;
}

static engineHeater eheater;

void setUp(void) {
  hal_mock_set_millis(0);
  hal_i2c_init(4, 5, 400000);
  initI2C();
  /* Default: conditions that allow the heater to run */
  setGlobalValue(F_COOLANT_TEMP, 30.0f);        /* cold, below stop temp */
  setGlobalValue(F_VOLTS, 14.0f);               /* good voltage */
  setGlobalValue(F_RPM, (float)(RPM_MIN + 10)); /* engine running */

  /* Reset singleton states so fan and glow plugs start disabled */
  engineFan_init(getFanInstance());
  glowPlugs_init(getGlowPlugsInstance());
  engineHeater_init(&eheater);
}

void tearDown(void) {}

// ── Off-conditions
// ────────────────────────────────────────────────────────────

void test_heater_off_above_stop_temp(void) {
  setGlobalValue(F_COOLANT_TEMP, (float)(TEMP_HEATER_STOP + 1));
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_heater_lo_on_at_stop_temp_boundary(void) {
  /* condition is strict >, so exactly TEMP_HEATER_STOP still allows Lo */
  setGlobalValue(F_COOLANT_TEMP, (float)TEMP_HEATER_STOP);
  engineHeater_process(&eheater);
  engineHeater_showDebug(&eheater);
  const char *dbg = hal_mock_deb_last_line();
  TEST_ASSERT_NOT_NULL(strstr(dbg, "loEnabled:1"));
  TEST_ASSERT_NOT_NULL(strstr(dbg, "hiEnabled:0"));
}

void test_heater_off_low_voltage(void) {
  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF - 0.5f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_heater_starts_only_from_the_on_threshold(void) {
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON - 0.05f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));

  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
}

void test_heater_keeps_running_down_to_the_off_threshold(void) {
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_TRUE(eheater.heaterHiEnabled);

  /* Its own load pulls the rail between the thresholds: it stays on. */
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON - 0.05f);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_TRUE(eheater.heaterHiEnabled);

  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF - 0.05f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);

  /* Recovering back above the off threshold is not enough to restart it. */
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON - 0.05f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
}

void test_lo_only_heater_keeps_running_down_to_the_off_threshold(void) {
  setGlobalValue(F_COOLANT_TEMP, 60.0f);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);

  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF - 0.05f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_hi_joining_a_running_lo_needs_the_on_threshold(void) {
  setGlobalValue(F_COOLANT_TEMP, 60.0f);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);

  // Colder coolant asks for Hi too, but the rail sits between the
  // thresholds: Lo keeps running, Hi does not start.
  setGlobalValue(F_COOLANT_TEMP, 45.0f);
  setGlobalValue(F_VOLTS, 12.9f);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);

  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_TRUE(eheater.heaterHiEnabled);
}

void test_heater_stopped_by_another_condition_needs_the_on_threshold(void) {
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));

  setGlobalValue(F_RPM, 0.0f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));

  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF);
  setGlobalValue(F_RPM, (float)(RPM_MIN + 10));
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_heater_off_engine_stopped(void) {
  setGlobalValue(F_RPM, 0.0f);
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_heater_on_rpm_at_min_boundary(void) {
  /* strict < check: RPM == RPM_MIN still allows heating */
  setGlobalValue(F_RPM, (float)RPM_MIN);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
}

void test_heater_off_rpm_below_min_boundary(void) {
  setGlobalValue(F_RPM, (float)(RPM_MIN - 1));
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_heater_off_when_fan_is_on(void) {
  /*
   * Enable fan via high intake-air temp (air path avoids crossing
   * TEMP_FAN_START 102 which would exceed TEMP_HEATER_STOP 80 on coolant).
   */
  setGlobalValue(F_INTAKE_TEMP, (float)(AIR_TEMP_FAN_START + 1));
  setGlobalValue(F_COOLANT_TEMP, 30.0f); /* valid, below FAN_START */
  engineFan_process(getFanInstance());   /* turns fan on by air reason */
  TEST_ASSERT_TRUE(engineFan_isFanEnabled(getFanInstance()));

  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
}

void test_heater_off_when_glow_plugs_active(void) {
  TEST_ASSERT_TRUE(pcf8574_init());
  setGlobalValue(F_COOLANT_TEMP, -10.0f);
  glowPlugs *glow = getGlowPlugsInstance();
  glowPlugs_initGlowPlugsTime(glow, -10.0f);
  glowPlugs_process(
      glow); /* Start the after-start countdown at the same time. */
  const int32_t ticks = glow->glowPlugsTime;
  TEST_ASSERT_TRUE(glowPlugs_isGlowPlugsHeating(glow));
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));

  for (int32_t tick = 1; tick <= ticks; ++tick) {
    hal_mock_set_millis((uint32_t)tick * 1000u);
    glowPlugs_process(glow);
  }

  /* Zero is the final active tick; the relay is switched off on the next one.
   */
  TEST_ASSERT_EQUAL_INT32(0, glow->glowPlugsTime);
  const uint8_t glowMask = (uint8_t)(1u << JH_HW_NODE_GLOW_PLUGS_PIN_OUT_INDEX);
  uint8_t latch = 0;
  const int lastFrame =
      hal_mock_i2c_get_write_frame_count_bus(JH_HW_NODE_EXPANDER_BUS_INDEX) - 1;
  TEST_ASSERT_EQUAL_INT(
      1, hal_mock_i2c_get_write_frame_bus(JH_HW_NODE_EXPANDER_BUS_INDEX,
                                          lastFrame, &latch, 1));
  TEST_ASSERT_BITS_HIGH(glowMask, latch);
  TEST_ASSERT_TRUE(glowPlugs_isGlowPlugsHeating(glow));
  TEST_ASSERT_FALSE(heaterLoOn(&eheater));
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);

  hal_mock_i2c_reset_write_log_bus(JH_HW_NODE_EXPANDER_BUS_INDEX);
  hal_mock_set_millis((uint32_t)(ticks + 1) * 1000u);
  glowPlugs_process(glow);
  TEST_ASSERT_FALSE(glowPlugs_isGlowPlugsHeating(glow));
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
  TEST_ASSERT_TRUE(eheater.heaterHiEnabled);

  /* Every latch write must have the glow relay off before enabling heaters. */
  const uint8_t heaterMask =
      (uint8_t)((1u << JH_HW_NODE_HEATER_HI_PIN_OUT_INDEX) |
                (1u << JH_HW_NODE_HEATER_LO_PIN_OUT_INDEX));
  const int frames =
      hal_mock_i2c_get_write_frame_count_bus(JH_HW_NODE_EXPANDER_BUS_INDEX);
  TEST_ASSERT_GREATER_THAN_INT(0, frames);
  for (int i = 0; i < frames; ++i) {
    TEST_ASSERT_EQUAL_INT(1, hal_mock_i2c_get_write_frame_bus(
                                 JH_HW_NODE_EXPANDER_BUS_INDEX, i, &latch, 1));
    TEST_ASSERT_BITS_LOW(glowMask, latch);
  }
  TEST_ASSERT_BITS_HIGH(heaterMask, latch);
}

// ── On-conditions and Hi/Lo selection ────────────────────────────────────────

void test_heater_lo_on_normal_cold_conditions(void) {
  /* 30°C: <= 53 -> both lo and hi should be on */
  setGlobalValue(F_COOLANT_TEMP, 30.0f);
  TEST_ASSERT_TRUE(heaterLoOn(&eheater));
}

void test_heater_hi_on_very_cold_coolant(void) {
  /* coolant <= (int)(80/1.5) = 53 -> hi also enabled */
  setGlobalValue(F_COOLANT_TEMP, 30.0f);
  TEST_ASSERT_TRUE(heaterHiOn(&eheater));
}

void test_heater_lo_only_when_moderately_cold(void) {
  /*
   * 60°C > 53 but <= 80 -> lo enabled, hi disabled.
   * We need two separate calls because heaterLoOn / heaterHiOn each
   * call process() - call process() once and then check the debug line.
   */
  setGlobalValue(F_COOLANT_TEMP, 60.0f);
  engineHeater_process(&eheater);
  engineHeater_showDebug(&eheater);
  const char *dbg = hal_mock_deb_last_line();
  TEST_ASSERT_NOT_NULL(strstr(dbg, "loEnabled:1"));
  TEST_ASSERT_NOT_NULL(strstr(dbg, "hiEnabled:0"));
}

void test_heater_hi_boundary_exactly_at_split(void) {
  /*
   * (int)(80 / 1.5f) = 53.  At coolant == 53: condition is <= 53 -> hi on.
   * At coolant == 54: condition fails -> hi off.
   */
  setGlobalValue(F_COOLANT_TEMP, 53.0f);
  engineHeater_process(&eheater);
  engineHeater_showDebug(&eheater);
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(), "hiEnabled:1"));

  engineHeater_init(
      &eheater); /* reset lastHeater flags so next process() writes again */
  setGlobalValue(F_COOLANT_TEMP, 54.0f);
  engineHeater_process(&eheater);
  engineHeater_showDebug(&eheater);
  TEST_ASSERT_NOT_NULL(strstr(hal_mock_deb_last_line(), "hiEnabled:0"));
}

void test_heater_state_switches_from_hi_lo_to_lo_only(void) {
  setGlobalValue(F_COOLANT_TEMP, 30.0f);
  engineHeater_process(&eheater);
  TEST_ASSERT_TRUE(eheater.heaterHiEnabled);
  TEST_ASSERT_TRUE(eheater.heaterLoEnabled);

  setGlobalValue(F_COOLANT_TEMP, 60.0f);
  engineHeater_process(&eheater);
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);
  TEST_ASSERT_TRUE(eheater.heaterLoEnabled);
}

void test_heater_state_disables_when_conditions_fail(void) {
  setGlobalValue(F_COOLANT_TEMP, 30.0f);
  engineHeater_process(&eheater);
  TEST_ASSERT_TRUE(eheater.heaterLoEnabled);
  TEST_ASSERT_TRUE(eheater.heaterHiEnabled);

  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF - 0.5f);
  engineHeater_process(&eheater);
  TEST_ASSERT_FALSE(eheater.heaterHiEnabled);
  TEST_ASSERT_FALSE(eheater.heaterLoEnabled);
}

// ── main
// ──────────────────────────────────────────────────────────────────────

int main(void) {
  initSensors();
  hal_eeprom_init(HAL_EEPROM_FLASH, 512, 0);

  UNITY_BEGIN();

  RUN_TEST(test_heater_off_above_stop_temp);
  RUN_TEST(test_heater_lo_on_at_stop_temp_boundary);
  RUN_TEST(test_heater_off_low_voltage);
  RUN_TEST(test_heater_starts_only_from_the_on_threshold);
  RUN_TEST(test_heater_keeps_running_down_to_the_off_threshold);
  RUN_TEST(test_lo_only_heater_keeps_running_down_to_the_off_threshold);
  RUN_TEST(test_hi_joining_a_running_lo_needs_the_on_threshold);
  RUN_TEST(test_heater_stopped_by_another_condition_needs_the_on_threshold);
  RUN_TEST(test_heater_off_engine_stopped);
  RUN_TEST(test_heater_on_rpm_at_min_boundary);
  RUN_TEST(test_heater_off_rpm_below_min_boundary);
  RUN_TEST(test_heater_off_when_fan_is_on);
  RUN_TEST(test_heater_off_when_glow_plugs_active);
  RUN_TEST(test_heater_lo_on_normal_cold_conditions);
  RUN_TEST(test_heater_hi_on_very_cold_coolant);
  RUN_TEST(test_heater_lo_only_when_moderately_cold);
  RUN_TEST(test_heater_hi_boundary_exactly_at_split);
  RUN_TEST(test_heater_state_switches_from_hi_lo_to_lo_only);
  RUN_TEST(test_heater_state_disables_when_conditions_fail);

  return UNITY_END();
}
