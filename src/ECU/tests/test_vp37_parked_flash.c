#include "../../common/tests/hal_mock_c_bridge.h"
#include "../../common/vp37/tests/vp37_pump_setup.h"
#include "ecuContext.h"
#include "sensors.h"
#include "unity.h"
#include "vp37_adapter.h"
#include <hal/storage/hal_eeprom.h>
#include <hal/storage/hal_kv.h>

static VP37Pump *pump;
static uint8_t expander;
static bool core1Available;
static bool feedbackValid;
static bool injectMotion;
static bool testRuns;
static bool testDrivesDemand;

/* The functional tests are not linked here; these replace the weak stubs. */
bool testsRunning(void) { return testRuns; }
bool testsDrivingDemand(void) { return testRuns && testDrivesDemand; }
static bool moveDuringFeedback;
static bool moveOnOpenRead;
static unsigned writes;
static unsigned calibrationAttempts;

void __real_hal_delay_us(uint32_t us);
void __wrap_hal_delay_us(uint32_t us) {
  __real_hal_delay_us(us);
  if (core1Available) {
    (void)vp37AdapterControlOwnsPump(pump);
  }
}

hal_status_t __wrap_hal_i2c_write_byte_bus_ex(uint8_t bus,
                                              hal_i2c_address_t address,
                                              uint8_t byte, bool *ok) {
  TEST_ASSERT_EQUAL_UINT8(JH_HW_NODE_EXPANDER_BUS_INDEX, bus);
  TEST_ASSERT_EQUAL_UINT16(JH_HW_NODE_EXPANDER_ADDRESS, address);
  expander = byte;
  if (ok != NULL) {
    *ok = true;
  }
  return HAL_OK;
}

hal_status_t __wrap_hal_i2c_read_byte_bus_ex(uint8_t bus,
                                             hal_i2c_address_t address,
                                             uint8_t *byte) {
  TEST_ASSERT_EQUAL_UINT8(JH_HW_NODE_EXPANDER_BUS_INDEX, bus);
  TEST_ASSERT_EQUAL_UINT16(JH_HW_NODE_EXPANDER_ADDRESS, address);
  *byte = expander;
  if (moveOnOpenRead && (expander & (1U << JH_HW_NODE_VP37_PIN_ENABLE_INDEX))) {
    moveOnOpenRead = false;
    RPM_interrupt(getRPMInstance());
  }
  return HAL_OK;
}

static hal_status_t feedback(uint8_t reg, uint8_t *data, size_t len) {
  if (!feedbackValid || reg != ADJUSTOMETER_EXT_REG_START ||
      len != ADJUSTOMETER_TOTAL_REG_COUNT - ADJUSTOMETER_EXT_REG_START) {
    return HAL_EBUS;
  }
  memset(data, 0, len);
  if (moveDuringFeedback) {
    moveDuringFeedback = false;
    RPM_interrupt(getRPMInstance());
  }
  const adjustometer_feedback_t sample = vp37TestFeedback(0, 140, 20, 0);
  adjustometer_feedback_encode(&data[ADJUSTOMETER_FEEDBACK_START - reg],
                               &sample, 2);
  return HAL_OK;
}

void setUp(void) {
  vp37AdapterGiveToControlForTest();
  fiesta_test_set_millis(1000u);
  // The board measures a 14 V rail: the supply check follows the ECU divider
  // alone, so a fixture without it never hands the pump back.
  const float ratio = ((float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_HIGH_OHMS +
                       (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS) /
                      (float)JH_HW_NODE_VP37_PROP_SUPPLY_DIVIDER_LOW_OHMS;
  fiesta_test_adc_inject(JH_HW_NODE_VP37_PIN_SUPPLY_ADC,
                         (int)(((14.0f / ratio) * 4095.0f / 3.3f) + 0.5f));
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());
  initSensors();
  initI2C();
  dtcManagerInit();
  pump = &getECUContext()->injectionPump;
  VP37Callbacks callbacks = *vp37AdapterCallbacks();
  callbacks.adjustometerTransfer = feedback;
  vp37SetupCalibratedPump(pump, &callbacks);
  pump->adjustometer.last.baselineHz = VP37_TEST_BASELINE_HZ;
  pump->demand.atRest = true;
  pump->output.lastPWMval = 0;
  core1Available = true;
  feedbackValid = true;
  injectMotion = false;
  testRuns = false;
  testDrivesDemand = false;
  moveDuringFeedback = false;
  moveOnOpenRead = false;
  writes = 0;
  calibrationAttempts = 0;
  VP37_setStopValveOpen(pump, true);
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
}

void tearDown(void) {
  (void)hal_eeprom_set_progress_callback(NULL, NULL);
  hal_pid_controller_destroy(pump->pid.controller);
  pump->pid.controller = NULL;
  vp37AdapterResetForTest();
}

static hal_status_t store(const void *user) {
  (void)user;
  ++writes;
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));
  TEST_ASSERT_EQUAL_INT32(0, pump->output.lastPWMval);
  TEST_ASSERT_FALSE(ecuPersistenceControlActive());
  if (injectMotion) {
    RPM_interrupt(getRPMInstance());
    __real_hal_delay_us(600000U);
  }
  return HAL_OK;
}

