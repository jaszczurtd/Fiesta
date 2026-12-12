#include "hal/impl/.mock/hal_mock.h"
#include "hal/storage/hal_eeprom.h"
#include "heatedWindshield.h"
#include "sensors.h"
#include "unity.h"

/*
 * heatedWindshield unit tests.
 *
 * Key behavior:
 * - Button is active-low on JH_HW_NODE_HEATED_WINDOW_BUTTON_PIN_IN.
 * - waitingForUnpress prevents repeated toggles while button is held.
 * - F_VOLTS below HEATING_VOLTS_ON blocks enabling; an active window stays on
 * down to HEATING_VOLTS_OFF and is forced off below it.
 * - Runtime auto-disable uses second-based countdown (post-decrement check).
 */

static heatedWindshields hw;

static void setButtonReleased(void) {
  hal_mock_gpio_inject_level(JH_HW_NODE_HEATED_WINDOW_BUTTON_PIN_IN, true);
}

static void setButtonPressed(void) {
  hal_mock_gpio_inject_level(JH_HW_NODE_HEATED_WINDOW_BUTTON_PIN_IN, false);
}

static void enableHeatedWindowByButtonSequence(void) {
  setButtonPressed();
  heatedWindshields_process(&hw);

  setButtonReleased();
  heatedWindshields_process(&hw); /* clears waitingForUnpress */
  heatedWindshields_process(&hw); /* applies output state update path */
}

void setUp(void) {
  hal_mock_set_millis(0);
  hal_i2c_init(4, 5, 400000);
  initI2C();

  heatedWindshields_init(&hw);
  setButtonReleased();
  setGlobalValue(F_VOLTS, 14.0f);
}

void tearDown(void) {}

void test_init_sets_defaults_and_input_mode(void) {
  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
  TEST_ASSERT_FALSE(hw.lastHeatedWindowEnabled);
  TEST_ASSERT_FALSE(hw.waitingForUnpress);
  TEST_ASSERT_EQUAL_INT32(0, hw.heatedWindowsOverallTimer);
  TEST_ASSERT_EQUAL_UINT32(
      HAL_GPIO_INPUT_PULLUP,
      hal_mock_gpio_get_mode(JH_HW_NODE_HEATED_WINDOW_BUTTON_PIN_IN));
}

void test_button_press_enables_heating_when_voltage_ok(void) {
  setButtonPressed();
  heatedWindshields_process(&hw);

  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);
  TEST_ASSERT_TRUE(hw.waitingForUnpress);
  TEST_ASSERT_EQUAL_INT32(HEATED_WINDOWS_TIME * 60,
                          hw.heatedWindowsOverallTimer);
}

void test_waiting_for_unpress_blocks_retrigger_when_button_held(void) {
  setButtonPressed();
  heatedWindshields_process(&hw);
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);
  TEST_ASSERT_TRUE(hw.waitingForUnpress);

  heatedWindshields_process(&hw);
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);
  TEST_ASSERT_TRUE(hw.waitingForUnpress);
}

void test_release_clears_waiting_for_unpress(void) {
  setButtonPressed();
  heatedWindshields_process(&hw);
  TEST_ASSERT_TRUE(hw.waitingForUnpress);

  setButtonReleased();
  heatedWindshields_process(&hw);
  TEST_ASSERT_FALSE(hw.waitingForUnpress);
}

void test_low_voltage_blocks_enable(void) {
  /* Between the thresholds: enough to keep a window on, not to start it. */
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON - 0.1f);
  setButtonPressed();
  heatedWindshields_process(&hw);

  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
  TEST_ASSERT_TRUE(hw.waitingForUnpress);
  TEST_ASSERT_EQUAL_INT32(0, hw.heatedWindowsOverallTimer);
}

void test_low_voltage_forces_disable_when_active(void) {
  enableHeatedWindowByButtonSequence();
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);

  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF - 0.1f);
  heatedWindshields_process(&hw);
  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
  TEST_ASSERT_EQUAL_INT32(0, hw.heatedWindowsOverallTimer);
}

