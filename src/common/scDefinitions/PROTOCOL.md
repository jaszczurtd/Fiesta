# Serial Configurator protocol

[Polski](PROTOCOL.pl.md) · [Configurator guide](../../SerialConfigurator/README.md)

The Fiesta Serial Configurator talks to ECU, Clocks, and
RTC_Clock over each module's USB CDC port. One text protocol carries module
discovery, parameter reads and writes, authentication, and the request to
enter the bootloader before flashing. Debug log lines share the same stream
and never get mistaken for replies.

Adjustometer does not speak this protocol. The host skips its USB device
during discovery.

Every `SC_*` literal lives in [`sc_protocol.h`](sc_protocol.h). This file
explains how the pieces fit; the headers and the code are the reference for
exact names and values.

## Frames

Each protocol line uses one envelope:

```text
$SC,<seq>,<inner>*<crc8>\n
```

- `$SC,` marks a protocol line. The firmware ignores other lines, and the
  host counts them as `non_sc` and drops them. This is what lets `deb()` and
  `derr()` output share the stream.
- `<seq>` is a 16-bit sequence number chosen by the host. The firmware echoes
  it, so the host can pair replies with requests and skip a late reply to an
  earlier request (`wrong_seq`).
- `<inner>` is the command or reply, for example `SC_GET_META`. It must not
  contain `*`, `\r`, or `\n`.
- `<crc8>` covers the bytes between `$` and `*`. The firmware drops a frame
  with a bad CRC without replying.

Firmware and host compile the same codec from JaszczurHAL
`src/hal/serial/hal_serial_frame.h`. The host finds the JaszczurHAL checkout
through `SC_JASZCZURHAL_DIR`.

## Commands

| Group | Commands | Needs authentication |
|---|---|---|
| Session | `HELLO`, `SC_BYE` | no |
| Reads | `SC_GET_META`, `SC_GET_PARAM_LIST`, `SC_GET_VALUES`, `SC_GET_PARAM`, `SC_GET_GPS` (Clocks only) | no |
| Authentication | `SC_AUTH_BEGIN`, `SC_AUTH_PROVE` | no |
| Parameter writes | `SC_SET_PARAM`, `SC_COMMIT_PARAMS`, `SC_REVERT_PARAMS` | yes |
| Flashing | `SC_REBOOT_BOOTLOADER` | yes |
| Functional test reads (ECU, Clocks) | `SC_TEST_LIST`, `SC_TEST_INFO`, `SC_TEST_PARAM`, `SC_TEST_STATUS` | no |
| Functional test control (ECU, Clocks) | `SC_TEST_SET`, `SC_TEST_RUN`, `SC_TEST_STOP`, `SC_TEST_SKIP` | yes |
| VP37 calibration status (ECU) | `SC_VP37_CAL_STATUS` | no |
| VP37 calibration control (ECU) | `SC_VP37_CAL_CLEAR`, `SC_VP37_CAL_RUN` | yes |

`HELLO` returns the module name, firmware version, build id, and the device
UID. The UID comes from `hal_get_device_uid_hex()`; the other values are
compiled in from `SC_MODULE_TOKEN_*`, `FW_VERSION`, and `BUILD_ID`.

`SC_AUTH_BEGIN` issues a challenge and `SC_AUTH_PROVE` answers it with
HMAC-SHA256 under a key derived from the device UID. A challenge works once,
and a new `HELLO` drops authentication. The firmware counts failed proofs in
`auth_failures` but does not lock anything out yet.

## Session states

| State | Entered by | Accepted |
|---|---|---|
| inactive | start-up, `SC_BYE` | `HELLO` and `SC_BYE` only; other commands get `SC_NOT_READY HELLO_REQUIRED` |
| active | `HELLO` | reads and authentication |
| authenticated | `SC_AUTH_PROVE` with the right answer | parameter writes and `SC_REBOOT_BOOTLOADER` |

