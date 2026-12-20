# SerialConfigurator

[Polski](README.pl.md) · [Fiesta overview](../../README.md) · [Protocol](../common/scDefinitions/PROTOCOL.md)

SerialConfigurator is a Linux C/GTK4 application for discovering Fiesta USB
modules, reading and changing settings, flashing firmware and running ECU
bench tests. A CLI shares its core library for discovery, settings, GPS,
tests and authenticated bootloader entry. The complete firmware update flow
runs in the GUI.

## Build

Run from `src/SerialConfigurator`. On Debian-compatible Linux, install:

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config libgtk-4-dev dpkg-dev python3
```

`libshumate-dev` enables the OpenStreetMap view; without it the map tab shows
a placeholder. `valgrind`, `clang-tidy` and `clang-tools` enable the local
quality targets. The [Fiesta setup](../../doc/BUILDING.md) installs these too.

With the JaszczurHAL submodule initialized, prepare its pinned jhbase
dependency before configuring SerialConfigurator. If you use a separate HAL
checkout, run its copy of `scripts/ensure_jhbase.sh` and point
`SC_JASZCZURHAL_DIR` at that checkout.

```bash
bash ../JaszczurHAL/scripts/ensure_jhbase.sh
cmake -S . -B build
cmake --build build
./build/serial-configurator
```

CMake uses `SC_JASZCZURHAL_DIR=../JaszczurHAL`, the Fiesta submodule. For a
separate checkout, configure with `-DSC_JASZCZURHAL_DIR=/absolute/path/to/JaszczurHAL`.
The build requires the HAL frame codec and crypto/authentication sources and
stops if they are missing. It compiles `hal_serial_frame.h`, `hal_crypto.cpp`
and `hal_sc_auth.cpp` into the core instead of maintaining local copies.
The latter two provide Base64, MD5, SHA-256/HMAC-SHA256, ChaCha20-Poly1305 and
the same UID-based authentication as firmware, through `sc_crypto.h` and `sc_auth.h`.

## Discover and select a module

Click **Detect Fiesta Modules**. A background scan sends `HELLO` to candidates
under `/dev/serial/by-id/usb-Jaszczur_Fiesta_*`, reads metadata and parameter
catalogues, and probes each `SC_GET_PARAM` value against its range/default
metadata. The window shows `Detecting...` while scanning. A valid response
turns the corresponding module indicator green; the log shows discovery details.
All candidates are checked so duplicate instances can be reported as ambiguous.
Double-click a detected module to open its page in the Values tab.

A module mutes its debug log while a configurator session is active, and the
session has no timeout. **Disconnect** sends `SC_BYE` to the detected modules,
clears detected state and returns indicators to red. Closing the window, or
Ctrl-C and SIGTERM, ends the sessions the same way; while detection or
flashing runs, the window closes once it finishes. The CLI sends `SC_BYE`
after every command.

The module registry selects ECU, Clocks and RTC_Clock for this
protocol. Adjustometer and VP37TestBench are not configurator targets.
Read-only operations need no authentication:

```bash
./build/serial-configurator-cli detect
./build/serial-configurator-cli list
./build/serial-configurator-cli meta --module ECU
./build/serial-configurator-cli param-list --module ECU
./build/serial-configurator-cli get-values --uid E661A4D1234567AB
./build/serial-configurator-cli get-param nominal_rpm --module ECU
```

The UID above is an example; select the one reported for your board.
Use `--module`, `--uid` or `--port` to resolve the target. Ambiguous selection
is rejected. Parameter output includes inferred `BOOL`, `INT`, `UINT`,
`FLOAT` or `TEXT` types.

## Change settings

ECU exposes writable thresholds stored in a versioned KV blob. RTC_Clock
accepts `rtc_year/month/day/hour/minute/second` in CET/CEST and stores them in
its RTC as UTC. Read-only `rtc_integrity` is 1 only while the RTC holds trusted
UTC. Commit validates the whole date, including leap years.
Clocks expose read-only, non-persisted thresholds.

In the GUI Values tab, edit the ECU fields and choose **Use**, then **Save**
to validate and apply them. **Revert** restores staging from active values.
Writing requires authentication. The CLI supports the same steps:

```bash
./build/serial-configurator-cli set-param --id nominal_rpm --value 900 --module ECU
./build/serial-configurator-cli commit-params --module ECU
./build/serial-configurator-cli revert-params --module ECU
```

For a single change in one authenticated session:

```bash
./build/serial-configurator-cli set-and-commit --id nominal_rpm --value 900 --module ECU
```

On commit failure, `set-and-commit` attempts to revert staging.
[The protocol guide](../common/scDefinitions/PROTOCOL.md#parameters) explains
storage schemas and how to extend the catalogue without losing saved values.

### RTC_Clock date and time

The RTC_Clock page shows a calendar for the date and three fields for the
CET/CEST time. The computer's time zone does not change what you enter. The
calendar keeps to the years the module reports, 2000-2099 in the current
firmware. A line above the form tells whether the clock keeps trusted time.

**Set date and time** sends all six values, even when you changed only the
minute, and then commits them. The first error stops the write, and the page
asks the module to drop the staged values; the status line under the form
shows what failed, including a failed drop. After a successful write the
page reads the clock again. **Read from device** shows the time the clock
keeps now and needs no authentication. Setting stays unavailable until the
first successful read.

## Flash firmware

Prepare the selected UF2 and its [manifest](../../doc/BUILDING.md#prepare-a-configurator-manifest).
Each GUI module section has image and optional manifest pickers, remembers
paths in `flash-paths.json`, and shows progress. The picker starts in the
remembered directory, then tries the sibling picker's directory and the
module-local `./<Module>/.build` directory when available.

The manifest requires `module_name`, `fw_version`, `build_id` and `sha256`.
Optional `uf2_file` resolves the image beside the manifest when only a manifest
is selected; it must be a filename without path components. `signature` is
parsed but not verified: ed25519 verification is not implemented.

The update performs these steps:

1. Check UF2 format, manifest, module identity and SHA-256.
2. Authenticate with `HELLO`, `SC_AUTH_BEGIN` and `SC_AUTH_PROVE` using HMAC-SHA256 and a key derived from the device UID. Each challenge is consumed once; a new `HELLO` clears authentication.
3. Send `SC_REBOOT_BOOTLOADER` and wait for its acknowledgment.
4. Find the BOOTSEL drive under `/media/$USER` or `/run/media/$USER` (`RPI-RP2*` or `RP2350`).
5. Copy UF2 in chunks, then wait for the same UID under `/dev/serial/by-id/`.
6. Read `HELLO` again and, when requested by the operation, check firmware version against the manifest.

The progress bar pulses while waiting and shows a fraction during copying.
Detection, other modules' Flash buttons and all image pickers are disabled
while the update runs. `ScFlashStatus` distinguishes failures such as
`MANIFEST_MODULE_MISMATCH`, `BOOTSEL_TIMEOUT` and `POST_FLASH_FW_MISMATCH`.

The CLI can authenticate and request bootloader entry:

```bash
./build/serial-configurator-cli reboot-bootloader --module ECU \
  --manifest /path/to/firmware.manifest.json
