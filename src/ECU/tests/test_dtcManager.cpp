#include "dtcManager.h"
#include "hal/impl/.mock/hal_mock.h"
#include "hal/storage/hal_eeprom.h"
#include "hal/storage/hal_kv.h"
#include "rtcTime.h"
#include "sensors.h"
#include "testable/dtcManager_testable.h"
#include "unity.h"

static bool containsCode(const uint16_t *codes, uint8_t count, uint16_t code) {
  for (uint8_t i = 0; i < count; i++) {
    if (codes[i] == code) {
      return true;
    }
  }
  return false;
}

void setUp(void) {
  hal_mock_set_millis(0);
  hal_mock_eeprom_reset();
  hal_eeprom_init(HAL_EEPROM_FLASH, ECU_EEPROM_SIZE_BYTES, 0);
  initSensors();
  rtcTimeResetForTest();

  dtcManagerInit();
  dtcManagerClearAll();
}

void tearDown(void) {}

void test_dtc_set_active_updates_all_kinds(void) {
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);

  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_STORED));
  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_PERMANENT));

  uint16_t codes[4] = {0};
  uint8_t n = dtcManagerGetCodes(DTC_KIND_STORED, codes, 4);
  TEST_ASSERT_EQUAL_UINT8(1, n);
  TEST_ASSERT_TRUE(containsCode(codes, n, DTC_OBD_CAN_INIT_FAIL));
}

void test_dtc_detail_is_recorded_kept_and_persisted(void) {
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_NONE,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));

  dtcManagerSetActiveDetail(DTC_CAN_BUS_FAULT, true, DTC_DETAIL_CAN_BUS_OFF);
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_CAN_BUS_OFF,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));

  // A plain deactivation keeps the recorded failure type.
  dtcManagerSetActive(DTC_CAN_BUS_FAULT, false);
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_CAN_BUS_OFF,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));

  // The detail survives a reboot together with the stored flag.
  dtcManagerResetRuntimeStateForTest();
  dtcManagerInit();
  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_STORED));
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_CAN_BUS_OFF,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));

  // A new report replaces it, also across a reboot.
  dtcManagerSetActiveDetail(DTC_CAN_BUS_FAULT, true, DTC_DETAIL_CAN_TX_RPM);
  dtcManagerResetRuntimeStateForTest();
  dtcManagerInit();
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_CAN_TX_RPM,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));

  dtcManagerClearAll();
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_NONE,
                          dtcManagerGetDetail(DTC_CAN_BUS_FAULT));
  TEST_ASSERT_EQUAL_UINT8(DTC_DETAIL_NONE, dtcManagerGetDetail(0xFFFFu));
}

void test_dtc_every_entry_with_timestamp_and_detail_persists(void) {
  // The KV index must hold the whole registry with timestamps, the schema
  // records and the other ECU keys: parameter blob, VP37 calibration and the
  // bench counter (rev99 bench, 2026-09-25: a separate detail key per entry
  // overflowed it).
  static const uint16_t codes[] = {
      DTC_OBD_CAN_INIT_FAIL,    DTC_PCF8574_COMM_FAIL,
      DTC_PWM_CHANNEL_NOT_INIT, DTC_DPF_COMM_LOST,
      DTC_EGT_COMM_LOST,        DTC_ADJ_COMM_LOST,
      DTC_ADJ_SIGNAL_LOST,      DTC_ADJ_FUEL_TEMP_BROKEN,
      DTC_ADJ_VOLTAGE_BAD,      DTC_RPM_IRQ_INIT_FAIL,
      DTC_CAN_BUS_FAULT,        DTC_SYSTEM_VOLTAGE_MALFUNCTION,
      DTC_SYSTEM_VOLTAGE_HIGH};
  static const uint16_t otherKeys[] = {0xDA10u, 0xDA11u, 0xDF00u};
  for (size_t i = 0; i < COUNTOF(otherKeys); i++) {
    TEST_ASSERT_EQUAL_INT(HAL_OK, hal_kv_set_u32_ex(otherKeys[i], 1u));
  }
  rtcTimeStore(1767268800u); // 2026-01-01 12:00:00 UTC
  for (size_t i = 0; i < COUNTOF(codes); i++) {
    dtcManagerSetActiveDetail(codes[i], true, (uint8_t)(0x80u + i));
  }
  hal_mock_advance_millis(1000u);
  dtcManagerPoll();
  TEST_ASSERT_EQUAL_UINT8(COUNTOF(codes), dtcManagerCount(DTC_KIND_STORED));

  dtcManagerResetRuntimeStateForTest();
  dtcManagerInit();
  TEST_ASSERT_EQUAL_UINT8(COUNTOF(codes), dtcManagerCount(DTC_KIND_STORED));
  for (size_t i = 0; i < COUNTOF(codes); i++) {
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(0x80u + i),
                            dtcManagerGetDetail(codes[i]));
    TEST_ASSERT_EQUAL_UINT32(1767268800u, dtcManagerGetTimestamp(codes[i]));
  }
}