void test_active_window_keeps_heating_down_to_the_off_threshold(void) {
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON);
  enableHeatedWindowByButtonSequence();
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);

  /* The window load pulls the rail between the thresholds. */
  setGlobalValue(F_VOLTS, HEATING_VOLTS_ON - 0.1f);
  heatedWindshields_process(&hw);
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);
  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF);
  heatedWindshields_process(&hw);
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);
  TEST_ASSERT_EQUAL_INT32(HEATED_WINDOWS_TIME * 60,
                          hw.heatedWindowsOverallTimer);

  setGlobalValue(F_VOLTS, HEATING_VOLTS_OFF - 0.05f);
  heatedWindshields_process(&hw);
  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
}

static uint8_t windowOutputs(void) {
  const int frames =
      hal_mock_i2c_get_write_frame_count_bus(JH_HW_NODE_EXPANDER_BUS_INDEX);
  uint8_t latch = 0U;
  if (frames > 0) {
    TEST_ASSERT_EQUAL_INT(
        1, hal_mock_i2c_get_write_frame_bus(JH_HW_NODE_EXPANDER_BUS_INDEX,
                                            frames - 1, &latch, 1));
  }
  const uint8_t mask =
      (uint8_t)((1U << JH_HW_NODE_HEATED_WINDOW_LEFT_PIN_OUT_INDEX) |
                (1U << JH_HW_NODE_HEATED_WINDOW_RIGHT_PIN_OUT_INDEX));
  return latch & mask;
}

void test_low_voltage_switches_the_relays_off_while_the_button_is_held(void) {
  const uint8_t both =
      (uint8_t)((1U << JH_HW_NODE_HEATED_WINDOW_LEFT_PIN_OUT_INDEX) |
                (1U << JH_HW_NODE_HEATED_WINDOW_RIGHT_PIN_OUT_INDEX));
  TEST_ASSERT_TRUE(pcf8574_init());
  setButtonPressed();
  heatedWindshields_process(&hw);
  TEST_ASSERT_EQUAL_HEX8(both, windowOutputs());

  setGlobalValue(F_VOLTS, 12.7f);
  for (int i = 0; i < 100; i++) {
    heatedWindshields_process(&hw);
  }
  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
  TEST_ASSERT_EQUAL_HEX8(0U, windowOutputs());
}

void test_relays_start_only_from_the_on_threshold_when_written(void) {
  TEST_ASSERT_TRUE(pcf8574_init());
  // Requested but not yet written, with the rail between the thresholds.
  hw.heatedWindowEnabled = true;
  hw.heatedWindowsOverallTimer = HEATED_WINDOWS_TIME * 60;
  setGlobalValue(F_VOLTS, 12.9f);
  heatedWindshields_process(&hw);
  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
  TEST_ASSERT_EQUAL_HEX8(0U, windowOutputs());
}

void test_second_press_disables_when_active(void) {
  enableHeatedWindowByButtonSequence();
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);

  setButtonPressed();
  heatedWindshields_process(&hw);
  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
  TEST_ASSERT_TRUE(hw.waitingForUnpress);
}

void test_timer_expiry_disables_heating(void) {
  enableHeatedWindowByButtonSequence();
  TEST_ASSERT_TRUE(hw.heatedWindowEnabled);

  setButtonReleased();
  for (int i = 1; i <= (HEATED_WINDOWS_TIME * 60) + 2; i++) {
    hal_mock_set_millis((uint32_t)(i * 1000));
    heatedWindshields_process(&hw);
  }

  TEST_ASSERT_FALSE(hw.heatedWindowEnabled);
}

int main(void) {
  initSensors();
  hal_eeprom_init(HAL_EEPROM_FLASH, 512, 0);

  UNITY_BEGIN();

  RUN_TEST(test_init_sets_defaults_and_input_mode);
  RUN_TEST(test_button_press_enables_heating_when_voltage_ok);
  RUN_TEST(test_waiting_for_unpress_blocks_retrigger_when_button_held);
  RUN_TEST(test_release_clears_waiting_for_unpress);
  RUN_TEST(test_low_voltage_blocks_enable);
  RUN_TEST(test_low_voltage_forces_disable_when_active);
  RUN_TEST(test_active_window_keeps_heating_down_to_the_off_threshold);
  RUN_TEST(test_low_voltage_switches_the_relays_off_while_the_button_is_held);
  RUN_TEST(test_relays_start_only_from_the_on_threshold_when_written);
  RUN_TEST(test_second_press_disables_when_active);
  RUN_TEST(test_timer_expiry_disables_heating);

  return UNITY_END();
}
