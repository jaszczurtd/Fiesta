#include "ecuPersistence.h"
#include "rpm.h"

#include <hal/core/hal_compiler.h>
#include <hal/core/hal_mutex_once.h>
#include <hal/storage/hal_kv.h>
#include <hal/system/hal_sync.h>

static hal_mutex_t s_persistenceMutex = NULL;
static bool s_controlActive;

hal_status_t ecuPersistenceInit(void) {
  return jh_hal_mutex_create_once(&s_persistenceMutex) != NULL ? HAL_OK
                                                               : HAL_ENOMEM;
}

void ecuPersistenceSetControlActive(bool active) {
  HAL_ATOMIC_STORE(&s_controlActive, active, HAL_ATOMIC_RELEASE);
  if (active && ecuPersistenceInit() == HAL_OK) {
    /* A writer may have passed its last check before the open request.
     * Finish its flash transaction before the valve can open. */
    hal_mutex_lock(s_persistenceMutex);
    hal_mutex_unlock(s_persistenceMutex);
  }
}

bool ecuPersistenceControlActive(void) {
  return HAL_ATOMIC_LOAD(&s_controlActive, HAL_ATOMIC_ACQUIRE);
}

bool ecuPersistenceWritesAllowed(void) {
  if (ecuPersistenceControlActive()) {
    return false;
  }
#ifdef VP37
  return !RPM_isEngineTurning();
#else
  return true;
#endif
}

hal_status_t ecuPersistenceExecute(ecu_persistence_operation_fn operation,
                                   const void *user) {
  if (operation == NULL) {
    return HAL_EINVAL;
  }
  if (!ecuPersistenceWritesAllowed()) {
    return HAL_EBUSY;
  }

  const hal_status_t initStatus = ecuPersistenceInit();
  if (initStatus != HAL_OK) {
    return initStatus;
  }

  hal_mutex_lock(s_persistenceMutex);
  const hal_status_t operationStatus =
      ecuPersistenceWritesAllowed() ? operation(user) : HAL_EBUSY;
  hal_mutex_unlock(s_persistenceMutex);
  return operationStatus;
}

static hal_status_t prepareSpareBank(const void *user) {
  (void)user;
  return hal_kv_prepare_ex();
}

hal_status_t ecuPersistencePrepareStorage(void) {
  return ecuPersistenceExecute(prepareSpareBank, NULL);
}
