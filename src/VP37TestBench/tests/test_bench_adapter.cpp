// The bench side of the VP37 module: the board services of
// vp37_bench_adapter.c on the test stand's own hardware. The module's own
// suite lives in src/common/vp37/tests/test_vp37.cpp.
#include "../../common/vp37/vp37_internal.h"
#include "hal/impl/.mock/hal_mock.h"
#include "hardwareConfig.h"
#include "unity.h"
#include "vp37_bench_adapter.h"

#include <hal/storage/hal_kv.h>

static VP37Pump s_pump;

// The storage the last start handed to the module, seen through the init
// hook; the hook reports a calibrated start without any pump.
static const VP37CalibrationStorage *s_startStorage;

static VP37InitStatus recordStorage(VP37Pump *pump,
                                    const VP37CalibrationStorage *storage) {
  (void)pump;
  s_startStorage = storage;
  return VP37_INIT_OK;
}

void setUp(void) {
  hal_mock_set_millis(0);
  hal_mock_i2c_set_busy(false);
  hal_i2c_init(JH_HW_BUS_I2C_PIN_SDA, JH_HW_BUS_I2C_PIN_SCL,
               JH_HW_BUS_I2C_FREQUENCY_HZ);
  (void)memset(&s_pump, 0, sizeof(s_pump));
}

void tearDown(void) {
  (void)VP37_currentScanStop();
  hal_mock_i2c_set_busy(false);
  vp37BenchSetInitForTest(NULL);
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, 0);
}

void test_callbacks_cover_every_board_service(void) {
  const VP37Callbacks *cb = vp37BenchCallbacks();
  TEST_ASSERT_NOT_NULL(cb->writeQuantityPwm);
  TEST_ASSERT_NOT_NULL(cb->writeTimingPwm);
  TEST_ASSERT_NOT_NULL(cb->setStopValveOpen);
  TEST_ASSERT_NOT_NULL(cb->stopValveOpen);
  TEST_ASSERT_NOT_NULL(cb->adjustometerTransfer);
  TEST_ASSERT_NOT_NULL(cb->feedWatchdog);
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_setCallbacks(&s_pump, cb));
}

void test_start_without_adjustometer_ends_baseline_not_ready(void) {
  // No Adjustometer answers on the bus: the start waits the full baseline
  // window and hands back a stopped pump, and the bench keeps running.
  const VP37InitStatus status = vp37BenchAdapterStart(&s_pump);
  TEST_ASSERT_EQUAL_INT(VP37_INIT_BASELINE_NOT_READY, status);
  TEST_ASSERT_FALSE(VP37_isReady(&s_pump));
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(VP37_ADJUSTOMETER_BASELINE_WAIT_MS,
                                      hal_millis());
  // The drive outputs exist with the power-stage parameters.
  hal_pwm_freq_channel_t quantity = vp37BenchQuantityChannel();
  hal_pwm_freq_channel_t timing = vp37BenchTimingChannel();
  TEST_ASSERT_NOT_NULL(quantity);
  TEST_ASSERT_NOT_NULL(timing);
  TEST_ASSERT_EQUAL_UINT8(JH_HW_NODE_VP37_PIN_QUANTITY_PWM,
                          hal_mock_pwm_freq_get_pin(quantity));
  TEST_ASSERT_EQUAL_UINT8(JH_HW_NODE_VP37_PIN_TIMING_PWM,
                          hal_mock_pwm_freq_get_pin(timing));
  TEST_ASSERT_EQUAL_UINT32(VP37_PWM_FREQUENCY_HZ,
                           hal_mock_pwm_freq_get_frequency(quantity));
  TEST_ASSERT_EQUAL_UINT32(VP37_TIMING_PWM_FREQUENCY_HZ,
                           hal_mock_pwm_freq_get_frequency(timing));
  // The stop valve output starts driven low and stays so with no pump.
  TEST_ASSERT_TRUE(hal_mock_gpio_is_output(JH_HW_NODE_VP37_PIN_ENABLE));
  TEST_ASSERT_FALSE(hal_mock_gpio_get_state(JH_HW_NODE_VP37_PIN_ENABLE));
}

void test_pwm_writes_are_active_low_like_the_ecu(void) {
  (void)vp37BenchAdapterStart(&s_pump);
  const VP37Callbacks *cb = vp37BenchCallbacks();
  cb->writeQuantityPwm(500);
  cb->writeTimingPwm(300);
  TEST_ASSERT_EQUAL_INT(
      VP37_PWM_RESOLUTION - 500,
      hal_mock_pwm_freq_get_value(vp37BenchQuantityChannel()));
  TEST_ASSERT_EQUAL_INT(VP37_PWM_RESOLUTION - 300,
                        hal_mock_pwm_freq_get_value(vp37BenchTimingChannel()));
  cb->writeQuantityPwm(VP37_PWM_RESOLUTION);
  TEST_ASSERT_EQUAL_INT(
      0, hal_mock_pwm_freq_get_value(vp37BenchQuantityChannel()));
}

