# Project status and next steps

[Polski](STATUS.pl.md) · [Home](../README.md)

Fiesta is a working prototype of a distributed vehicle-control system.
ECU and VP37 development uses an engine on a separate steel-frame stand.
Clocks and ECU supervisory functions have been used in the car without VP37
actuation. The complete installation, including VP37, has not been validated
in a road-going car.

## What is available

| Area | Current scope | Where to start |
| --- | --- | --- |
| ECU and VP37 | Position control, calibration, diagnostics and bench measurements. The optional start/idle supervisor is disabled by default; driver demand feeds the position loop directly. | [ECU setup](../src/ECU/README.md) |
| Live and saved measurements | ECU BENCH build/upload, serial capture, live charts and offline comparisons. | [Viewer](../tools/vp37-viewer/README.md) |
| Dashboard | Factory gauges, TFT readings, warnings and output tests. | [Clocks](../src/Clocks/README.md) |
| Time and temperature | RTC, GPS time synchronization, CAN publication and a local display. | [Fiesta_clock](../src/Fiesta_clock/README.md) |
| Position sensing | Adjustometer coil-ratio measurement and I²C feedback. | [Adjustometer](../src/Adjustometer/README.md) |
| Configuration | Linux GUI and CLI for discovery, settings and functional tests; firmware upload in the GUI. | [SerialConfigurator](../src/SerialConfigurator/README.md) |
| DPF | Inactive configurator entry; no firmware, discovery or upload support. | [System architecture](../ARCHITECTURE.md) |

## Hardware and firmware

A PCB design in the repository does not by itself establish firmware compatibility.
Check the board revision as well as the processor assembly before uploading.

| Hardware | Firmware relationship | Remaining work or constraint |
| --- | --- | --- |
| Earlier ECU wiring with a PCF8574A at `0x38` on the shared I²C0 | No longer matches the current firmware, which looks for the expander on I²C1 and drives the PWM pins for non-inverting drivers. | Build a firmware revision from before the bus split for this board. |
| [ECU PCB 3](../Fiesta_pcbs/ecu/README.md) with Waveshare RP2350-Plus or RP2040-Plus | The `rp2350-plus` and `rp2040-plus` assemblies follow its buses: the Adjustometer alone on I²C0 at 400 kHz, the PCF8574 at `0x20` on I²C1 at 100 kHz. The PWM pins follow its non-inverting TC4427 drivers. See [ECU interfaces](../src/ECU/guides/BENCH.md#bench-image-and-hardware). | Check the PWM pin levels from reset to the first command before connecting the power stage, then validate on the board. |
| [Fiesta_clock PCB](../Fiesta_pcbs/clock/README.md) | New board uses DS3231 Mini, which the default firmware selects; a PCF8563 variant serves the older board. | Adapt and check the new voltage divider conversion. |
| [Clocks PCB](../Fiesta_pcbs/dashboard/Clocks/README.md) | Dashboard hardware and its assembly instructions. | Use USB or vehicle power, never both. |
| [Adjustometer PCB](../Fiesta_pcbs/vp37_adjustometer/adjustometer/README.md) | Revision 1.4 matches the current coil-ratio firmware, used by the ECU and separate VP37TestBench; the earlier oscillator board does not. | Fit R16/R18 and C1-C5 as the board guide says; the current firmware has run with an RP2350-Zero only, not yet in a vehicle. |
| Separate VP37TestBench | Dedicated project with its own display and power-stage enable wiring. | Use its [module guide](../src/VP37TestBench/README.md); do not substitute it for the ECU BENCH variant. |

## Next work and its prerequisites

The remaining integration work is to align new boards with their firmware,
validate them electrically, and then validate the complete engine-control
installation. Control-loop tuning needs measurements on the mechanical
system. A successful build or a host test does not complete those steps.
These are dependencies, not a release schedule or a claim that the vehicle
installation is ready.

For development now, use the [build guide](BUILDING.md), the
[host-test guide](TESTING.md) and the module guide matching the hardware.
For understanding the system, start with [architecture](../ARCHITECTURE.md)
and then follow the relevant module link.

## Validation limits

The project makes no ISO 26262, AUTOSAR or formal MISRA compliance claim.
[MISRA screening](../MISRA.md) covers ECU, shared VP37 code and Adjustometer.
Host tests use HAL mocks and do not establish electrical or mechanical behaviour.
There is an engine test stand, but no automated HIL rig. RP2040 and RP2350
are not AEC-Q100 qualified.