void test_dtc_deactivate_clears_only_active_flag(void) {
  dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, true);
  dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, false);

  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_STORED));
  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_PERMANENT));
}

void test_dtc_clear_all_resets_all_kinds(void) {
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);
  dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, true);

  dtcManagerClearAll();

  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_ACTIVE));
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_STORED));
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_PERMANENT));
}

void test_dtc_clear_all_preserves_foreign_kv_entries(void) {
  static const uint16_t foreignKey = 0xDA10u;
  const uint8_t expected[] = {0x45u, 0x43u, 0x55u};
  uint8_t actual[sizeof(expected)] = {0u};
  uint16_t actualSize = 0u;

  TEST_ASSERT_EQUAL_INT(
      HAL_OK, hal_kv_set_blob_ex(foreignKey, expected, sizeof(expected)));
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);

  dtcManagerClearAll();

  TEST_ASSERT_EQUAL_INT(
      HAL_OK,
      hal_kv_get_blob_ex(foreignKey, actual, sizeof(actual), &actualSize));
  TEST_ASSERT_EQUAL_UINT16(sizeof(expected), actualSize);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
}

void test_dtc_timestamp_is_the_rtc_time_when_it_is_fresh(void) {
  rtcTimeStore(1775304000u); // 2026-04-04 12:00:00 UTC
  hal_mock_advance_millis(2500u);

  dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, true);
  uint32_t ts = dtcManagerGetTimestamp(DTC_PWM_CHANNEL_NOT_INIT);

  TEST_ASSERT_EQUAL_UINT32(1775304002u, ts);
}

void test_dtc_timestamp_zero_without_rtc_time(void) {
  dtcManagerSetActive(DTC_DPF_COMM_LOST, true);
  TEST_ASSERT_EQUAL_UINT32(0u, dtcManagerGetTimestamp(DTC_DPF_COMM_LOST));

  rtcTimeStore(1775304000u);
  hal_mock_advance_millis(RTC_TIME_MAX_AGE_MS);
  dtcManagerSetActive(DTC_EGT_COMM_LOST, true);
  TEST_ASSERT_EQUAL_UINT32(0u, dtcManagerGetTimestamp(DTC_EGT_COMM_LOST));
}

void test_dtc_get_codes_respects_output_limit(void) {
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);
  dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, true);
  dtcManagerSetActive(DTC_PWM_CHANNEL_NOT_INIT, true);

  uint16_t codes[2] = {0};
  uint8_t n = dtcManagerGetCodes(DTC_KIND_STORED, codes, 2);

  TEST_ASSERT_EQUAL_UINT8(2, n);
}

void test_find_dtc_index_returns_expected_slots(void) {
  TEST_ASSERT_EQUAL_INT(0, findDtcIndex(DTC_OBD_CAN_INIT_FAIL));
  TEST_ASSERT_EQUAL_INT(1, findDtcIndex(DTC_PCF8574_COMM_FAIL));
  TEST_ASSERT_EQUAL_INT(8, findDtcIndex(DTC_ADJ_VOLTAGE_BAD));
  TEST_ASSERT_EQUAL_INT(9, findDtcIndex(DTC_RPM_IRQ_INIT_FAIL));
  // Stored KV records follow the index, so later entries only append.
  TEST_ASSERT_EQUAL_INT(10, findDtcIndex(DTC_CAN_BUS_FAULT));
  TEST_ASSERT_EQUAL_INT(11, findDtcIndex(DTC_SYSTEM_VOLTAGE_MALFUNCTION));
  TEST_ASSERT_EQUAL_INT(12, findDtcIndex(DTC_SYSTEM_VOLTAGE_HIGH));
  TEST_ASSERT_EQUAL_INT(13, findDtcIndex(DTC_ENGINE_OVERSPEED));
}

void test_rpm_irq_init_failure_is_reportable_and_persistent(void) {
  dtcManagerSetActive(DTC_RPM_IRQ_INIT_FAIL, true);

  uint16_t codes[2] = {0};
  uint8_t activeCount =
      dtcManagerGetCodes(DTC_KIND_ACTIVE, codes, COUNTOF(codes));
  TEST_ASSERT_EQUAL_UINT8(1, activeCount);
  TEST_ASSERT_TRUE(containsCode(codes, activeCount, DTC_RPM_IRQ_INIT_FAIL));
  TEST_ASSERT_EQUAL_STRING("RPM interrupt core-affinity/init failure",
                           dtcManagerGetName(DTC_RPM_IRQ_INIT_FAIL));

  dtcManagerSetActive(DTC_RPM_IRQ_INIT_FAIL, false);
  uint8_t storedCount =
      dtcManagerGetCodes(DTC_KIND_STORED, codes, COUNTOF(codes));
  TEST_ASSERT_EQUAL_UINT8(1, storedCount);
  TEST_ASSERT_TRUE(containsCode(codes, storedCount, DTC_RPM_IRQ_INIT_FAIL));
}

