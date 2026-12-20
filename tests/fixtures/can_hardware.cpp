#include <cassert>
#include <cstdlib>
#include <hal/can/hal_can.h>
#include <hal/gpio/hal_gpio.h>
#include <hal/spi/hal_spi.h>
#include <hal/system/hal_system.h>

#if defined(TEST_CAN_OBD)
#include "obd-2.h"
#elif defined(TEST_CAN_FIESTA_CLOCK)
extern "C" hal_status_t clockCanInit(void);
#else
#include "can.h"
#endif

extern "C" {
void watchdog_feed(void) {}
void hal_watchdog_feed(void) {}
uint32_t hal_millis(void) { return 0; }
void hal_gpio_set_mode(uint8_t, hal_gpio_mode_t) {}
void hal_gpio_write(uint8_t, bool) {}
void rtcSyncInit(uint32_t) {} // Fiesta_clock resets its GPS sync state first
hal_status_t hal_spi_init(uint8_t, uint8_t, uint8_t, uint8_t) { return HAL_OK; }
hal_status_t hal_can_create_with_retry(const hal_can_config_t *cfg, uint8_t,
                                       void (*)(void), int, void (*)(void),
                                       hal_can_t *) {
  assert(cfg->backend == HAL_CAN_BACKEND_MCP2515);
  assert(cfg->mcp2515.bitrate_hz == 250000);
  assert(cfg->mcp2515.oscillator_hz == 16000000);
  assert(cfg->mcp2515.spi_bus == EXPECTED_SPI_BUS);
  assert(cfg->mcp2515.cs_pin == EXPECTED_CS_PIN);
  assert(cfg->mcp2515.one_shot_tx == EXPECTED_ONE_SHOT);
  assert(cfg->mcp2515.sleep_wakeup);
  std::exit(0); // The test ends at the HAL device creation boundary.
}
}
int main() {
  (void)CAN_INIT_CALL;
  return 1;
}
