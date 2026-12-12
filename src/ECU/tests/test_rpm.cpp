#include "hal/gpio/hal_gpio.h"
#include "hal/impl/.mock/hal_mock.h"
#include "hal/timers/hal_soft_timer.h"
#include "rpm.h"
#include "unity.h"
#include "vp37_adapter.h"

static void cleanupRpmResources(void) {
  uint8_t owner = HAL_GPIO_IRQ_CORE_NONE;
  if (hal_gpio_get_interrupt_owner_ex(JH_HW_NODE_HALL_PIN_IN, &owner) ==
      HAL_OK) {
    hal_mock_gpio_set_current_core(owner);
    TEST_ASSERT_EQUAL_INT(HAL_OK,
                          hal_gpio_detach_interrupt_ex(JH_HW_NODE_HALL_PIN_IN));
  }

#ifndef VP37
  RPM *rpm = getRPMInstance();
  if (rpm->rpmCycleTimer != NULL) {
    hal_soft_timer_destroy(rpm->rpmCycleTimer);
    rpm->rpmCycleTimer = NULL;
  }
#endif
}

void setUp(void) {
  cleanupRpmResources();
  hal_mock_gpio_set_current_core(0u);
  hal_mock_set_micros64(0u);
  hal_mock_set_micros_step(0u);
}

void tearDown(void) {
  cleanupRpmResources();
  hal_mock_gpio_set_current_core(0u);
}

void test_rpm_create_on_mock_core0_registers_owned_irq(void) {
  hal_mock_gpio_set_current_core(0u);

  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());

  uint8_t owner = HAL_GPIO_IRQ_CORE_NONE;
  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_gpio_get_interrupt_owner_ex(JH_HW_NODE_HALL_PIN_IN, &owner));
  TEST_ASSERT_EQUAL_UINT8(0u, owner);
}

void test_rpm_create_on_mock_core1_propagates_core_affinity_error(void) {
  hal_mock_gpio_set_current_core(1u);

  TEST_ASSERT_EQUAL_INT(HAL_ESTATE, RPM_create());

  uint8_t owner = 0u;
  TEST_ASSERT_EQUAL_INT(HAL_ENOENT, hal_gpio_get_interrupt_owner_ex(
                                        JH_HW_NODE_HALL_PIN_IN, &owner));
  TEST_ASSERT_EQUAL_UINT8(HAL_GPIO_IRQ_CORE_NONE, owner);
#ifndef VP37
  TEST_ASSERT_NULL(getRPMInstance()->rpmCycleTimer);
#endif
}

void test_rpm_init_rejects_null_instance(void) {
  hal_mock_gpio_set_current_core(0u);

  TEST_ASSERT_EQUAL_INT(HAL_EINVAL, RPM_init(NULL));
}

static void edgeAt(uint64_t timeUs) {
  hal_mock_set_micros64(timeUs);
  RPM_interrupt(getRPMInstance());
  RPM_process(getRPMInstance());
}

static void sampleAt(uint64_t timeUs) {
  hal_mock_set_micros64(timeUs);
  RPM_process(getRPMInstance());
}

static void startCapture(uint64_t timeUs) {
  hal_mock_set_micros64(timeUs);
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());
}

#ifdef VP37
void test_engine_turning_needs_armed_capture_and_an_edge_within_half_a_second(
    void) {
  hal_mock_gpio_set_current_core(1u);
  TEST_ASSERT_EQUAL_INT(HAL_ESTATE, RPM_create());
  hal_mock_set_micros64(1000000u);
  TEST_ASSERT_FALSE(RPM_irqReady());
  TEST_ASSERT_FALSE(RPM_drivePermitted());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  TEST_ASSERT_FALSE(RPM_isEngineTurning());

  hal_mock_gpio_set_current_core(0u);
  const uint64_t armedAt = UINT32_MAX - 100000u;
  startCapture(armedAt);
  TEST_ASSERT_TRUE(RPM_irqReady());
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  // No edge yet: a freshly armed input does not count as turning.
  hal_mock_set_micros64(armedAt + 1u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());
  hal_mock_set_micros64(armedAt + 500000u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());

  const uint64_t edge = armedAt + 500001u;
  hal_mock_set_micros64(edge);
  // The query uses the interrupt even before RPM_process sees motion.
  hal_mock_gpio_fire_interrupt(JH_HW_NODE_HALL_PIN_IN);
  TEST_ASSERT_TRUE(RPM_isEngineTurning());
  hal_mock_set_micros64(edge + 499999u);
  TEST_ASSERT_TRUE(RPM_isEngineTurning());
  hal_mock_set_micros64(edge + 500000u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());
}