The session has no timeout and does not notice a closed port: only `SC_BYE`
ends it. A `HELLO` while it is active starts a new session id and drops
authentication, but the session stays active, and so does a running
configurator test: the host starts every authentication with `HELLO`. The
host's retry sends `HELLO` again only after `SC_NOT_READY HELLO_REQUIRED`.
The other `SC_NOT_READY` replies come from a live session, where a new
`HELLO` would only drop the authentication the retry needs.

`SC_BYE` answers `SC_OK BYE`, ends the session, and clears any pending
challenge. It works without `HAL_ENABLE_CRYPTO`, so every build can close a
session. The GUI sends it to every detected module when it disconnects or
its window closes, and the CLI after every command;
older firmware answers `ERR UNKNOWN`, and the host logs a warning.

While a session is active, each module's `configSessionTick()` mutes the
asynchronous debug log through `hal_debug_set_muted()`. The log comes back as
soon as the session ends.

The log mute alone does not stop both RP2040 cores from writing at once.
JaszczurHAL takes one transmit mutex around every `hal_serial_print` and
`hal_serial_println`. On RP it also flushes the CDC buffer before releasing the
mutex, so a frame leaves the device before the next writer starts.

## Firmware command path

```text
USB CDC frame
  -> hal_serial_session
  -> hal_serial_commands
  -> hal_command_router
  -> sc_command_service
```

`hal_serial_session` checks the frame and handles `HELLO`, `SC_BYE`,
`SC_AUTH_BEGIN`, and `SC_AUTH_PROVE`. `hal_serial_commands` splits the
command name from its arguments and attaches the session and authentication
state. The router looks the command up by exact name and checks its source and
authentication rules. The Fiesta service in
[`sc_command_handlers.c`](sc_command_handlers.c) answers the rest.

`SC_REBOOT_BOOTLOADER` waits until its reply has left the device and only then
enters the bootloader. Modules register their commands for
`HAL_COMMAND_SOURCE_SERIAL_SESSION` only. Allowing the reboot from BLE or LoRa
would first need a way to know that the reply over that link has finished
sending.

## Parameters

Each module lists its parameters as descriptors in `config.{c,cpp}`. The
shared code in [`sc_param_handlers.c`](sc_param_handlers.c) looks them up,
checks ranges, builds the `PARAM_LIST`, `PARAM_VALUES`, and `PARAM` replies,
and packs persisted values into a versioned blob with a CRC32 (PKZIP).

Writes are staged and need an authenticated session. `SC_SET_PARAM` changes
the staged copy, `SC_COMMIT_PARAMS` validates and applies it, and
`SC_REVERT_PARAMS` copies the active values back. ECU and RTC_Clock have writable parameters; Clocks only reports its parameters.

Clocks also reports read-only measurements through `SC_GET_VALUES`:
`abs_kmh` (km/h), `oil_cbar` (0.01 bar), `egt0_c` (before DPF, °C),
`egt1_c` (inside DPF, °C), and `valid`. Bits 0-3 of
`valid` mark ABS, oil, EGT0 and EGT1 respectively. Invalid measurements
are zeroed; clients must check the bits to distinguish them from valid zero.
ABS validity means capture initialized successfully, including at standstill.
Each request takes a new snapshot; oil and EGT expire independently of ECU
communication. The complete catalog and value reply fit a single SC frame.

### Add a parameter

Add a descriptor and its field to the module's values struct, then update
initialization, defaults and validation. Keep the identifier, units and ranges
consistent with the replies. Fields marked `NOT_PERSISTED` do not extend
the saved blob.
`READ_ONLY` controls writes through the protocol; it does not itself exclude
a field from persistence.

For a new persisted field:

1. Assign a new storage schema version. Set the new descriptor's `schema_since`
   to that version; retain existing fields' introduction versions.
2. Pass the new schema to `sc_param_blob_encode()`. A descriptor whose
   `schema_since` is greater than the encoder's schema is silently omitted.
