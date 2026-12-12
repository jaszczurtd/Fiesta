#pragma once
// Pump fixture of the module's own tests: fake board services with a scripted
// Adjustometer transfer, no ECU sources. The transfer keeps the semantics the
// suite was written against on the I2C mock: a busy bus refuses the transfer,
// a script serves its bytes in order, and an exhausted script serves zeros.
#include "../../fiesta_sensor_helpers.h"
#include "../vp37_internal.h"
#include "hal/impl/.mock/hal_mock.h"
#include "vp37_pump_setup.h"
#include <string.h>

/** @brief A scripted sequence of Adjustometer frames, served byte by byte. */
typedef struct {
  uint8_t bytes[51U * ADJUSTOMETER_FEEDBACK_BYTES];
  int length;
} AdjustometerScript;

static struct {
  uint8_t script[102U * ADJUSTOMETER_FEEDBACK_BYTES];
  int scriptLength;
  int scriptPosition;
  bool busy;
  uint32_t failUs; /* A refused transfer takes this long, like a timeout. */
  int32_t lastQuantityPwm;
  int32_t lastTimingPwm;
  bool stopValveOpen;
} s_vp37Board;

/** @brief Replace the transfer script, like one hal_mock_i2c_inject_rx(). */
static inline void injectAdjustometerBytes(const uint8_t *data, int length) {
  if (length > (int)sizeof(s_vp37Board.script)) {
    length = (int)sizeof(s_vp37Board.script);
  }
  memcpy(s_vp37Board.script, data, (size_t)length);
  s_vp37Board.scriptLength = length;
  s_vp37Board.scriptPosition = 0;
}

/** @brief Refuse every transfer, like a busy I2C bus. */
static inline void vp37AdjustometerTransferBusy(bool busy) {
  s_vp37Board.busy = busy;
}

/** @brief Make each refused transfer advance the clock by @p us. */
static inline void vp37AdjustometerTransferFailUs(uint32_t us) {
  s_vp37Board.failUs = us;
}

static inline hal_status_t vp37FixtureTransfer(uint8_t reg, uint8_t *data,
                                               size_t length) {
  if (reg != ADJUSTOMETER_FEEDBACK_START && reg != ADJUSTOMETER_EXT_REG_START) {
    return HAL_EINVAL;
  }
  if (s_vp37Board.busy) {
    if (s_vp37Board.failUs != 0U) {
      hal_mock_advance_micros(s_vp37Board.failUs);
    }
    return HAL_EBUS;
  }
  /* Feedback scripts omit optional registers. Model their absence without
   * consuming the next scripted fast frame. Explicit extension reads still
   * consume their own byte script. */
  if ((reg == ADJUSTOMETER_EXT_REG_START) &&
      (length == ADJUSTOMETER_TOTAL_REG_COUNT - ADJUSTOMETER_EXT_REG_START)) {
    const size_t prefix = ADJUSTOMETER_FEEDBACK_START - reg;
    memset(data, 0, prefix);
    data += prefix;
    length -= prefix;
  }
  for (size_t i = 0U; i < length; i++) {
    data[i] = (s_vp37Board.scriptPosition < s_vp37Board.scriptLength)
                  ? s_vp37Board.script[s_vp37Board.scriptPosition++]
                  : 0U;
  }
  return HAL_OK;
}

static inline void vp37FixtureWriteQuantity(int32_t command) {
  s_vp37Board.lastQuantityPwm = command;
}
static inline void vp37FixtureWriteTiming(int32_t command) {
  s_vp37Board.lastTimingPwm = command;
}
static inline void vp37FixtureSetStopValveOpen(bool open) {
  s_vp37Board.stopValveOpen = open;
}
static inline bool vp37FixtureStopValveOpen(void) {
  return s_vp37Board.stopValveOpen;
}

