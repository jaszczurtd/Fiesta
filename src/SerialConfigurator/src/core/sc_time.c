/**
 * @file sc_time.c
 * @brief Monotonic clock and sleep shared by the host polling loops.
 */

#include "sc_time.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

uint64_t sc_time_monotonic_ms(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0u;
  }
  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
#endif
}

void sc_time_sleep_ms(uint32_t ms) {
  if (ms == 0u) {
    return;
  }
#ifdef _WIN32
  Sleep(ms);
#else
  struct timespec req;
  req.tv_sec = (time_t)(ms / 1000u);
  req.tv_nsec = (long)((ms % 1000u) * 1000000L);
  (void)nanosleep(&req, NULL);
#endif
}
