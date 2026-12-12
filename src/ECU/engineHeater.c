#include "engineHeater.h"
#include "ecuContext.h"
#include "glowPlugs.h"

//-----------------------------------------------------------------------------
// engine heater
//-----------------------------------------------------------------------------

void createHeater(void) { engineHeater_init(getHeaterInstance()); }

engineHeater *getHeaterInstance(void) { return &getECUContext()->heater; }

void engineHeater_init(engineHeater *self) {
  self->heaterLoEnabled = self->heaterHiEnabled = self->lastHeaterLoEnabled =
      self->lastHeaterHiEnabled = false;
}

void engineHeater_heater(engineHeater *self, bool enable, int32_t level) {
  (void)self;
  pcf8574_write((uint8_t)level, enable);
}

void engineHeater_process(engineHeater *self) {
  float coolant = getGlobalValue(F_COOLANT_TEMP);
  int32_t engineRPM = (int32_t)getGlobalValue(F_RPM);
  const int16_t heaterStop = ecuParamsHeaterStop();

  bool wantLo = false;
  bool wantHi = false;
  if (!(coolant > heaterStop || engineFan_isFanEnabled(getFanInstance()) ||
        glowPlugs_isGlowPlugsHeating(getGlowPlugsInstance()) ||
        engineRPM < RPM_MIN)) {
    wantLo = true;
    wantHi = coolant <= (float)heaterStop / 1.5f;
  }
  // Each relay on its own: one that heats keeps going down to
  // HEATING_VOLTS_OFF, one that is off starts only from HEATING_VOLTS_ON,
  // also while the other one already heats.
  self->heaterLoEnabled = wantLo && supplyAllowsHeating(self->heaterLoEnabled);
  self->heaterHiEnabled = wantHi && supplyAllowsHeating(self->heaterHiEnabled);

  if (self->lastHeaterHiEnabled != self->heaterHiEnabled) {
    engineHeater_heater(self, self->heaterHiEnabled,
                        JH_HW_NODE_HEATER_HI_PIN_OUT_INDEX);
    self->lastHeaterHiEnabled = self->heaterHiEnabled;
  }
  if (self->lastHeaterLoEnabled != self->heaterLoEnabled) {
    engineHeater_heater(self, self->heaterLoEnabled,
                        JH_HW_NODE_HEATER_LO_PIN_OUT_INDEX);
    self->lastHeaterLoEnabled = self->heaterLoEnabled;
  }
}

void engineHeater_showDebug(engineHeater *self) {
  deb("heaterStatus: loEnabled:%d hiEnabled:%d", self->heaterLoEnabled,
      self->heaterHiEnabled);
}