static void test_park_closes_before_flash_and_restores_the_idle_pump(void) {
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_EQUAL_UINT(1, writes);
  TEST_ASSERT_TRUE(VP37_isReady(pump));
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  TEST_ASSERT_TRUE(ecuPersistenceControlActive());
}

static void test_no_flash_with_demand_or_without_core1_ack(void) {
  pump->output.lastPWMval = 1;
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterExecuteParked(store, NULL));
  pump->output.lastPWMval = 0;
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandNormalized(pump, 1000U));
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setPositionDemandNormalized(pump, 0U));
  core1Available = false;
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
  TEST_ASSERT_EQUAL_UINT(0, writes);
}

/* A test that leaves the demand alone, such as the storage test itself, does
 * not hold the pump: the write parks it as usual. A test that moves the
 * actuator keeps the flash closed. */
static void test_only_a_test_that_drives_the_demand_blocks_the_write(void) {
  testRuns = true;
  testDrivesDemand = false;
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_EQUAL_UINT(1, writes);
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));

  testDrivesDemand = true;
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_EQUAL_UINT(1, writes);
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
  TEST_ASSERT_TRUE(vp37AdapterControlOwnsPump(pump));
}

static void test_motion_during_storage_leaves_the_valve_closed(void) {
  injectMotion = true;
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_EQUAL_UINT(1, writes);
  TEST_ASSERT_FALSE(VP37_isReady(pump));
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
}

static void test_feedback_lost_during_storage_leaves_the_valve_closed(void) {
  feedbackValid = false;
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_EQUAL_UINT(1, writes);
  TEST_ASSERT_FALSE(VP37_isReady(pump));
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
}

static void test_late_hall_edge_keeps_the_parked_pump_stopped(void) {
  moveDuringFeedback = true;
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_FALSE(moveDuringFeedback);
  TEST_ASSERT_FALSE(VP37_isReady(pump));
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
}

static void test_hall_edge_during_open_readback_withdraws_the_request(void) {
  moveOnOpenRead = true;
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterExecuteParked(store, NULL));
  TEST_ASSERT_FALSE(moveOnOpenRead);
  TEST_ASSERT_FALSE(VP37_isReady(pump));
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
}

/* RPM_TIMEOUT_MAX_US of rpm.c: no edge for this long is a standing shaft. */
#define ENGINE_STOP_US 500000U

static VP37InitStatus
probeCalibrationHandover(VP37Pump *self,
                         const VP37CalibrationStorage *storage) {
  ++calibrationAttempts;
  self->callbacks.setStopValveOpen(false);
  TEST_ASSERT_TRUE(storage->calibrationPermitted());
  self->callbacks.setStopValveOpen(true);
  return self->callbacks.stopValveOpen() ? VP37_INIT_OK
                                         : VP37_INIT_CALIBRATION_INTERRUPTED;
}

