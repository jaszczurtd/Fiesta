# VP37 Adjustometer

[Polski](README.pl.md) · [Architecture](../../ARCHITECTURE.md)

Actuator position transducer for the VP37 diesel injection pump, providing
position feedback from the ratio of its sensor coils to the ECU over I2C.

## Power and startup order

1. Check the [board connections](../../Fiesta_pcbs/vp37_adjustometer/adjustometer/README.md). The board needs 5 V. The 12 V input only feeds the supply-voltage measurement, which serves diagnostics; position measurement works without it. Use a common ground, and disconnect external 5 V before powering the module through USB.
2. Start or reset Adjustometer. It reports ready within a few milliseconds, in any actuator position.
3. Reset the ECU to start travel calibration.

Opening or closing USB CDC may reset a board; use the same order afterwards. Signal loss
publishes zero, so zero alone does not prove valid feedback. Check status and freshness too.

## Read the LED

Signal loss takes precedence with red blinking at 4 Hz. With no fault the LED
is steady green at half brightness. Otherwise it advances every 500 ms through
active conditions: purple for fuel temperature, yellow for voltage, red after
2 seconds without an I2C transaction, followed by a green heartbeat.

## Firmware build

Prepare the environment with the [build guide](../../doc/BUILDING.md), then open
`src/Adjustometer`. `Project: Build` builds firmware; `Project: Upload` checks module
identity and uploads it. For a board already in BOOTSEL, use `Project: Upload (UF2 /
BOOTSEL)` instead.

The module has two assemblies in `device_tree.json`: `rp2040-zero`, the default, and
`rp2350-zero` for an RP2350-Zero in the same socket. Select the other one with `--assembly`
as the build guide shows.

When changing PWM frequency, build matching ECU and Adjustometer images. Prepare a
SerialConfigurator manifest separately as described in the build guide. The serial monitor
uses USB CDC; observe the reset order above.

## Measurement

This firmware fits the board that drives the sensor coils directly (schematic in
`Fiesta_pcbs/vp37_adjustometer/`). It does not work on the earlier oscillator board.

The firmware drives the two ends of the pump sensor coils in antiphase with a
square wave of 12.019 kHz. The ADC scan samples one driven end and the common
point of the coils. The driven end reaches the converter through a divider;
`EXCITATION_DIVIDER_NUM` / `EXCITATION_DIVIDER_DEN` in `hardwareConfig.h`
undo it and have to match the resistors on the board, otherwise the mean check
below rejects every window. The firmware detects both at the excitation frequency and
divides the common-point phasor by the phasor of the driven end. The
short-circuit ring moves this complex ratio along a straight line, so the
position is the projection of the ratio on that line
(`ADJUSTOMETER_DETECTION_AXIS_DEG`). The excitation amplitude, the supply
voltage and anything else both nodes share cancel in the ratio. A component
across the line does not move the position; the debug log shows it as `x`.

The converter takes the driven end and the common point in turn through DMA,
a sample of each every 4 us; every conversion serves the position. One
averaging window holds 60 excitation periods in 1248 samples, so a period takes
20.8 samples and the sampling instants visit 104 evenly spaced places of the
period before they repeat. A scan block of 208 samples holds two such cycles.
Whole cycles reject the mean of the inputs and the harmonics that a whole
number of samples a period would fold onto the excitation frequency. Each
block is referred to its own excitation phase, so the result does not depend
on the phase in which the PWM and the converter happened to start.

Fuel temperature and supply voltage share the converter. Every
`ADJUSTOMETER_AUX_PERIOD_MS` (250 ms) the scan pauses for less than one block,
both inputs are read, and a new scan starts on the time grid of the old one.

The ratio is not proportional to the ring travel. The `ADJUSTOMETER_AXIS_*`
constants in `config.h` bend the position axis between the two ends of the
stroke, so that it follows the scale of the earlier oscillator board and the ECU
maps and settings keep referring to the same physical positions.
`ADJUSTOMETER_COUNTS_PER_UNIT` sets the scale: with the default the stroke spans
about 8200 counts, close to its span in hertz with the oscillator. These constants come
from one pump on the bench; another sensor may need its own.

