#include "sc_protocol.h"
#include "sc_time.h"
#include "sc_transport.h"

#include <hal/serial/hal_serial_frame.h>
#include <jb/serial.h>

#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static bool expect_request(int master, uint16_t sequence, const char *request) {
  char line[HAL_SERIAL_FRAME_LINE_MAX];
  for (size_t used = 0; used < sizeof(line); ++used) {
    struct pollfd input = {.fd = master, .events = POLLIN};
    if (poll(&input, 1, 2000) != 1 || read(master, line + used, 1) != 1) {
      return false;
    }
    if (line[used] == '\n') {
      char payload[SC_TRANSPORT_RESPONSE_MAX];
      uint16_t received = 0;
      line[used] = '\0';
      return hal_serial_frame_decode(line, &received, payload,
                                     sizeof(payload)) &&
             received == sequence && strcmp(payload, request) == 0;
    }
  }
  return false;
}

static bool send_response(int master, uint16_t sequence, const char *response,
                          bool fragmented) {
  char line[HAL_SERIAL_FRAME_LINE_MAX + 1];
  size_t size = 0;
  if (!hal_serial_frame_encode(sequence, response, line, sizeof(line) - 1,
                               &size)) {
    return false;
  }
  line[size++] = '\n';
  size_t sent = 0;
  if (fragmented) {
    sent = size / 2;
    if (write(master, line, sent) != (ssize_t)sent) {
      return false;
    }
    sc_time_sleep_ms(15);
  }
  return write(master, line + sent, size - sent) == (ssize_t)(size - sent);
}

static bool emulate_firmware(int master, int ready, int queued) {
  static const char noise[] = "diagnostic\r\n$SC,broken*00\n";
  char marker = '\0';
  return expect_request(master, 1, "HELLO") &&
         write(master, noise, sizeof(noise) - 1) ==
             (ssize_t)(sizeof(noise) - 1) &&
         send_response(master, 9, "WRONG SEQUENCE", false) &&
         send_response(master, 1, SC_REPLY_HELLO_HEAD " fixture", true) &&
         read(ready, &marker, 1) == 1 && marker == 'R' &&
         send_response(master, 2, "STALE RESPONSE", false) &&
         write(queued, "Q", 1) == 1 &&
         expect_request(master, 2, SC_CMD_GET_VALUES) &&
         send_response(master, 2, SC_REPLY_NOT_READY_HELLO_REQUIRED, false) &&
         expect_request(master, 3, "HELLO") &&
         send_response(master, 3, SC_REPLY_HELLO_HEAD " fixture", false) &&
         expect_request(master, 4, SC_CMD_GET_VALUES) &&
         send_response(master, 4, "OK FIXTURE", true);
}

static bool exchange(const char *device, int ready, int queued) {
  ScTransport transport;
  sc_transport_init_default(&transport);
  char response[SC_TRANSPORT_RESPONSE_MAX] = {0};
  char error[256] = {0};
  char marker = '\0';
  const bool ok =
      sc_transport_send_hello(&transport, device, response, sizeof(response),
                              error, sizeof(error)) &&
      strcmp(response, SC_REPLY_HELLO_HEAD " fixture") == 0 &&
      write(ready, "R", 1) == 1 && read(queued, &marker, 1) == 1 &&
      marker == 'Q' &&
      sc_transport_send_sc_command(&transport, device, SC_CMD_GET_VALUES,
                                   response, sizeof(response), error,
                                   sizeof(error)) &&
      strcmp(response, "OK FIXTURE") == 0;
  if (!ok) {
    (void)fprintf(stderr, "serial exchange failed: %s (%s)\n", error, response);
  }
  /* The PTY has no Fiesta by-id link. A scan removes its cached port. */
  static ScTransportCandidateList candidates;
  if (!sc_transport_list_candidates(&transport, &candidates, error,
                                    sizeof(error))) {
    (void)fprintf(stderr, "could not reconcile the port cache: %s\n", error);
    return false;
  }
  jb_serial_t *reopened = NULL;
  const bool released = jb_serial_open(device, 115200u, &reopened) == HAL_OK;
  jb_serial_close(reopened);
  if (!released) {
    (void)fprintf(stderr, "port cache kept its lock after reconciliation\n");
  }
  return ok && released;
}

int main(void) {
  int master = posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
    perror("open PTY");
    return 1;
  }
  const char *device = ptsname(master);
  const int slave = device != NULL ? open(device, O_RDWR | O_NOCTTY) : -1;
  int queued[2], ready[2];
  if (slave < 0 || pipe(queued) != 0 || pipe(ready) != 0) {
    perror("set up PTY fixture");
    return 1;
  }
  const pid_t child = fork();
  if (child < 0) {
    perror("fork firmware fixture");
    return 1;
  }
  if (child == 0) {
    (void)close(queued[0]);
    (void)close(ready[1]);
    _exit(emulate_firmware(master, ready[0], queued[1]) ? 0 : 1);
  }

  (void)close(queued[1]);
  (void)close(ready[0]);
  const bool ok = exchange(device, ready[1], queued[0]);
  (void)close(ready[1]);
  (void)close(queued[0]);
  (void)close(slave);
  (void)close(master);
  int status = 0;
  if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
      WEXITSTATUS(status) != 0) {
    (void)fprintf(stderr, "firmware fixture did not complete its exchanges\n");
    return 1;
  }
  return ok ? 0 : 1;
}