void test_stop_valve_is_the_gpio_state(void) {
  (void)vp37BenchAdapterStart(&s_pump);
  const VP37Callbacks *cb = vp37BenchCallbacks();
  cb->setStopValveOpen(true);
  TEST_ASSERT_TRUE(hal_mock_gpio_get_state(JH_HW_NODE_VP37_PIN_ENABLE));
  TEST_ASSERT_TRUE(cb->stopValveOpen());
  cb->setStopValveOpen(false);
  TEST_ASSERT_FALSE(hal_mock_gpio_get_state(JH_HW_NODE_VP37_PIN_ENABLE));
  TEST_ASSERT_FALSE(cb->stopValveOpen());
}

void test_restart_of_a_running_pump_leaves_the_drive_alone(void) {
  (void)vp37BenchAdapterStart(&s_pump);
  // The running state needs bench hardware; the test takes it directly.
  s_pump.vp37Initialized = true;
  s_pump.feedback.calibrationDone = true;
  const VP37Callbacks *cb = vp37BenchCallbacks();
  cb->setStopValveOpen(true);
  cb->writeQuantityPwm(500);

  TEST_ASSERT_EQUAL_INT(VP37_INIT_ALREADY_INITIALIZED,
                        vp37BenchAdapterStart(&s_pump));
  // The drive stayed untouched: valve open, the command still on the pin.
  TEST_ASSERT_TRUE(hal_mock_gpio_get_state(JH_HW_NODE_VP37_PIN_ENABLE));
  TEST_ASSERT_EQUAL_INT(
      VP37_PWM_RESOLUTION - 500,
      hal_mock_pwm_freq_get_value(vp37BenchQuantityChannel()));
}

void test_restart_does_not_exhaust_the_pwm_pool(void) {
  // Reinitialization replaces the channels; without the destroy calls the
  // mock pool drains after HAL_PWM_FREQ_MAX_CHANNELS starts.
  for (unsigned int i = 0; i <= HAL_PWM_FREQ_MAX_CHANNELS; ++i) {
    const VP37InitStatus status = vp37BenchAdapterStart(&s_pump);
    TEST_ASSERT_EQUAL_INT(VP37_INIT_BASELINE_NOT_READY, status);
    (void)VP37_currentScanStop();
  }
}

void test_adjustometer_transfer_reads_registers_over_the_bus(void) {
  (void)vp37BenchAdapterStart(&s_pump);
  const VP37Callbacks *cb = vp37BenchCallbacks();
  const uint8_t frame[4] = {0x12, 0x34, 0x56, 0x78};
  hal_mock_i2c_inject_rx_bus(0, frame, (int)sizeof(frame));
  uint8_t data[4] = {0};
  TEST_ASSERT_EQUAL_INT(HAL_OK,
                        cb->adjustometerTransfer(0x02U, data, sizeof(data)));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(frame, data, sizeof(frame));
  TEST_ASSERT_EQUAL_UINT16(ADJUSTOMETER_I2C_ADDR,
                           hal_mock_i2c_get_last_addr_bus(0));
  // A busy bus surfaces as an error, like on the ECU; the module treats it
  // as a failed read and keeps its last frame.
  hal_mock_i2c_set_busy(true);
  TEST_ASSERT_NOT_EQUAL(HAL_OK,
                        cb->adjustometerTransfer(0x02U, data, sizeof(data)));
}

void test_normalized_demand_follows_the_pot(void) {
  const uint16_t limit = 3687;
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, 0);
  TEST_ASSERT_EQUAL_UINT16(0, vp37BenchDemandNormalized(limit));
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, 4095);
  TEST_ASSERT_EQUAL_UINT16(limit, vp37BenchDemandNormalized(limit));
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, 2048);
  TEST_ASSERT_EQUAL_UINT16(1844, vp37BenchDemandNormalized(limit));
}

// Start with the pot at @p raw through the init hook; the start opens the
// calibration store.
static void startWithPot(int raw) {
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, raw);
  vp37BenchSetInitForTest(recordStorage);
  s_startStorage = NULL;
  TEST_ASSERT_EQUAL_INT(VP37_INIT_OK, vp37BenchAdapterStart(&s_pump));
  TEST_ASSERT_NOT_NULL(s_startStorage);
  (void)VP37_currentScanStop();
}

