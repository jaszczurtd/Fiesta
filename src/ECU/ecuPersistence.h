#ifndef ECU_PERSISTENCE_H
#define ECU_PERSISTENCE_H

#include <hal/core/hal_status.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef hal_status_t (*ecu_persistence_operation_fn)(const void *user);

/** @brief Initialize the shared persistence serializer on core 0. */
hal_status_t ecuPersistenceInit(void);

/**
 * @brief Keep flash writes out of pump operation.
 * @param active Set true before opening the stop valve. The call waits for
 * any flash operation already in progress. Clear only after zeroing the
 * actuator outputs and confirming that the valve output closed. Clearing
 * from the control core takes no lock.
 */
void ecuPersistenceSetControlActive(bool active);

/** @brief Whether pump control currently reserves the flash-free interval. */
bool ecuPersistenceControlActive(void);

/** @brief Whether the pump and Hall input currently permit a write attempt. */
bool ecuPersistenceWritesAllowed(void);

/**
 * @brief Serialize one core-0 storage operation.
 *
 * All ECU EEPROM/KV writes must remain on core 0. The HAL flash provider
 * coordinates interrupts, the other core and DMA around physical writes.
 * @return HAL_EBUSY if pump control or recent Hall edges prohibit flash,
 * HAL_EINVAL without @p operation, or the operation's status. A refusal
 * leaves the callback uncalled.
 */
hal_status_t ecuPersistenceExecute(ecu_persistence_operation_fn operation,
                                   const void *user);

/**
 * @brief Erase the spare key-value bank ahead of the next compaction.
 *
 * A full log compacts into the spare bank and erases it if needed. Erasing
 * stops both cores for tens of milliseconds per flash sector. At start-up
 * this call can prepare the bank before core 1 runs the pump.
 * @return HAL_OK when the spare bank is erased (at once when it already was),
 * HAL_EUNINIT before the key-value store is initialized, or the failure of
 * the erase.
 */
hal_status_t ecuPersistencePrepareStorage(void);

#ifdef __cplusplus
}
#endif

#endif