3. Recalculate the blob size including its header and CRC, enlarge read/write
   buffers, and update expected-size and accepted-length checks.
4. Keep old schemas readable. Load defaults before decoding so fields absent
   from an older blob receive defined values, and validate the decoded result.
5. Test old-data migration, new-schema round trips, malformed lengths/CRC,
   rejected values and persistence errors. Commit, reload and verify the new
   field, rather than checking only the staged response.

For example, [`ECU/config.c`](../../ECU/config.c) explicitly encodes schema V2
into 18 bytes and accepts V1/V2 lengths on read. Adding a V3 descriptor alone
would leave that field out of the saved V2 blob even if the save succeeds.
See the [ECU parameter tests](../../ECU/tests/test_ecu_params.cpp) and the
[shared codec tests](../../SerialConfigurator/tests/test_sc_param.c).

| File | Contents |
|---|---|
| [`sc_protocol.h`](sc_protocol.h) | command names, status codes, reply tags, and reply formats; no HAL dependency |
| [`sc_session_vocabulary.h`](sc_session_vocabulary.h) | `fiesta_default_vocabulary`, which gives the JaszczurHAL session Fiesta's command names |
| [`sc_param_types.h`](sc_param_types.h) | `sc_param_descriptor_t`, the `READ_ONLY` and `NOT_PERSISTED` flags, and the `SC_PARAM_SCALAR_I16(...)` macros |
| [`sc_param_handlers.h`](sc_param_handlers.h) | descriptor lookup, range checks, replies, and blob encoding |
| [`sc_command_handlers.h`](sc_command_handlers.h) | command registration, argument parsing, source and authentication rules, the deferred bootloader entry, and the functional test operations a module can plug in |

## Functional tests

The ECU and Clocks offer functional tests to the configurator.

An ECU built with `ECU_FUNCTIONAL_TESTS_ENABLED` offers some of its bench
tests. The test list in `src/ECU/tests.c` marks each test that the
configurator can run. Tests that leave a fault behind (`dtc`), write flash
(`kv`) or never end (`manual`) stay console-only.

Clocks offers five tests of the factory cluster outputs in every image
(`src/Clocks/clocksTests.cpp`): `charge` and `oil` show each lamp lit, off and
blinking, `rpm` and `speed` step the gauges through fixed values and back to
zero, and `buzzer` plays the short, middle and long signal.

The host builds its view from the replies, so a new test or parameter needs
no host change. From the ECU:

```text
SC_TEST_LIST                -> SC_OK TEST_LIST count=5 names=cyclic,random,top,topzero,pot
SC_TEST_INFO cyclic         -> SC_OK TEST_INFO name=cyclic seq=1 params=cyclic_passes,cyclic_cycles
SC_TEST_PARAM cyclic_passes -> SC_OK TEST_PARAM id=cyclic_passes test=cyclic value=4 min=1 max=100 default=4 unit=count
SC_TEST_SET cyclic_passes 2 -> SC_OK TEST_SET id=cyclic_passes value=2
SC_TEST_RUN all             -> SC_OK TEST_RUN name=all
SC_TEST_STATUS              -> SC_OK TEST_STATUS state=running runs=3 test=cyclic src=sc elapsed_ms=4120 seq=1/4 demand_x10=412 position_x10=405 profile=1 rate=228 cycle=2 cycles=6 pass=1 passes=2 last=pot result=stopped
```

From Clocks:

```text
SC_TEST_LIST          -> SC_OK TEST_LIST count=5 names=charge,oil,rpm,speed,buzzer
SC_TEST_INFO rpm      -> SC_OK TEST_INFO name=rpm seq=1 params=step_ms
SC_TEST_PARAM step_ms -> SC_OK TEST_PARAM id=step_ms test=all value=2000 min=1200 max=10000 default=2000 unit=ms
SC_TEST_STATUS        -> SC_OK TEST_STATUS state=running runs=1 test=rpm src=sc elapsed_ms=2140 seq=3/5 step=2 steps=5 value=3000 last=oil result=done
```