void test_find_dtc_index_returns_minus_one_for_unknown_code(void) {
  TEST_ASSERT_EQUAL_INT(-1, findDtcIndex(0xFFFFu));
}

void test_dtc_kv_effective_span_is_even_and_nonzero_for_default_eeprom(void) {
  uint16_t span = dtcKvEffectiveSpan();

  TEST_ASSERT_GREATER_THAN_UINT16(0u, span);
  TEST_ASSERT_EQUAL_UINT16(0u, (uint16_t)(span & 1u));
  TEST_ASSERT_TRUE(span <= (ECU_EEPROM_SIZE_BYTES / 2u));
}

void test_dtc_kv_effective_span_returns_zero_when_eeprom_is_too_small(void) {
  hal_mock_eeprom_reset();
  hal_eeprom_init(HAL_EEPROM_FLASH, 32, 0);

  TEST_ASSERT_EQUAL_UINT16(0u, dtcKvEffectiveSpan());
}

// ── mutex balance / re-entrancy guards ──────────────────────────────────────
//
// The mock hal_mutex is backed by std::mutex (non-recursive). Any path that
// accidentally takes dtcManagerMutex twice on the same thread, or leaks a
// lock, hangs indefinitely. Running each public API twice in sequence and
// observing that the test completes and subsequent readers still return data
// is enough to catch both failure modes in a single-threaded suite.

void test_dtc_manager_init_is_idempotent_and_releases_lock(void) {
  dtcManagerInit();
  dtcManagerInit();
  // If the second call deadlocks or leaks the lock, the next mutex-guarded
  // read would hang; the test would never reach UNITY_END.
  (void)dtcManagerCount(DTC_KIND_ACTIVE);
}

void test_dtc_manager_set_active_releases_lock_between_calls(void) {
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);
  dtcManagerSetActive(DTC_PCF8574_COMM_FAIL, true);
  TEST_ASSERT_EQUAL_UINT8(2, dtcManagerCount(DTC_KIND_ACTIVE));
}

void test_dtc_manager_clear_all_releases_lock(void) {
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);
  dtcManagerClearAll();
  dtcManagerClearAll(); // must not deadlock on back-to-back calls
  TEST_ASSERT_EQUAL_UINT8(0, dtcManagerCount(DTC_KIND_STORED));
}

void test_dtc_manager_get_timestamp_releases_lock(void) {
  (void)dtcManagerGetTimestamp(DTC_OBD_CAN_INIT_FAIL);
  (void)dtcManagerGetTimestamp(DTC_OBD_CAN_INIT_FAIL);
  // If the getter forgot to release the mutex, dtcManagerSetActive() below
  // would block forever.
  dtcManagerSetActive(DTC_OBD_CAN_INIT_FAIL, true);
  TEST_ASSERT_EQUAL_UINT8(1, dtcManagerCount(DTC_KIND_ACTIVE));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_dtc_set_active_updates_all_kinds);
  RUN_TEST(test_dtc_deactivate_clears_only_active_flag);
  RUN_TEST(test_dtc_clear_all_resets_all_kinds);
  RUN_TEST(test_dtc_clear_all_preserves_foreign_kv_entries);
  RUN_TEST(test_dtc_timestamp_is_the_rtc_time_when_it_is_fresh);
  RUN_TEST(test_dtc_timestamp_zero_without_rtc_time);
  RUN_TEST(test_dtc_get_codes_respects_output_limit);
  RUN_TEST(test_find_dtc_index_returns_expected_slots);
  RUN_TEST(test_rpm_irq_init_failure_is_reportable_and_persistent);
  RUN_TEST(test_find_dtc_index_returns_minus_one_for_unknown_code);
  RUN_TEST(test_dtc_kv_effective_span_is_even_and_nonzero_for_default_eeprom);
  RUN_TEST(test_dtc_kv_effective_span_returns_zero_when_eeprom_is_too_small);
  RUN_TEST(test_dtc_manager_init_is_idempotent_and_releases_lock);
  RUN_TEST(test_dtc_manager_set_active_releases_lock_between_calls);
  RUN_TEST(test_dtc_manager_clear_all_releases_lock);
  RUN_TEST(test_dtc_manager_get_timestamp_releases_lock);
  RUN_TEST(test_dtc_detail_is_recorded_kept_and_persisted);
  RUN_TEST(test_dtc_every_entry_with_timestamp_and_detail_persists);
  return UNITY_END();
}