void test_pot_at_the_top_measures_the_stroke_again(void) {
  // Each start opens the store again; the host mock starts it empty, so
  // every check below stays within one start.
  const VP37CalibrationReference stored = {
      .restHz = 120, .topHz = 7400, .fuelTempDeciC = 254};
  VP37CalibrationReference read = {};

  // A normal start reads the stored reference and saves a new one.
  startWithPot(0);
  TEST_ASSERT_FALSE(vp37BenchCalibrationForced());
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_startStorage->save(&stored));
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_startStorage->load(&read));
  TEST_ASSERT_EQUAL_INT32(7400, read.topHz);

  // Just below the threshold the start stays normal.
  startWithPot(VP37_BENCH_POT_FORCE_CAL_RAW - 1);
  TEST_ASSERT_FALSE(vp37BenchCalibrationForced());
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&stored));
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_startStorage->load(&read));

  // The pot at the top: the start reads no reference although flash holds
  // one, so the full sweeps run; the old one stays until a new one replaces
  // it.
  startWithPot(VP37_BENCH_POT_FORCE_CAL_RAW);
  TEST_ASSERT_TRUE(vp37BenchCalibrationForced());
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_saveCalibrationToKv(&stored));
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, s_startStorage->load(&read));
  TEST_ASSERT_TRUE(VP37_hasCalibrationInKv());
  TEST_ASSERT_TRUE(s_startStorage->calibrationPermitted());
  const VP37CalibrationReference measured = {
      .restHz = 80, .topHz = 7350, .fuelTempDeciC = 231};
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_startStorage->save(&measured));
  TEST_ASSERT_EQUAL_INT(HAL_OK, VP37_loadCalibrationFromKv(&read));
  TEST_ASSERT_EQUAL_INT32(7350, read.topHz);
  TEST_ASSERT_EQUAL_INT16(231, read.fuelTempDeciC);
}

void test_calibration_runs_whatever_the_stop_valve_does(void) {
  // The bench has its own rule: the start neither closes nor reads the valve,
  // and permits the calibration in either state.
  startWithPot(0);
  TEST_ASSERT_FALSE(s_startStorage->closesStopValve);
  const VP37Callbacks *cb = vp37BenchCallbacks();
  cb->setStopValveOpen(true);
  TEST_ASSERT_TRUE(s_startStorage->calibrationPermitted());
  cb->setStopValveOpen(false);
  TEST_ASSERT_TRUE(s_startStorage->calibrationPermitted());
  startWithPot(VP37_BENCH_POT_FORCE_CAL_RAW);
  TEST_ASSERT_FALSE(s_startStorage->closesStopValve);
  // A pump that started gets the valve open.
  TEST_ASSERT_TRUE(hal_mock_gpio_get_state(JH_HW_NODE_VP37_PIN_ENABLE));
}

void test_demand_waits_for_the_pot_after_a_forced_calibration(void) {
  const uint16_t limit = 3687;
  startWithPot(VP37_BENCH_POT_RAW_MAX);
  TEST_ASSERT_TRUE(vp37BenchDemandHeld());
  // The pot still at the top would drive the actuator to the top.
  TEST_ASSERT_EQUAL_UINT16(0, vp37BenchDemandCommand(limit));
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN,
                      VP37_BENCH_POT_REST_RAW + 1);
  TEST_ASSERT_EQUAL_UINT16(0, vp37BenchDemandCommand(limit));
  TEST_ASSERT_TRUE(vp37BenchDemandHeld());

  // Back at rest the hold ends for good: the demand follows the pot again.
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, VP37_BENCH_POT_REST_RAW);
  TEST_ASSERT_EQUAL_UINT16(vp37BenchDemandNormalized(limit),
                           vp37BenchDemandCommand(limit));
  TEST_ASSERT_FALSE(vp37BenchDemandHeld());
  hal_mock_adc_inject(JH_HW_NODE_VP37_SCAN_AUX_PIN_IN, VP37_BENCH_POT_RAW_MAX);
  TEST_ASSERT_EQUAL_UINT16(limit, vp37BenchDemandCommand(limit));

  // A normal start holds nothing.
  startWithPot(2048);
  TEST_ASSERT_FALSE(vp37BenchDemandHeld());
  TEST_ASSERT_EQUAL_UINT16(1844, vp37BenchDemandCommand(limit));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_callbacks_cover_every_board_service);
  RUN_TEST(test_start_without_adjustometer_ends_baseline_not_ready);
  RUN_TEST(test_pwm_writes_are_active_low_like_the_ecu);
  RUN_TEST(test_stop_valve_is_the_gpio_state);
  RUN_TEST(test_restart_of_a_running_pump_leaves_the_drive_alone);
  RUN_TEST(test_restart_does_not_exhaust_the_pwm_pool);
  RUN_TEST(test_adjustometer_transfer_reads_registers_over_the_bus);
  RUN_TEST(test_normalized_demand_follows_the_pot);
  RUN_TEST(test_pot_at_the_top_measures_the_stroke_again);
  RUN_TEST(test_calibration_runs_whatever_the_stop_valve_does);
  RUN_TEST(test_demand_waits_for_the_pot_after_a_forced_calibration);
  return UNITY_END();
}