```

This command does not perform the GUI's UF2 copy and reconnection sequence.

## Clocks readings and map

The visible Clocks Values page polls once a second. ABS speed is shown in km/h, oil
pressure in bar and both EGT channels in °C. An unavailable or expired
measurement is shown as `--`; a transport failure also clears the readings.
Polling pauses and readings clear during detection and flashing. Hidden pages
do not poll. Numeric output follows the desktop locale. Clocks parameters are read-only.
The map reads GPS from Clocks and clears its old marker when the fix, module
or USB connection disappears; polling resumes after detection.

DPF is visible as inactive. It cannot be detected, selected for flashing or
given a firmware path. Existing saved paths for the retired module are discarded.


## Read GPS

```bash
./build/serial-configurator-cli get-gps --module Clocks
```

Clocks reports availability, latitude, longitude, speed and UTC epoch through
`SC_GET_GPS`. The GUI GPS View polls every 4 seconds. With libshumate it shows
an OpenStreetMap marker and recenter control; otherwise it shows a placeholder.

## Run functional tests

The ECU and Clocks Values pages have Settings and Tests sub-tabs. The ECU
offers its bench tests of the VP37 actuator. Clocks offers five tests of the
factory cluster: the charge lamp, the oil pressure lamp, the tachometer, the
speedometer and the buzzer.

Tests are discovered through `SC_TEST_LIST` and shown with descriptions,
parameters, Defaults and Run controls. A parameter that all tests share, such
as the Clocks step time, has one field above the test cards. **Run sequence**
starts tests marked for the sequence; **Skip** and **Stop** affect the running
test. Firmware without tests or without the commands shows **No tests
available**.

Run authenticates, sends the edited parameters and starts the test. Parameters
last until the module resets. The status panel shows test, initiator, sequence
step, elapsed time, test-specific progress and last result. For the ECU it
also shows the demanded and measured actuator position; when the ECU cannot
report them, the panel says so.
It polls every 250 ms while its test runs, including when another tab is shown.
The module stops the test on session end or after 3 seconds without test
commands. Closing, disconnecting or detecting again therefore stops it; a
Clocks output then returns to its measurement.

ECU functional tests require the `BENCH` image, whose configurator RPM
interlock is disabled by default (`ECU_SC_TESTS_RPM_INTERLOCK=0`). Building
ECU with the option set to `1` refuses or stops configurator tests above
`ECU_SC_TESTS_RPM_LIMIT` rpm. Clocks tests are part of every Clocks image and
have no interlock.

```bash
./build/serial-configurator-cli test-list --module ECU
./build/serial-configurator-cli test-set --id cyclic_passes --value 2 --module ECU
./build/serial-configurator-cli test-run all --module ECU
./build/serial-configurator-cli test-status --module ECU
./build/serial-configurator-cli test-skip --module ECU
./build/serial-configurator-cli test-stop --module ECU
./build/serial-configurator-cli test-set --id step_ms --value 3000 --module Clocks
./build/serial-configurator-cli test-run rpm --module Clocks
```

`test-run` follows progress once a second; Ctrl-C requests a stop. Exit status
is 0 when every finished test reports `done` or `ok`, otherwise 6. See
[functional test rules](../common/scDefinitions/PROTOCOL.md#functional-tests)
for interlocks, console-only tests and status freshness.

## Reset or repeat the VP37 calibration

The ECU page also has a **VP37 calibration** sub-tab. It shows whether the
actuator is ready to use its calibrated stroke, the result of the latest start-up
attempt, where the stroke in use comes from, its MIN, MID and MAX, and
whether flash holds a reference for the next start. Positions are
Adjustometer frequencies below its baseline, in Hz. The panel refreshes once
a second while it is visible. Firmware without these commands shows a
message instead.

Both buttons ask for confirmation.

- **Reset saved min/mid/max** deletes the reference in flash. The current
  stroke stays in use until the next start, which measures a new one. Stop
  the engine and release the pedal first. With the shaft at rest and the
  drive idle, the ECU can close the stop valve briefly for the flash write.
  A turning shaft, active drive, calibration or functional test blocks the
  erase.
- **Force calibration** closes the stop valve to stop a running engine before
  the first sweep. The valve stays closed throughout the sweeps, even if the
  shaft is still coasting. If the shaft still turns at the end of the
  attempt, the ECU keeps the valve closed and the actuator PWM at zero.
  It waits for 500 ms without a Hall edge before repeating the measurement.
  A successful forced calibration reopens the valve with the shaft at rest.
  Ordinary start-up calibration also permits cranking. If all attempts
  fail, the drive stays off until the next forced calibration or start.

The ECU does not answer while it sweeps, so the window can pause for a moment
when a poll hits a sweep. The panel says that it waits and shows the result
once the ECU answers again. The ECU refuses a forced calibration while one
already runs or waits to repeat, and while a functional test runs. A long
coast can outlast the configurator's 90 s wait. Refresh the status to see
whether the ECU has completed its retry.

```bash
./build/serial-configurator-cli vp37-cal-status --module ECU
./build/serial-configurator-cli vp37-cal-clear --module ECU
./build/serial-configurator-cli vp37-cal-run --module ECU
```

`vp37-cal-run` waits until the ECU reports how the calibration ended. It exits
with 0 only when the pump runs calibrated, otherwise with 6. See
[VP37 calibration](../common/scDefinitions/PROTOCOL.md#vp37-calibration) for
the replies and refusals.

## Tests

```bash
./scripts/desktop-build.sh test
ctest --test-dir build -N
```

The first command builds and runs tests; the second lists the configured
cases without executing them. Coverage includes selectors, discovery, frame
and reply parsing, authentication/crypto, manifests, parameter transactions,
GPS, functional tests, the VP37 calibration, serial deadlines and
`HELLO_REQUIRED` recovery.
Flash tests use mock transport and temporary BOOTSEL/by-id directories;
they do not demonstrate physical USB upload. GTK adds checks for the progress
bar, the Tests and VP37 calibration tabs, live Clocks readings, the
RTC_Clock date and time form,
the session end on window close and the module double-click, including C and
Polish locales.
The desktop helper, full gate and CI use the same display runner, which
starts Xvfb when no display is available. Missing Xvfb or a required locale
fails the live-view tests instead of skipping them.

CMake maintains the test list, including `serial-configurator-cli-selectors-tests`.
Keep `-Wall -Wextra -Werror` enabled. The
[CI workflow](../../.github/workflows/serial-configurator-tests.yml) builds
GUI/CLI and runs tests, Valgrind and clang-tidy.

## Package and editor

```bash
./scripts/desktop-build.sh package
```

The package is `build/*.deb`. Installation adds **Fiesta USB Configurator**
to desktop menus, using `scripts/icon.png`.

| Shortcut | VS Code task | Action |
|---|---|---|
| Ctrl+Shift+1 | `Project: Build` | Configure and compile. |
| Ctrl+Shift+2 | `Project: Upload` | Build and launch the application. |
| Ctrl+Shift+5 | `Project: Test` | Build and run CTest. |
| Ctrl+Shift+6 | `Project: Refresh IntelliSense` | Configure with `CMAKE_EXPORT_COMPILE_COMMANDS=ON` and regenerate `c_cpp_properties.json`. |
| Ctrl+Shift+7 | `Project: Clean` | Remove `build/`. |

Copy matching entries from `.vscode/keybindings.reference.json` into your
VS Code user keybindings (`~/.config/Code/User/keybindings.json` on Linux).

## Source map

`src/ui/main.c` calls `sc_app_run()`, and `sc_app.c` assembles the window.
`sc_detection.c` runs background discovery, `sc_module_details.c` renders
details, and `sc_flash_tab.c`, `sc_values_tab.c`, `sc_map_tab.c`,
`sc_tests_tab.c` and `sc_vp37_cal_tab.c` implement their respective views.

`src/core/sc_core.c` coordinates discovery and sessions. `sc_transport.c`
uses jhbase for serial I/O. On Linux it discovers Fiesta modules through
`/dev/serial/by-id`. The Win32 transport selects COM ports by USB product
name. `sc_flash.c`, `sc_gps.c`,
`sc_tests.c` and `sc_vp37_cal.c` implement the corresponding operations;
`sc_text.c` and
`sc_time.c` provide shared text and timing helpers. `src/cli/sc_cli_main.c`
dispatches commands to the adjacent command, selector and output modules.
The manifest reader in `src/common/firmware_manifest` also serves the
Fiesta bootstrap.