The feedback frame carries the position in its frequency fields as 32768 minus
the position. The filtered field holds the last six scan blocks, which make
one VP37 drive period (`ADJUSTOMETER_PWM_FILTER_US`, by default one period of
`VP37_PWM_FREQUENCY_HZ` from `src/common/vp37_drive_config.h`, shared with the
ECU). Averaging over one drive period cancels the ripple the PWM drive imprints
on the actuator and the harmonics of the drive that reach the sensor wires next
to the excitation frequency. The raw field holds the newer half of the
window, 2.5 ms, which does not cancel them. A new result follows every block,
every 0.83 ms. A drive-frequency override has to be given to both firmware builds.
The baseline field holds the constant 32768. The ECU and VP37TestBench take the
position as baseline minus the filtered value; `PULSE` is the magnitude of that
difference and stays a diagnostic value. Calibration and actuator-drive
compensation belong to the ECU.

`ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS` optionally spaces fast I2C publications;
its default is zero, and status changes are published immediately. The HAL snapshot
keeps each I2C read coherent while new measurements are published.

The module does not reproduce the OEM electronics or provide fuel quantity in
mg/stroke. Fuel temperature and supply voltage are reported independently; they
do not modify the position.

The current ECU requires the versioned
30-byte feedback block at `0x17..0x34`. Both modules must support it.

## Startup and signal validity

Excitation and scan start right after the I2C registers, without a warm-up, and
the actuator may stand anywhere. `BASELINE_PENDING` clears with the first valid
window, about 6 ms after start, and stays cleared.

A window is valid when three conditions hold: the amplitude of the driven end
lies between `ADJUSTOMETER_EXCITATION_MIN` and `ADJUSTOMETER_EXCITATION_MAX`,
the means of both nodes agree within `ADJUSTOMETER_MEAN_MISMATCH_MAX`, and the
magnitude of the ratio stays below 0.9. Together they catch a stopped
excitation, a broken common wire, which leaves that pin at half the supply, and
a broken or shorted winding, which lets one end swing over the whole supply or
pulls the common point onto it. The limits in `config.h` come from bench
recordings of one pump; the debug log shows the amplitude as `e`.

An invalid window, or 10 ms without a new valid window, sets `SIGNAL_LOST` and
zero `PULSE`. For a scan block the firmware missed, the block of the previous
drive period stays in the window, so results keep coming and the drive ripple
still cancels. The pause for the auxiliary inputs costs one block this way. A
gap of three blocks restarts the window while the last sample stays published. After a fault the
position returns one window after the first good block. A scan error restarts the measurement after
100 ms. Consumers must inspect status and freshness.

## I2C and auxiliary sensors

The slave address is `0x57`; ECU uses 400 kHz. Feedback and diagnostic blocks
are published atomically. `HAL_ENABLE_I2C_SLAVE_SNAPSHOT` freezes the map for
each read; sequence markers and ECU freshness checks remain in use. Wire definitions are shared in
[adjustometer_protocol.h](../common/adjustometer_protocol.h).

| Registers | Purpose |
| --- | --- |
| `0x00..0x04` | Reserved; no measurements. |
| `0x05..0x12` | Version-2 coherent diagnostics: filtered position value, baseline, RP2040 temperature and validity flags. |
| `0x13..0x16` | Reserved. |
| `0x17..0x34` | Coherent control feedback, including the raw position value and measurement freshness. |

ECU and VP37TestBench accept control feedback versions 1 and 2 at `0x17`.
Adjustometer sends version 2. Update the ECU or VP37TestBench first: an older
receiver rejects the new frame. Version 2 keeps the 30-byte layout and stores
fuel temperature as Celsius plus 40 in byte 5 (`-20 C` becomes `20`). Version 1
stores unsigned Celsius. The five-byte reader is no longer supported.
Diagnostic readers must
use version 2 and derive signed deviation as filtered value minus baseline
from the same read. A different diagnostic version is rejected without
affecting control feedback.

The VP37 reader fetches `0x05..0x34` in one 48-byte transaction and caches
the diagnostic fields alongside the fast feedback. Console reports use that
cache. Only the fast block supplies position, frequencies, status and freshness;
an invalid diagnostic block does not trigger another transfer.

The reader gives each sample a 20 ms age budget. It includes the reported
publication age, the complete I2C read and time elapsed on the ECU clock.
Repeated reads of the same sample cannot renew the budget; a later publication
reporting greater age can shorten it. The wire `ageUs` remains the age at
publication. Unsynchronized clocks cannot reveal the delay between publication
and the first read, so this check does not measure the complete end-to-end latency.