- **Sequence.** `seq=1` marks a test that `SC_TEST_RUN all` runs, in list
  order. `seq=i/n` in the status is the step of a running sequence.
- **Parameters.** Parameters are integers with a unit token (`count`, `s`,
  `ms`, `pct_per_s`). A value set here holds until the module resets, then the
  default comes back. The ECU bench console reads and writes the same values
  (`params`, `set <id> <value>`). A parameter reported with `test=all` belongs
  to every test and appears in the `params` of each one. It is still one
  value. Clocks has one such parameter: `step_ms`, the time of every step.
- **Status.** `state`, `runs` (tests started since boot, one-shots included),
  `test`, `src` (`sc` or `console`), `elapsed_ms`, and `last`/`result` of
  the most recent finished test. The ECU adds `demand_x10` and
  `position_x10`: the demanded and measured actuator position in percent of
  the stroke times ten. It leaves both out while the pump calibration or the
  position reading is invalid. Clocks tests move no actuator and never send
  them. Every other key is a progress value of the running test, such as the
  cyclic profile and rate, the random target, the staircase setpoint, or the
  pot phase. A Clocks test reports `step` and `steps`, then `value` (the rpm
  or km/h of the step) for the gauges or `phase` for the rest: the lamp
  state `lit`, `off` or `blink`, or the buzzer signal `short`, `middle` or
  `long`. A host shows unknown keys as they are.
  The cyclic `rate` is the demand rate measured over the last full cycle of
  the profile in progress (200 % of travel per cycle). The stepping profiles
  follow the nominal grid of their step delay and take missed steps on the
  next tick, so it matches the nominal rate however often the control loop
  ticks the test. It is absent until that profile completes its first cycle,
  so it never carries the previous profile's value. The pot test reports its
  configured rate.
  The ECU refreshes the position and progress values only while a host polls,
  because the refresh shares the loop that releases every control step. The
  first `SC_TEST_STATUS` after a pause can return the last published values; a later poll sees
  updates once the controller has performed its next refresh (20 ms interval). Starts and stops show at once.
- **Results.** `done`, `ok`, `failed`, `stopped`, `host_lost`,
  `session_end`, `engine_running`.
- **Refusals.** `SC_BAD_REQUEST unknown_test` for a test the configurator
  cannot run. `SC_NOT_READY ENGINE_RUNNING` when the engine-speed interlock
  refuses. `SC_NOT_READY BUSY` while an earlier request waits for the
  controller core, which takes one request per tick; retry it.

A module does not leave a configurator test running unsupervised. It stops the
test when the session ends (`SC_BYE`, also when the next `HELLO` follows at
once) or when no test command, `SC_TEST_STATUS` included, has arrived for
3 s (`ECU_SC_TESTS_KEEPALIVE_MS`, `CLOCKS_SC_TESTS_KEEPALIVE_MS`). A host
that starts a test keeps polling the status until the test ends.

A Clocks test replaces one output of the cluster and nothing else. The
measurement behind it keeps running, the CAN frames carry measured values,
and the output goes back to its measurement however the test ends. Clocks
has no test console and no RPM interlock, so these commands are the only way
to run its tests.

Functional tests are enabled only in the ECU `BENCH` variant. Its default
`ECU_SC_TESTS_RPM_INTERLOCK=0` leaves the configurator's RPM interlock disabled,
so a bench can use an RPM signal generator with the engine stationary.
Building with `ECU_SC_TESTS_RPM_INTERLOCK=1` makes the ECU refuse to start a
configurator test, and stop one already running, above `ECU_SC_TESTS_RPM_LIMIT`
rpm. Tests started from the bench console belong to the operator; session
end, the keepalive timeout and this RPM interlock do not stop them. The
console has its own optional watch (`watch <ms>`, see the ECU README).

An ECU built without tests answers `count=0`. Modules and older firmware
without the commands answer `SC_UNKNOWN_CMD`. The host shows "No tests available"
for both.