static void fireHallAt(uint64_t timeUs) {
  hal_mock_set_micros64(timeUs);
  hal_mock_gpio_fire_interrupt(JH_HW_NODE_HALL_PIN_IN);
}

void test_edge_sequence_retains_all_irqs_after_motion_expires(void) {
  startCapture(0u);
  const uint32_t before = RPM_edgeSequence();
  fireHallAt(1000u);
  fireHallAt(1020u); // Too short to count as a speed measurement.
  hal_mock_set_micros64(501020u);
  hal_mock_gpio_set_current_core(1u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());
  TEST_ASSERT_EQUAL_UINT32(2u, RPM_edgeSequence() - before);
}

/* Fires the periods that precede the confirming one; the drive stays on. */
static uint64_t fireUnconfirmedFastPeriods(uint64_t timeUs, uint32_t periodUs) {
  for (unsigned i = 1u; i < RPM_OVERSPEED_CONFIRM_PERIODS; ++i) {
    timeUs += periodUs;
    fireHallAt(timeUs);
    TEST_ASSERT_TRUE(RPM_drivePermitted());
    TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  }
  return timeUs + periodUs;
}

void test_overspeed_uses_accepted_periods_before_the_first_process(void) {
  const uint64_t edge = UINT32_MAX - 1000u;
  startCapture(edge);
  fireHallAt(edge);
  fireHallAt(edge + 20u); // Glitch above the 20000 rpm capture ceiling.
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  fireHallAt(edge + 375u); // Exactly 5000 rpm.
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  // 374 us between accepted edges, across the 32-bit microsecond wrap.
  const uint64_t confirming = fireUnconfirmedFastPeriods(edge + 375u, 374u);
  fireHallAt(confirming);
  hal_mock_gpio_set_current_core(1u); // The other core can check the IRQ.
  TEST_ASSERT_FALSE(RPM_drivePermitted());
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  hal_mock_gpio_set_current_core(0u);
  fireHallAt(confirming + 375u); // Back at the limit before the DTC task runs.
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_TRUE(RPM_takeOverspeedReport());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
}

void test_overspeed_ignores_a_glitch_next_to_a_late_interrupt(void) {
  // 4496 rpm: 417 us between Hall edges, below the 5000 rpm limit.
  startCapture(0u);
  uint64_t time = 10000u;
  fireHallAt(time);
  for (unsigned burst = 0u; burst < 2u; ++burst) {
    // Periods at the measured speed end the run of the previous burst.
    for (unsigned i = 0u; i < 4u; ++i) {
      time += 417u;
      fireHallAt(time);
    }
    // A glitch 200 us after an edge, then the next edge served 100 us late.
    // Three short periods follow: 200, 317 and 317 us.
    fireHallAt(time + 200u);
    fireHallAt(time + 417u + 100u);
    time += 834u;
    fireHallAt(time);
    TEST_ASSERT_TRUE(RPM_drivePermitted());
    TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  }
  time += 417u;
  fireHallAt(time);
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
}

void test_overspeed_expires_without_a_process_call_and_does_not_reappear(void) {
  const uint64_t first = UINT32_MAX - 2000u;
  startCapture(first);
  fireHallAt(first);
  const uint64_t fast = fireUnconfirmedFastPeriods(first, 300u);
  fireHallAt(fast);
  TEST_ASSERT_TRUE(RPM_takeOverspeedReport());
  TEST_ASSERT_TRUE(RPM_takeOverspeedReport());
  fireHallAt(fast + 50u); // Rejected bounce cannot renew the fast period.
  hal_mock_set_micros64(fast + 19999u);
  TEST_ASSERT_FALSE(RPM_drivePermitted());
  hal_mock_set_micros64(fast + 20000u);
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  const uint64_t next = fast + (UINT64_C(1) << 32) + 100u;
  fireHallAt(next); // A lone edge after a long stop starts a new capture.
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
  // The new capture needs the whole run again.
  const uint64_t confirming = fireUnconfirmedFastPeriods(next, 300u);
  fireHallAt(confirming);
  TEST_ASSERT_FALSE(RPM_drivePermitted());
  hal_mock_set_micros64(next + 1000000u);
  TEST_ASSERT_TRUE(RPM_drivePermitted());
  TEST_ASSERT_TRUE(RPM_takeOverspeedReport());
  TEST_ASSERT_FALSE(RPM_takeOverspeedReport());
}