Fuel temperature accepts readings from -40 to 120 C, including zero. The
`FUEL_TEMP_BROKEN` bit indicates failed or out-of-range readings immediately.
The numeric field retains the last valid temperature (zero before the first
valid sample); always check the status. Recovery starts the filter from the
first valid reading. This measurement range does not qualify cold-pump control.
The existing ECU compensation holds its last factor at 0 C and below, using
1 after startup, and retains the lower positive-correction limit.

Voltage is encoded in 0.1 V. The
`47k / 10k` divider limits ADC measurement to about 18.8 V at 3.3 V full scale,
although the wire field can represent 25.5 V. ADC readings use a separate EMA
with new-sample weight 1/8. The conversion assumes 3.3 V, while the ADC
reference is the module's own regulator, so the voltage carries that
regulator's tolerance. The ECU uses it for diagnostics; its own divider scales
the actuator drive and alone decides whether the startup calibration may run.
`VOLTAGE_BAD` only reports.

| Status mask | Meaning |
| --- | --- |
| `0x01` | `SIGNAL_LOST`: no valid position measurement. |
| `0x02` | `FUEL_TEMP_BROKEN`: implausible NTC reading. |
| `0x04` | `BASELINE_PENDING`: no valid window published yet. |
| `0x08` | `VOLTAGE_BAD`: voltage outside 8-15 V. |

Bits combine. Diagnostic `EXT_FLAGS` bits 0, 1 and 2 mean valid signal,
baseline/signed delta and chip temperature, respectively. ECU `VP37 ADJ`
`ext:1 fl:0x07` means the extension read passed coherence checks and all three
measurements are valid. It is sampled independently of control feedback.

## Core responsibilities

Core 0 initializes sensors, takes every finished scan block, 0.83 ms apart, reads the
auxiliary inputs between two scans and publishes fast feedback. Core 1 converts those
readings, publishes the diagnostic extension every 10 ms, and handles LED and USB logging. Logs update every
250 ms. The scan owns the converter, so chip temperature is reported as
unavailable. USB writes use a zero timeout and can drop text when
the host does not receive it; fast publication runs independently.

## Sources and tests

| Files | Responsibility |
| --- | --- |
| `adjustometer_ratio.c / adjustometer_ratio.h` | Synchronous detection of the coil ratio from scan frames, the position axis and the plausibility checks. |
| `sensors.c / sensors.h` | Coil excitation, ADC scan, averaging window, auxiliary ADC and coherent in-memory measurement. |
| `telemetry.c / telemetry.h` | Publication of coherent feedback and diagnostic I2C blocks. |
| `start.c / start.h` | Portable app entry and core scheduling. |
| `led.c / led.h` | Status indication. |
| `device_tree.json` | Board, pins, the ECU bus and the status LED. |
| `config.h`, `hardwareConfig.h` | Timing, thresholds and analog circuit parameters. |
| `../common/adjustometer_feedback.h` | Shared feedback representation and wire encoding. |

Host tests cover the position estimate, wiring faults, window handling, signal loss, LED
states and readers interleaving with register publication. ECU tests cover
frame decoding, freshness, timestamp wrap, retries and control shutdown.

```bash
src/JaszczurHAL/scripts/jh --version
cmake -S src/Adjustometer -B src/Adjustometer/build_test
cmake --build src/Adjustometer/build_test --parallel
ctest --test-dir src/Adjustometer/build_test --output-on-failure
```

## License

Copyright (c) 2026 Marcin Jaszczur Kielesiński (jaszczurtd), jaszczurtd(at)tlen.pl

Permission is hereby granted, free of charge, to any person obtaining a copy of this
software, hardware designs, and associated documentation files (the "Project"), to deal in
the Project without restriction, including without limitation the rights to use, copy,
modify, merge, publish, distribute, sublicense, and/or sell copies of the Project, subject to
the following conditions:

**Attribution requirement:** All copies, modified versions, and redistributions of the
Project - in whole or in part - must prominently include the following attribution in all
source files, documentation, and any accompanying materials:

> Original author: **Marcin Jaszczur Kielesiński** (jaszczurtd), jaszczurtd(at)tlen.pl

This attribution must not be removed, obscured, or altered in any way.

THE PROJECT IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE PROJECT OR THE USE OR OTHER DEALINGS IN THE PROJECT.