/** @brief The fake board services every module test drives the pump with. */
static inline const VP37Callbacks *vp37ModuleCallbacks(void) {
  static const VP37Callbacks callbacks = [] {
    VP37Callbacks value = {};
    value.writeQuantityPwm = vp37FixtureWriteQuantity;
    value.writeTimingPwm = vp37FixtureWriteTiming;
    value.setStopValveOpen = vp37FixtureSetStopValveOpen;
    value.stopValveOpen = vp37FixtureStopValveOpen;
    value.adjustometerTransfer = vp37FixtureTransfer;
    return value;
  }();
  return &callbacks;
}

/** @brief The pump under test; storage owned by the fixture. */
static inline VP37Pump *vp37TestPump(void) {
  static VP37Pump pump;
  return &pump;
}

/** @brief Feed the supply divider the module reads through the HAL ADC.
 * The injected code undoes the converter correction of the target
 * (fiesta_adc_compensate()), so the module reads @p volts back to one code. */
static inline void injectLocalSupplyVoltage(float volts) {
  const float ratio = ((float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_HIGH_OHMS +
                       (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS) /
                      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS;
  const int ideal =
      hal_constrain((int)((volts / ratio) * (4095.0f / 3.3f) + 0.5f), 0, 4095);
  int adc = ideal;
  while ((adc > 0) && (fiesta_adc_compensate(adc) > ideal)) {
    adc--;
  }
  hal_mock_adc_inject(JH_HW_NODE_VP37_PIN_SUPPLY_ADC, adc);
}

static inline void appendAdjRegisterData(AdjustometerScript *script,
                                         int16_t pulseHz, uint8_t voltage,
                                         int16_t fuelTemp, uint8_t status) {
  if (script->length + (int)ADJUSTOMETER_FEEDBACK_BYTES >
      (int)COUNTOF(script->bytes)) {
    return;
  }
  const adjustometer_feedback_t sample =
      vp37TestFeedback(pulseHz, voltage, fuelTemp, status);
  adjustometer_feedback_encode(script->bytes + script->length, &sample, 2U);
  script->length += (int)ADJUSTOMETER_FEEDBACK_BYTES;
}

static inline void appendAdjRegisterDataRepeated(AdjustometerScript *script,
                                                 int count, int16_t pulseHz,
                                                 uint8_t voltage,
                                                 int16_t fuelTemp,
                                                 uint8_t status) {
  for (int i = 0; i < count; i++) {
    appendAdjRegisterData(script, pulseHz, voltage, fuelTemp, status);
  }
}

static inline void injectAdjustometerScript(const AdjustometerScript *script) {
  injectAdjustometerBytes(script->bytes, script->length);
}

/** @brief One feedback frame plus the matching local supply reading. */
static inline void injectAdjRegisterData(int16_t pulseHz, uint8_t voltage,
                                         int16_t fuelTemp, uint8_t status) {
  AdjustometerScript script = {};
  appendAdjRegisterData(&script, pulseHz, voltage, fuelTemp, status);
  injectAdjustometerScript(&script);
  injectLocalSupplyVoltage((float)voltage * 0.1f);
}

#ifdef __cplusplus
/** @brief One versioned fast frame in the transfer script. */
static inline void injectFastAdjustometer(const adjustometer_feedback_t &sample,
                                          uint8_t sequence = 2U) {
  uint8_t frame[ADJUSTOMETER_FEEDBACK_BYTES];
  adjustometer_feedback_encode(frame, &sample, sequence);
  injectAdjustometerBytes(frame, (int)COUNTOF(frame));
}
#endif

/** @brief Common part of setUp(): clock, board state, fresh script. */
static inline void setUpVp37Fixture(void) {
  hal_mock_set_millis(0);
  memset(&s_vp37Board, 0, sizeof(s_vp37Board));
  s_vp37Board.lastQuantityPwm = -1;
  s_vp37Board.lastTimingPwm = -1;
}

/** @brief A calibrated pump ready for VP37_process(). */
static inline void setupPumpForProcessTests(VP37Pump *pump) {
  vp37SetupCalibratedPump(pump, vp37ModuleCallbacks());
  injectLocalSupplyVoltage(14.0f);
}