## VP37 calibration

The ECU reports its VP37 start-up calibration and lets the host delete the
stored reference or run the calibration again. Every ECU variant offers these
commands; Clocks answers `SC_UNKNOWN_CMD`.

```text
SC_VP37_CAL_STATUS -> SC_OK VP37_CAL state=ready result=ok attempts=1 stored=1 source=reused min=-1 mid=4108 max=8218 rest=34730 top=26511 ft_x10=200
SC_VP37_CAL_CLEAR  -> SC_OK VP37_CAL_CLEAR
SC_VP37_CAL_RUN    -> SC_OK VP37_CAL_RUN
```

- **State.** `calibrating` while the ECU measures the stroke, waits to repeat
  an attempt, or has accepted `SC_VP37_CAL_RUN` and not finished it.
  `ready` once the actuator can use its calibrated stroke. `stopped` while
  the actuator drive is off, including after a run-time shutdown.
- **Result.** The outcome of the latest attempt: `none` before the first
  one, then `ok`, `already` (the pump was calibrated before), `baseline`
  (the Adjustometer baseline was not ready), `pid` (the position controller
  did not start), `failed` (the sweeps found no qualified stroke),
  `interrupted` (shaft motion at the end of a forced run, a stop valve
  check, the drive or an invalid reading stopped the attempt) or `output`
  (the actuator outputs are missing).
  `attempts` counts the attempts of the current run.
- **Stored reference.** `stored=1` while flash holds a reference for the next
  start. That record can come from an earlier run if the latest save failed.
- **Installed stroke.** `source` says where the stroke in use came from:
  `measured` by one sweep without a usable fuel temperature, `learned` from
  agreeing sweeps, `reused` from the stored reference, or `none` when the
  pump runs without one. With a stroke
  the reply adds `min`, `mid` and `max` on the sensor scale: the
  Adjustometer reading below its baseline, signed. Control works on the
  stroke between them, 0 to 8192 stroke units. With `learned` or `reused`
  it also adds the reference: the Adjustometer values `rest` and `top` the
  sweeps measured at rest and at full stroke, and the fuel temperature
  `ft_x10` in tenths of a degree Celsius. A host ignores keys it does not
  know.

`SC_VP37_CAL_CLEAR` deletes only the reference in flash. The current stroke
stays in use, and the next start measures a new one. With the shaft at rest
and no demand or actuator PWM, the ECU can briefly close the stop valve for
the flash write. It rechecks the operating conditions before resuming drive.

`SC_VP37_CAL_RUN` queues a full calibration. Before the first sweep the ECU
closes the stop valve to stop a running engine and checks that the output
reads closed. The shaft may still coast. The stop valve stays closed
throughout the sweeps. The ECU ignores the stored reference and attempts to
save the new one when two sweeps agree. While the shaft turns, flash retains
its previous contents. A failure after a successful save leaves the new
reference in flash.

If the shaft still turns at the end of a forced attempt, the ECU reports
`state=calibrating result=interrupted` while a retry is pending. The stop
valve stays closed and actuator PWM stays at zero. Once 500 ms have passed
without a Hall edge and the retry interval has elapsed, the ECU repeats the
measurement. A successful forced run reopens the valve with the shaft at
rest. Ordinary start-up calibration also permits cranking. If all attempts
fail, the drive stays off until the next forced run or start.

The calibration runs on the core that serves the configurator, so the ECU
does not answer while an attempt runs: about 1.5 s, up to about 12 s when
the sweeps time out, and up to 8 s more while the Adjustometer has no
baseline. A run makes up to three attempts, at least a second apart. A host
keeps the session, tolerates timeouts in that time, and polls
`SC_VP37_CAL_STATUS` until `state` leaves `calibrating`.

Both actions require authentication. The ECU can return the following refusals.

