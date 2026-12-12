#include "heatedWindshield.h"
#include "ecuContext.h"

//-----------------------------------------------------------------------------
// heated windshield
//-----------------------------------------------------------------------------

void createHeatedWindshields(void) {
  heatedWindshields_init(getHeatedWindshieldsInstance());
}

heatedWindshields *getHeatedWindshieldsInstance(void) {
  return &getECUContext()->windows;
}

/**
 * @brief Read the heated windshield button state.
 * @return True when the button input is active, otherwise false.
 */
static bool heatedWindshields_isHeatedButtonPressed(heatedWindshields *self) {
  (void)self;
  return hal_gpio_read(JH_HW_NODE_HEATED_WINDOW_BUTTON_PIN_IN);
}

/**
 * @brief Clear heated windshield state and timers.
 */
static void heatedWindshields_disableHeatedWindows(heatedWindshields *self) {
  self->heatedWindowEnabled = false;
  self->lastHeatedWindowEnabled = !self->heatedWindowEnabled;
  self->heatedWindowsOverallTimer = 0;
  self->lastHeatedWindowsSecond = 0;
}

void heatedWindshields_heatedWindow(heatedWindshields *self, bool enable,
                                    int32_t side) {
  (void)self;
  pcf8574_write((uint8_t)side, enable);
}

void heatedWindshields_init(heatedWindshields *self) {
  hal_gpio_set_mode(JH_HW_NODE_HEATED_WINDOW_BUTTON_PIN_IN,
                    HAL_GPIO_INPUT_PULLUP);

  self->heatedWindowEnabled = false;
  self->lastHeatedWindowEnabled = false;
  self->waitingForUnpress = false;

  self->heatedWindowsOverallTimer = 0;
  self->lastHeatedWindowsSecond = 0;
}

bool heatedWindshields_isHeatedWindowEnabled(const heatedWindshields *self) {
  return self->heatedWindowEnabled;
}

/**
 * @brief Write the relays when the requested state differs from the written
 * one.
 * @note Relays that are off start only from HEATING_VOLTS_ON, checked here,
 * when they are written: the supply may have fallen since the press.
 */
static void heatedWindshields_applyOutputs(heatedWindshields *self) {
  if (self->heatedWindowEnabled && !self->lastHeatedWindowEnabled &&
      !supplyAllowsHeating(false)) {
    heatedWindshields_disableHeatedWindows(self);
    deb("voltage too low to enable heated windshield");
  }
  if (self->heatedWindowEnabled != self->lastHeatedWindowEnabled) {
    self->lastHeatedWindowEnabled = self->heatedWindowEnabled;
    heatedWindshields_heatedWindow(self, self->heatedWindowEnabled,
                                   JH_HW_NODE_HEATED_WINDOW_LEFT_PIN_OUT_INDEX);
    heatedWindshields_heatedWindow(
        self, self->heatedWindowEnabled,
        JH_HW_NODE_HEATED_WINDOW_RIGHT_PIN_OUT_INDEX);
  }
}

void heatedWindshields_process(heatedWindshields *self) {
  // A low supply ends the heating whatever the button does; the relays are
  // written below, also while the button is still held.
  if (heatedWindshields_isHeatedWindowEnabled(self) &&
      !supplyAllowsHeating(true)) {
    heatedWindshields_disableHeatedWindows(self);
  }

  if (self->waitingForUnpress) {
    if (heatedWindshields_isHeatedButtonPressed(self)) {
      self->waitingForUnpress = false;
    }
  } else if (!heatedWindshields_isHeatedButtonPressed(self)) {
    // The button is active low: a press toggles once until it is released.
    self->waitingForUnpress = true;
    if (heatedWindshields_isHeatedWindowEnabled(self)) {
      heatedWindshields_disableHeatedWindows(self);
      deb("disable heated windshield");
    } else if (!supplyAllowsHeating(false)) {
      deb("voltage too low to enable heated windshield");
    } else {
      self->heatedWindowsOverallTimer = (HEATED_WINDOWS_TIME * 60);
      self->lastHeatedWindowsSecond = hal_get_seconds();
      self->heatedWindowEnabled = true;
      deb("enable heated windshield");
    }
  } else if (heatedWindshields_isHeatedWindowEnabled(self) &&
             (self->lastHeatedWindowsSecond != hal_get_seconds())) {
    self->lastHeatedWindowsSecond = hal_get_seconds();
    if (self->heatedWindowsOverallTimer-- <= 0) {
      heatedWindshields_disableHeatedWindows(self);
    }
  } else {
    // Nothing changed this call.
  }

  heatedWindshields_applyOutputs(self);
}

void heatedWindshields_showDebug(heatedWindshields *self) {
  deb("heatedWindshields enabled:%d", self->heatedWindowEnabled);
}
