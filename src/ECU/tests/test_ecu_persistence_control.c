#include "../../common/tests/hal_mock_c_bridge.h"
#include "dtcManager.h"
#include "ecuPersistence.h"
#include "rpm.h"
#include "unity.h"
#include <hal/storage/hal_kv.h>

#ifdef ECU_TEST_PARK
static bool s_grant;
static bool s_failCommit;
static unsigned s_requests;
static unsigned s_windows;
static hal_status_t s_flushStatus;

hal_status_t __real_hal_kv_commit_ex(void);
hal_status_t __wrap_hal_kv_commit_ex(void) {
  return s_failCommit ? HAL_EIO : __real_hal_kv_commit_ex();
}

hal_status_t __wrap_vp37AdapterWhileParked(ecu_persistence_operation_fn op,
                                           const void *user) {
  ++s_requests;
  if (!s_grant) {
    return HAL_EBUSY;
  }
  ++s_windows;
  /* The real PCF access in the adapter may report a DTC before the write. */
  dtcManagerSetActive(DTC_CAN_BUS_FAULT, true);
  ecuPersistenceSetControlActive(false);
  s_flushStatus = op(user);
  ecuPersistenceSetControlActive(true);
  return s_flushStatus;
}
#endif

void setUp(void) {
  ecuPersistenceSetControlActive(false);
  fiesta_test_set_millis(1000u);
  TEST_ASSERT_EQUAL_INT(HAL_OK, RPM_create());
}

void tearDown(void) { ecuPersistenceSetControlActive(false); }

static void
test_guard_keeps_overspeed_in_ram_until_control_and_hall_stop(void) {
  dtcManagerInit();
  TEST_ASSERT_TRUE(dtcManagerClearAll());
  hal_kv_stats_t before = {0};
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_get_stats_ex(&before));
  ecuPersistenceSetControlActive(true);
  TEST_ASSERT_TRUE(ecuPersistenceControlActive());
  dtcManagerSetActive(DTC_ENGINE_OVERSPEED, true);
  TEST_ASSERT_EQUAL_UINT8(1u, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(1u, dtcManagerCount(DTC_KIND_STORED));

  fiesta_test_set_millis(3000u);
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, ecuPersistencePrepareStorage());

  RPM_interrupt(getRPMInstance());
  TEST_ASSERT_TRUE(RPM_isEngineTurning());
  ecuPersistenceSetControlActive(false);
  TEST_ASSERT_FALSE(ecuPersistenceControlActive());
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_INT(HAL_EBUSY, ecuPersistencePrepareStorage());
  hal_kv_stats_t after = {0};
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_get_stats_ex(&after));
  TEST_ASSERT_EQUAL_UINT32(before.next_sequence, after.next_sequence);
  TEST_ASSERT_EQUAL_UINT32(before.generation, after.generation);

  fiesta_test_set_millis(4000u);
  TEST_ASSERT_FALSE(RPM_isEngineTurning());
  dtcManagerPoll();
  uint32_t flags = 0u;
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_get_u32_ex(0xD800u + 13u, &flags));
  TEST_ASSERT_EQUAL_UINT32(3u, flags);
}

#ifdef ECU_TEST_PARK
static void
test_declined_window_retries_but_failed_write_waits_for_next_stop(void) {
  dtcManagerInit();
  TEST_ASSERT_TRUE(dtcManagerClearAll());
  ecuPersistenceSetControlActive(true);
  dtcManagerSetActive(DTC_ENGINE_OVERSPEED, true);
  s_requests = 0u;
  s_windows = 0u;
  s_grant = false;
  fiesta_test_set_millis(5000u);
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_UINT(1u, s_requests);
  TEST_ASSERT_EQUAL_UINT(0u, s_windows);

  s_grant = true;
  s_failCommit = true;
  fiesta_test_set_millis(6000u);
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_UINT(1u, s_windows);
  TEST_ASSERT_EQUAL_INT(HAL_EIO, s_flushStatus);
  s_failCommit = false;
  fiesta_test_set_millis(8000u);
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_UINT(1u, s_windows);
  TEST_ASSERT_EQUAL_UINT(2u, s_requests);

  RPM_interrupt(getRPMInstance());
  dtcManagerPoll();
  fiesta_test_set_millis(10000u);
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_UINT(2u, s_windows);
  TEST_ASSERT_EQUAL_INT(HAL_OK, s_flushStatus);
  uint32_t flags = 0u;
  TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_get_u32_ex(0xD800u + 13u, &flags));
  TEST_ASSERT_EQUAL_UINT32(3u, flags);
}
#endif

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_guard_keeps_overspeed_in_ram_until_control_and_hall_stop);
#ifdef ECU_TEST_PARK
  RUN_TEST(test_declined_window_retries_but_failed_write_waits_for_next_stop);
#endif
  return UNITY_END();
}