void test_engine_stillness_outlasts_the_microsecond_wrap(void) {
  startCapture(1000000u);
  const uint64_t edge = 2000000u;
  edgeAt(edge);
  TEST_ASSERT_TRUE(RPM_isEngineTurning());
  sampleAt(edge + 600000u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());

  // 2^32 us later the 32-bit clock reads 100 ms after the edge again.
  const uint64_t wrapped = edge + (1ull << 32) + 100000u;
  sampleAt(wrapped);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());

  // The next edge counts at once, before RPM_process runs.
  hal_mock_set_micros64(wrapped + 1000u);
  RPM_interrupt(getRPMInstance());
  TEST_ASSERT_TRUE(RPM_isEngineTurning());
  sampleAt(wrapped + 1000u + 499999u);
  TEST_ASSERT_TRUE(RPM_isEngineTurning());
  sampleAt(wrapped + 1000u + 500000u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());
}
#endif

void test_rpm_requires_two_edges_and_uses_actual_period(void) {
  startCapture(1000000u);
  sampleAt(2000000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(3000000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(3009375u); // 200 rpm, with no additive calibration offset.
  TEST_ASSERT_EQUAL_INT32(200, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_rising_edges_are_independent_of_duty_cycle(void) {
  const uint32_t highTimes[] = {400u, 1000u, 1600u};
  for (size_t duty = 0u; duty < COUNTOF(highTimes); ++duty) {
    cleanupRpmResources();
    startCapture(0u);
    hal_mock_gpio_inject_level(JH_HW_NODE_HALL_PIN_IN, false);
    for (uint64_t i = 0u; i < 20u; ++i) {
      const uint64_t rising = 10000u + i * 2000u;
      hal_mock_set_micros64(rising);
      hal_mock_gpio_inject_level(JH_HW_NODE_HALL_PIN_IN, true);
      // The mock injects levels and invokes registered callbacks separately.
      hal_mock_gpio_fire_interrupt(JH_HW_NODE_HALL_PIN_IN);
      hal_mock_set_micros64(rising + highTimes[duty]);
      hal_mock_gpio_inject_level(JH_HW_NODE_HALL_PIN_IN, false);
      RPM_process(getRPMInstance());
      if (i > 0u) {
        TEST_ASSERT_EQUAL_INT32(938, RPM_getCurrentRPM(getRPMInstance()));
      }
    }
  }
}

void test_rpm_averages_eight_periods_and_follows_a_speed_step(void) {
  startCapture(0u);
  uint64_t time = 10000u;
  edgeAt(time);
  for (unsigned i = 0u; i < 16u; ++i) {
    time += 2500u;
    edgeAt(time);
  }
  TEST_ASSERT_EQUAL_INT32(750, RPM_getCurrentRPM(getRPMInstance()));
  time += 1250u;
  edgeAt(time);
  TEST_ASSERT_EQUAL_INT32(800, RPM_getCurrentRPM(getRPMInstance()));
  for (unsigned i = 1u; i < 8u; ++i) {
    time += 1250u;
    edgeAt(time);
  }
  TEST_ASSERT_EQUAL_INT32(1500, RPM_getCurrentRPM(getRPMInstance()));
  for (unsigned i = 0u; i < 8u; ++i) {
    time += 2500u;
    edgeAt(time);
  }
  TEST_ASSERT_EQUAL_INT32(750, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_limits_average_to_25ms_and_handles_one_long_period(void) {
  startCapture(0u);
  edgeAt(0u);
  edgeAt(10000u);
  edgeAt(20000u);
  edgeAt(30000u);
  edgeAt(35000u);
  // Last 25 ms contain three periods. An older fourth would take 35 ms.
  TEST_ASSERT_EQUAL_INT32(225, RPM_getCurrentRPM(getRPMInstance()));
  // At 50 rpm a single period is longer than the averaging window.
  edgeAt(1000000u);
  edgeAt(1037500u);
  TEST_ASSERT_EQUAL_INT32(50, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_glitch_does_not_shift_timestamp_or_extend_signal_lifetime(void) {
  startCapture(0u);
  edgeAt(10000u);
  edgeAt(10050u); // Too short to accept, not a new time origin.
  edgeAt(12000u);
  TEST_ASSERT_EQUAL_INT32(938, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(12050u);
  sampleAt(32000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(33000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(35000u);
  TEST_ASSERT_EQUAL_INT32(938, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_timeout_is_adaptive_and_restart_drops_old_samples(void) {
  startCapture(0u);
  edgeAt(0u);
  edgeAt(10000u);
  edgeAt(20000u);
  sampleAt(49999u);
  TEST_ASSERT_EQUAL_INT32(188, RPM_getCurrentRPM(getRPMInstance()));
  sampleAt(50000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(1000000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(1001250u);
  TEST_ASSERT_EQUAL_INT32(1500, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_isr_restarts_after_loss_without_a_process_call(void) {
  startCapture(0u);
  edgeAt(10000u);
  edgeAt(12000u);
  edgeAt(1000000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
  edgeAt(1009375u);
  TEST_ASSERT_EQUAL_INT32(200, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_slow_cranking_has_bounded_loss_timeout(void) {
  startCapture(0u);
  edgeAt(0u);
  edgeAt(187500u);
  TEST_ASSERT_EQUAL_INT32(10, RPM_getCurrentRPM(getRPMInstance()));
  sampleAt(687499u);
  TEST_ASSERT_EQUAL_INT32(10, RPM_getCurrentRPM(getRPMInstance()));
  sampleAt(687500u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_capture_and_timeout_cross_microsecond_wrap(void) {
  const uint64_t start = UINT32_MAX - UINT64_C(1000);
  startCapture(start);
  edgeAt(start);
  edgeAt(start + 2000u);
  TEST_ASSERT_EQUAL_INT32(938, RPM_getCurrentRPM(getRPMInstance()));
  sampleAt(start + 21999u);
  TEST_ASSERT_EQUAL_INT32(938, RPM_getCurrentRPM(getRPMInstance()));
  sampleAt(start + 22000u);
  TEST_ASSERT_EQUAL_INT32(0, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_measurement_crosses_millisecond_sign_boundary(void) {
  const uint64_t start = (UINT64_C(1) << 31u) * 1000u - 1000u;
  startCapture(start);
  edgeAt(start);
  edgeAt(start + 2000u);
  TEST_ASSERT_EQUAL_INT32(938, RPM_getCurrentRPM(getRPMInstance()));
}

void test_rpm_overspeed_reaches_the_real_adapter_interlock(void) {
  initSensors();
  startCapture(0u);
  uint64_t time = 10000u;
  edgeAt(time);
  // 6250 rpm, above the engine limit but below the capture ceiling.
  for (unsigned i = 1u; i < RPM_OVERSPEED_CONFIRM_PERIODS; ++i) {
    time += 300u;
    edgeAt(time);
    TEST_ASSERT_TRUE(vp37AdapterCallbacks()->driveAllowed());
  }
  edgeAt(time + 300u);
  TEST_ASSERT_EQUAL_INT32(6250, RPM_getCurrentRPM(getRPMInstance()));
  // Core 0 may be busy calibrating and has not published the speed yet.
  TEST_ASSERT_EQUAL_FLOAT(0.0f, getGlobalValue(F_RPM));
  TEST_ASSERT_FALSE(vp37AdapterCallbacks()->driveAllowed());
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_rpm_create_on_mock_core0_registers_owned_irq);
  RUN_TEST(test_rpm_create_on_mock_core1_propagates_core_affinity_error);
  RUN_TEST(test_rpm_init_rejects_null_instance);
#ifdef VP37
  RUN_TEST(
      test_engine_turning_needs_armed_capture_and_an_edge_within_half_a_second);
  RUN_TEST(test_engine_stillness_outlasts_the_microsecond_wrap);
  RUN_TEST(test_edge_sequence_retains_all_irqs_after_motion_expires);
  RUN_TEST(test_overspeed_uses_accepted_periods_before_the_first_process);
  RUN_TEST(test_overspeed_ignores_a_glitch_next_to_a_late_interrupt);
  RUN_TEST(test_overspeed_expires_without_a_process_call_and_does_not_reappear);
#endif
  RUN_TEST(test_rpm_requires_two_edges_and_uses_actual_period);
  RUN_TEST(test_rpm_rising_edges_are_independent_of_duty_cycle);
  RUN_TEST(test_rpm_averages_eight_periods_and_follows_a_speed_step);
  RUN_TEST(test_rpm_limits_average_to_25ms_and_handles_one_long_period);
  RUN_TEST(test_rpm_glitch_does_not_shift_timestamp_or_extend_signal_lifetime);
  RUN_TEST(test_rpm_timeout_is_adaptive_and_restart_drops_old_samples);
  RUN_TEST(test_rpm_isr_restarts_after_loss_without_a_process_call);
  RUN_TEST(test_rpm_slow_cranking_has_bounded_loss_timeout);
  RUN_TEST(test_rpm_capture_and_timeout_cross_microsecond_wrap);
  RUN_TEST(test_rpm_measurement_crosses_millisecond_sign_boundary);
  RUN_TEST(test_rpm_overspeed_reaches_the_real_adapter_interlock);
  return UNITY_END();
}
