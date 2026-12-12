#ifndef SC_MOCK_ECU_H
#define SC_MOCK_ECU_H

/*
 * Mock module for host tests: a transport that answers HELLO, the
 * authentication handshake and the SC_TEST_* commands the way the
 * firmware does (sc_command_handlers.c), with switches for the refusals.
 * It answers as the ECU, or as Clocks when @c clocks is set: five cluster
 * tests that share the step_ms parameter and report no actuator. The ECU
 * also answers the SC_VP37_CAL_* commands.
 * The handshake itself is exercised in test_sc_phase8_host.c; here any
 * SC_AUTH_PROVE is accepted.
 */

#include <stdbool.h>
#include <stdint.h>

#include "sc_core.h"
#include "sc_transport.h"

#define MOCK_PATH "/dev/mock/ttyACM0"

/* SC_VP37_CAL_STATUS replies of the mock ECU. */
#define MOCK_VP37_READY                                                        \
  "SC_OK VP37_CAL state=ready result=ok attempts=1 stored=1 source=reused "    \
  "min=-12 mid=388 max=789 rest=-15 top=786 ft_x10=254"
#define MOCK_VP37_CALIBRATING                                                  \
  "SC_OK VP37_CAL state=calibrating result=none attempts=0 stored=1 "          \
  "source=none"

typedef struct {
  bool clocks;         /* true: answer as Clocks instead of the ECU. */
  bool tests_compiled; /* false: firmware without SC_TEST_* at all. */
  bool production;     /* true: commands present, empty catalog. */
  bool authenticated;
  bool engine_running;
  unsigned busy_replies; /* BUSY answers before a request is taken. */
  int32_t cyclic_passes;
  int32_t step_ms; /* Clocks: the parameter all tests share. */
  char last_run[32];
  char last_set[64];
  unsigned sets; /* accepted SC_TEST_SET commands */
  unsigned stops;
  unsigned skips;
  unsigned sent;
  const char *status_reply;
  /* VP37 calibration (SC_VP37_CAL_*); Clocks never has it. */
  bool vp37_compiled;      /* false: firmware without the commands. */
  bool vp37_busy;          /* A calibration or functional test is pending. */
  bool vp37_drive_active;  /* The actuator drive blocks a flash erase. */
  bool vp37_storage_fails; /* SC_VP37_CAL_CLEAR answers STORAGE_FAILED. */
  /* Status reads after a run: first this many fail on the transport (the
   * ECU blocked by an attempt), then this many report calibrating, then
   * vp37_status_reply. */
  unsigned vp37_silent_polls;
  unsigned vp37_calibrating_polls;
  const char *vp37_status_reply;
  unsigned vp37_status_reads; /* SC_VP37_CAL_STATUS commands received */
  unsigned vp37_clears;       /* accepted SC_VP37_CAL_CLEAR */
  unsigned vp37_runs;         /* accepted SC_VP37_CAL_RUN */
} MockEcu;

/** State of the one mock ECU; reset by sc_mock_ecu_reset(). */
extern MockEcu s_ecu;

void sc_mock_ecu_reset(void);

/** Transport operations that talk to the mock ECU. */
extern const ScTransportOps k_mock_ecu_ops;

/** Module index of the mock: the ECU, or Clocks when @c clocks is set. */
size_t sc_mock_ecu_module_index(void);

/** Core with the mock detected at sc_mock_ecu_module_index(). Set @c clocks
 *  before the call. */
bool sc_mock_ecu_detected_core(ScCore *core);

#endif /* SC_MOCK_ECU_H */