static void test_forced_handover_keeps_fuel_off_until_shaft_stops(void) {
  vp37AdapterSetInitForTest(probeCalibrationHandover);
  RPM_interrupt(getRPMInstance());
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterRequestCalibration());
  TEST_ASSERT_EQUAL_UINT8(0U,
                          expander & (1U << JH_HW_NODE_VP37_PIN_ENABLE_INDEX));
  TEST_ASSERT_FALSE(vp37AdapterControlOwnsPump(pump));
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_UINT(1, calibrationAttempts);
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
  uint32_t lastEdgeUs = 0U;
  for (unsigned i = 0; i < 10; ++i) {
    hal_delay_ms(200U);
    RPM_interrupt(getRPMInstance());
    lastEdgeUs = hal_micros();
    vp37AdapterService(pump);
  }
  // Core 0 reads on between the attempts, which takes time of its own; the
  // repeat is due once the shaft has stood for the stop time of rpm.c.
  const uint32_t sinceEdgeUs = hal_micros() - lastEdgeUs;
  TEST_ASSERT_LESS_THAN_UINT32(ENGINE_STOP_US - 1U, sinceEdgeUs);
  __real_hal_delay_us(ENGINE_STOP_US - 1U - sinceEdgeUs);
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_UINT(1, calibrationAttempts);
  TEST_ASSERT_FALSE(VP37_isStopValveOpen(pump));
  __real_hal_delay_us(1U);
  vp37AdapterService(pump);
  TEST_ASSERT_EQUAL_UINT(2, calibrationAttempts);
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
}

static void checkFlashOutputs(void *user) {
  (void)user;
  ++writes;
  TEST_ASSERT_EQUAL_UINT8(0U,
                          expander & (1U << JH_HW_NODE_VP37_PIN_ENABLE_INDEX));
  TEST_ASSERT_EQUAL_INT32(0, pump->output.lastPWMval);
  TEST_ASSERT_FALSE(ecuPersistenceControlActive());
}

static void test_full_bank_clear_never_reaches_flash_with_live_outputs(void) {
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_eeprom_init(HAL_EEPROM_FLASH, 8192U, 0U));
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_init_ex(0U, 8192U));
  const VP37CalibrationReference ref = {
      .restHz = 34700, .topHz = 26500, .fuelTempDeciC = 200};
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&ref));
  hal_kv_stats_t before = {0};
  for (uint32_t i = 1U; i < 2048U; ++i) {
    TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_set_u32_ex(99U, i));
    TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_get_stats_ex(&before));
    if (!before.spare_erased &&
        before.capacity_bytes - before.used_bytes < 40) {
      break;
    }
  }
  TEST_ASSERT_FALSE(before.spare_erased);
  TEST_ASSERT_LESS_THAN_INT(40, before.capacity_bytes - before.used_bytes);
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_eeprom_set_progress_callback(checkFlashOutputs, NULL));
  RPM_interrupt(getRPMInstance());
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, vp37AdapterClearCalibration());
  TEST_ASSERT_EQUAL_UINT(0, writes);
  TEST_ASSERT_TRUE(VP37_hasCalibrationInKv());
  fiesta_test_set_millis(2000U);
  TEST_ASSERT_EQUAL_INT(HAL_OK, vp37AdapterClearCalibration());
  TEST_ASSERT_GREATER_THAN_UINT(0, writes);
  TEST_ASSERT_FALSE(VP37_hasCalibrationInKv());
  hal_kv_stats_t after = {0};
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_get_stats_ex(&after));
  TEST_ASSERT_EQUAL_UINT32(before.generation + 1U, after.generation);
  TEST_ASSERT_TRUE(VP37_isStopValveOpen(pump));
  TEST_ASSERT_TRUE(VP37_isReady(pump));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_park_closes_before_flash_and_restores_the_idle_pump);
  RUN_TEST(test_no_flash_with_demand_or_without_core1_ack);
  RUN_TEST(test_only_a_test_that_drives_the_demand_blocks_the_write);
  RUN_TEST(test_motion_during_storage_leaves_the_valve_closed);
  RUN_TEST(test_feedback_lost_during_storage_leaves_the_valve_closed);
  RUN_TEST(test_late_hall_edge_keeps_the_parked_pump_stopped);
  RUN_TEST(test_hall_edge_during_open_readback_withdraws_the_request);
  RUN_TEST(test_forced_handover_keeps_fuel_off_until_shaft_stops);
  RUN_TEST(test_full_bank_clear_never_reaches_flash_with_live_outputs);
  return UNITY_END();
}