- `SC_NOT_READY BUSY` for `SC_VP37_CAL_CLEAR` if the shaft is turning, the
  actuator has a nonzero demand or PWM, or a calibration or functional test
  is in progress. The ECU leaves the reference in flash.
- `SC_NOT_READY BUSY` for `SC_VP37_CAL_RUN` while a calibration runs or waits
  to repeat, or while a functional test runs.
- `SC_NOT_READY STORAGE_FAILED` for `SC_VP37_CAL_CLEAR` if the flash write
  fails.

While the ECU calibrates, it refuses functional tests with
`SC_NOT_READY BUSY` and bench console test commands with a message. The
console `X` ends the repeats and leaves the drive off.

## Device identity

Each module shows up on USB as its own device, so the host can tell modules
apart even with several boards connected:

```text
/dev/serial/by-id/usb-Jaszczur_Fiesta_ECU_DE62A875579C612A-if00
/dev/serial/by-id/usb-Jaszczur_Fiesta_Clocks_E6625887D3475937-if00
```

| USB field | Value | Source |
|---|---|---|
| `iManufacturer` | `Jaszczur` | `identity.usbManufacturer` in `.vscode/jaszczurhal.project.json` |
| `iProduct` | `Fiesta <Module>` | `identity.usbProduct` in the same file |
| `iSerialNumber` | 16 hex digits of the flash unique id | read at run time by the JaszczurHAL RP USB code |

The same UID appears in the `HELLO` reply. The host discovers modules through
the `usb-Jaszczur_Fiesta_*` entries. After flashing, it waits for the entry with
the same UID to come back before it sends the post-flash `HELLO`.

## Flashing

`jh-vscode build` writes `firmware.uf2` under the selected module's
`.build/<target>/<assembly>/` directory, or its `variants/<variant>/`
subdirectory. It does not create a Fiesta manifest. The Fiesta bootstrap
creates and verifies `firmware.manifest.json` next to the image; direct builds
need the separate [manifest preparation step](../../../doc/BUILDING.md#prepare-a-configurator-manifest).

The host requires `module_name`, `fw_version`, `build_id` and the UF2's
`sha256`. `uf2_file` is optional when the UF2 is selected explicitly. It must
be a filename without a path when present, and is required to resolve an image
from a manifest-only selection. The Fiesta helper always writes it.

The host rejects a manifest with a missing required field, a path in
`uf2_file`, or a checksum that does not match the UF2. It checks the checksum again right
before the reboot, so choosing a manifest is enough to pick the image. The
optional `signature` field is read but not verified; ed25519 verification is
not implemented.

The configurator's flash flow then authenticates, sends
`SC_REBOOT_BOOTLOADER`, waits for the BOOTSEL drive, copies the UF2, waits for
the module to come back, and checks its `HELLO`. The steps are listed in the
[Serial Configurator README](../../SerialConfigurator/README.md#flash-firmware).

The VS Code upload task goes through JaszczurHAL `jh-vscode upload`, which
checks the port against the module's USB identity before it flashes. The rules
are in the JaszczurHAL `vscode/README.md`.

## Host behaviour on a noisy link

- **Bad frames.** When a byte drop eats the leading `$`, the host restores it,
  checks CRC and sequence number as usual, and counts the frame as `repaired`.
  The first corrupt frame shortens the wait to 60 ms instead of the full
  `SC_TRANSPORT_PRIMARY_TIMEOUT_MS` (400 ms). The firmware never resends on its
  own, so the host reopens the port and retries.
- **Late replies.** Frames with an earlier sequence number count as
  `wrong_seq` and are skipped.
- **Log lines.** Lines without `$SC,` count as `non_sc`. They never reach the
  reply parser.

A timeout reports the byte, line, `non_sc`, bad-frame, `wrong_seq`,
`repaired`, and overflow counters, along with the first unexpected lines
(cut to 80 characters). Define `SC_DEBUG_DEEP` in
[`config.h`](../../SerialConfigurator/src/config.h) to log every frame and
every drive scan to stderr.
