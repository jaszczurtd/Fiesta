#include <assert.h>
#include <stdint.h>
static uint32_t clock_ms;
static unsigned high_calls, status_calls;
uint32_t hal_millis(void) { return clock_ms; }
void readHighValues(void) { ++high_calls; }
void CAN_updaterecipients_01(void) { ++status_calls; }

#include "start.c"

static void reset(uint32_t now) {
  clock_ms = now;
  high_calls = status_calls = 0;
  start_resetFastIOCadence();
}
static void poll(uint32_t now) {
  clock_ms = now;
  start_tickFastIO();
}
int main(void) {
  reset(0);
  for (uint32_t now = 0; now <= 1000; now += 10) {
    poll(now);
  }
  // 62 ms sampling: 16 calls, even when polls land on 10 ms boundaries.
  assert(high_calls == 16 && status_calls == 20);

  reset(0);
  poll(1000); // A long pause serves only the newest snapshot.
  assert(high_calls == 1 && status_calls == 1);
  poll(1001);
  assert(high_calls == 1 && status_calls == 1);
  poll(1050);
  assert(high_calls == 1 && status_calls == 2);
  poll(1054); // The 17th sampling slot, not 62 ms after the late poll.
  assert(high_calls == 2 && status_calls == 2);

  const uint32_t start = UINT32_MAX - 10u;
  reset(start);
  poll(start + 49u);
  assert(high_calls == 0 && status_calls == 0);
  poll(start + 50u);
  assert(high_calls == 0 && status_calls == 1);
  poll(start + 61u);
  assert(high_calls == 0 && status_calls == 1);
  poll(start + 62u);
  assert(high_calls == 1 && status_calls == 1);
  poll(start + 100u);
  assert(high_calls == 1 && status_calls == 2);
  return 0;
}
