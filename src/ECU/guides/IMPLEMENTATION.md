# ECU implementation

[Polski](IMPLEMENTATION.pl.md) · [ECU setup](../README.md)

## Execution and synchronization

The work is split between the cores:

- **Core 0** runs the main loop: a soft-timer table, CAN traffic, OBD-II, the
  relay outputs, DTC storage, and the Serial Configurator session.
- **Core 1** runs the time-critical engine path: the VP37 control cycle, the
  RPM interrupt, and turbo control.

There is no RTOS. `start.c` installs a table of `(period, callback)` pairs
that the core-0 loop calls when due, from about 10 ms for fast sensor reads to
one second for housekeeping. The VP37 pump belongs to core 1. Its control
steps run on a fixed grid of `pidTimeUpdate` periods: a step that starts late
does not move the next deadline, and a step a whole period late starts a new
grid instead of a burst of catch-up steps. Within `CORE1_VP37_GUARD_US` before
a deadline core 1 starts no other work (turbo, RPM, the test demand) and waits
for the deadline from RAM, so that work cannot delay the next control step.
Once the deadline is reached, core 1 also services demand and stop commands.
This keeps an overloaded loop responsive when the requested period is shorter
than the work; it does not make that period achievable.

The PWM backend cannot produce exactly the period of the control grid, so a
free grid would slide through the whole PWM period (about 40 µs per second at
200 Hz) and a command would wait anything from nothing to 5 ms for its latch.
The grid therefore follows the latch that the current scan measures: each step
moves the next deadline by at most `VP37_LATCH_LOCK_STEP_US`. The lock keeps
the start of the position read `VP37_LATCH_LOCK_SAMPLE_LEAD_US` before the
latch, the feedback delay the gains were tuned for, and the PWM write at least
`VP37_LATCH_LOCK_LEAD_US` before it. A faster step, such as the SRAM build,
therefore writes earlier instead of reading later; a step too slow for the
read distance keeps the shortest write lead and still meets its latch. The
read-to-write time is a running average of driven steps, so one slow step moves
the phase only a little. Bench telemetry prints the wanted write lead, the
averaged read-to-write time and the last lead error as `lklead`, `lkproc` and
`lkerr` in the `CFG` line. The lock also learns
the period difference and keeps applying it while the actuator is released and
no latch is measured. It works only while the control period equals the PWM
period; with another bench period or with the current scan off the grid runs without latch synchronization.

The bench tests record their step announcements on core 1 and core 0 prints
them, together with acknowledgements of default resets, manual demands and
the console watch. Manual and watch replies retain the values accepted by
the controller; formatting and USB writes take place on core 0. Test demands
take effect without waiting for their announcements. Each announcement carries
the occurrence time `us` and sequence `seq`; delayed output must be matched to
telemetry using MCU time, not the time at which the host receives the line.
Every control step ends by publishing its state behind
a sequence counter, and core 0 copies that snapshot without a lock. The published words are written and read only
with relaxed atomic accesses, so an overlapping copy is discarded, never a
data race, and the control loop never waits for the
telemetry or for the global values it feeds. The bench telemetry waits on core
0 for the end of a step before it formats a report: code fetched from flash
by core 0 during a step made the step about 300 µs longer on average. The
bench trace buffer uses one atomic state to transfer ownership between capture
and output. The PCF8574 output latch and the DTC manager with its storage
sit behind mutexes. The latch holds the byte the ECU commands: reading a pin
leaves it alone, and a byte the expander did not take goes out again on every
medium-rate tick until it does, so a relay switched off during a bus fault
still switches off. The Adjustometer has its own I²C bus, and its transfers
take only that bus's HAL lock, never the expander mutex. Core 0 can start
a flash write when the shaft is still and VP37 has released the outputs
for it. A nonzero quantity PWM command or a request to open P7 blocks new
writes and waits for any write already in progress. While writes are
blocked, the DTC manager keeps changes in RAM. With the pump ready, core 0
can de-energize relay K1 for one automatic DTC write attempt per engine stop.
A failed write stays pending. Core 0 can try again after it detects rotation
and the engine stops again, or once the pump releases the outputs while the
engine is still. DTC storage and calibration deletion both require core 1
to pause the ready pump at a control-step boundary with zero demand and
zero quantity PWM.

The VP37 services (Adjustometer reads, fuel temperature, published status)
start before the ECU checks the drive's PWM channels. Core 0 waits for
core 1 to report whether it attached the Hall interrupt. Failure keeps
the pump stopped and raises U190C. A missing PWM channel
raises its DTC and keeps the drive stopped, while the Adjustometer stays read
and its fuel temperature keeps reaching CAN and OBD.

Core 1 reads the Adjustometer registers `0x05..0x34` in one 48-byte I2C
transaction. The fast feedback block supplies all control fields; the optional
diagnostic block contributes chip temperature and validity flags. Core 0 prints
these cached values without accessing the feedback bus. The metric stream
leaves room in the TX queue for the next batch of command replies.

The main controllers (VP37, turbo, RPM, fan, heater, glow plugs, windows, and
engine state) live in one `ecu_context_t` in
[`ecuContext.h`](../../../src/ECU/ecuContext.h). CAN, sensors, DTC storage, RTC time, OBD,
and the configurator session keep their state in file-local structs.

## Engine speed

The crank input supplies 32 equally spaced rising edges per revolution. The
ISR records microsecond timestamps; it rejects periods shorter than 94 µs
(the 20000 rpm capture ceiling) without moving the last accepted edge. This
ceiling is separate from the engine's 5000 rpm protection threshold.

On core 1, `RPM_process()` briefly masks local interrupts to copy nine
timestamps. It calculates RPM from the newest one to eight periods within
25 ms, using one period when it is longer than that window. The first edge
starts acquisition and the second gives a measurement. Integer rounding has
no additive correction. Core 0 reads this averaged speed with an atomic
scalar load for telemetry.

The VP37 guard works directly on the periods the interrupt accepts. With
32 edges per revolution, 375 µs is exactly 5000 rpm. Four consecutive
shorter accepted periods (`RPM_OVERSPEED_CONFIRM_PERIODS` in `config.h`)
block the drive, also before the first `RPM_process()` call. At 5000 rpm
they last 1.5 ms, less than one 5 ms control step. A single glitch edge
splits one period into at most two short ones, and a Hall interrupt served
late shortens only the next period, so even both together leave the drive
on. A rejected edge neither extends nor breaks the run, and a capture
restarted after signal loss counts from zero. The overspeed indication
clears when an accepted period corresponds to 5000 rpm or less, or after
20 ms without another accepted edge.
The IRQ retains short events until core 0 can report P0219. The valve
opening check and the control loop use the same guard. At the end of a
forced calibration the ECU also requires 500 ms without a Hall edge before
reopening the valve. Even an edge too short for the speed measurement restarts
this interval.

Signal loss expires after three times the latest accepted period, bounded
to 20-500 ms. The first edge gets 500 ms for acquiring the second one. On
expiry the result is zero and the history is discarded; restarting requires
two new edges. Time differences handle the 32-bit microsecond counter wrap.
This measures speed on an evenly spaced wheel; it does not decode crank
phase or missing teeth.

## Control-loop RAM budget

The ECU retains current and supply samples in a two-channel ring; the sensor
multiplexer remains part of the three-channel DMA scan. Current reduction
and edge tracking use `HAL_RAM_FUNC` to limit instruction fetches from flash.
The rest of the VP37 code runs from flash on both targets. Whole VP37 units
in SRAM (`HAL_RAM_CODE_SOURCES`) shorten the control step on RP2350, but on
the bench they moved where the actuator stops inside the integral dead band
near the top of the stroke: with the current and feedback units in SRAM it
settled lower at 90.5 %, with only the step in SRAM it held the 90 % hold
above the target in half of the holds. The build therefore leaves them in
flash; the RP2040 bench image has no SRAM left for them anyway.
The bench trace retains 1024 complete control samples, with its boolean flags
stored as bits. `VP37_TRACE_SAMPLES` controls capture length. Inspect both
firmware variants' ELF memory maps when changing these buffers or RAM code.

## Source map

| File | Responsibility |
|---|---|
| [`start.c`](../../../src/ECU/start.c) | start-up order, soft-timer table, watchdog, both core loops |
| [`sensors.c`](../../../src/ECU/sensors.c) | analog inputs, including `F_VOLTS` from the ECU's own supply divider, and filtered driver-demand cache, PCF8574 outputs, I²C register reads, PWM channels with the pin polarity of their drivers |
| [`can.c`](../../../src/ECU/can.c) | main CAN frames, including the RPM publisher |
| [`obd-2.c`](../../../src/ECU/obd-2.c) | OBD CAN input and ISO-TP responses |
| [`obd_j1979.c`](../../../src/ECU/obd_j1979.c) | SAE J1979 services and Mode 01 PIDs |
| [`obd_ford_diag.c`](../../../src/ECU/obd_ford_diag.c) | Ford EEC-V UDS, KWP2000, and SCP services |
| [`dtcManager.c`](../../../src/ECU/dtcManager.c) | DTC storage and diagnostic reads; the codes it registers are the aliases in [`dtc_codes.h`](../../../src/ECU/dtc_codes.h), and their descriptions come from the shared catalogue |
| [`ecuPersistence.c`](../../../src/ECU/ecuPersistence.c) | serializes flash transactions and checks Hall motion and active VP37 outputs before writing |
| [`src/common/obdDefinitions/`](../../../src/common/obdDefinitions/) | the DTC catalogue shared by the modules: the generic SAE J2012 codes and the project's U19xx codes with their descriptions, the description lookup and the printed form (`P0116`); its translation units are the list in [`obdDefinitions_sources.txt`](../../../src/common/obdDefinitions/obdDefinitions_sources.txt), read like the VP37 list below |
| [`rpm.c`](../../../src/ECU/rpm.c) | Hall capture, averaged engine speed and overspeed detection over consecutive periods for the VP37 drive and P0219 |
| [`src/common/vp37/`](../../../src/common/vp37/) | the VP37 module, shared by the ECU and VP37TestBench; its translation units are the list in [`vp37_sources.txt`](../../../src/common/vp37/vp37_sources.txt), which the host-test build reads through CMake and `sync_vscode_projects.py` writes into the firmware manifests of the modules the registry marks with `sharedSources` |
| [`vp37.c`](../../../src/common/vp37/vp37.c) | VP37 pump: start-up, the position-demand entry points, and the control cycle that calls the units below |
| [`vp37_adapter.c`](../../../src/ECU/vp37_adapter.c) | the ECU's board services for VP37 (PWM channels, the stop valve on PCF8574 P7, engine-speed guard, Adjustometer bus transfer), P7 checks during calibration, safe pause for reference deletion, the Adjustometer reads between calibration attempts, `F_FUEL_TEMP` from the published status, the fuel temperature validity for CAN and OBD, U190A after a lasting fuel sensor fault, and P0560/P0563/U190B after a lasting supply fault |
| [`vp37_adjustometer.c`](../../../src/common/vp37/vp37_adjustometer.c) | Adjustometer frames, the diagnostic extension, and the start-up baseline wait |
| [`vp37_snapshot.c`](../../../src/common/vp37/vp37_snapshot.c) | state published at the end of each control step and the lock-free copies of it |
| [`vp37_feedback.c`](../../../src/common/vp37/vp37_feedback.c) | signed Adjustometer position, the calibration sweep and the stored calibration reference |
| [`vp37_compensation.c`](../../../src/common/vp37/vp37_compensation.c) | corrections for supply voltage, fuel temperature, and coil resistance |
| [`vp37_control.c`](../../../src/common/vp37/vp37_control.c) | feedforward from the holding map, learned trim, PID, dead zone, and hold |
| [`vp37_current.c`](../../../src/common/vp37/vp37_current.c) | coil current measured on the shunt |
| [`vp37_current_control.c`](../../../src/common/vp37/vp37_current_control.c) | bounded ON-current feedback and PWM command history |
| [`vp37_tuning.c`](../../../src/common/vp37/vp37_tuning.c) | gains, limits, and switches the bench may change, each checked against its range |
| [`vp37_telemetry.c`](../../../src/common/vp37/vp37_telemetry.c) | control samples and bench traces, printed on core 0; bench image only |
| [`turbo.c`](../../../src/ECU/turbo.c) | boost control from manifold pressure |
| [`engineMaps.c`](../../../src/ECU/engineMaps.c) | N75 duty table |
| [`vp37_maps.c`](../../../src/common/vp37/vp37_maps.c) | VP37 holding map, integral and dead-zone tapers |
| [`engineFan.c`](../../../src/ECU/engineFan.c), [`engineHeater.c`](../../../src/ECU/engineHeater.c), [`glowPlugs.c`](../../../src/ECU/glowPlugs.c), [`heatedWindshield.c`](../../../src/ECU/heatedWindshield.c) | relay outputs |
| [`engineFuel.c`](../../../src/ECU/engineFuel.c) | fuel level |
| [`rtcTime.c`](../../../src/ECU/rtcTime.c) | UTC from the `0x130` frame of Fiesta_clock: it dates the first occurrence of a DTC and the watchdog reboot report, and counts as unknown after 3 s without a trusted frame |
| [`config.c`](../../../src/ECU/config.c) | stored settings and the configurator session |
| [`tests.c`](../../../src/ECU/tests.c) | the functional test suite: each bench test, what it drives, and whether the sequence and the configurator include it |
| [`tests_workers.c`](../../../src/ECU/tests_workers.c) | what each test does: demand generators, one-shot actions and the progress they report |
| [`tests_helpers.c`](../../../src/ECU/tests_helpers.c) | ECU parameters, VP37 commands, demand policy and engine-speed interlock for the [shared functional-test runner](../../common/test_runner/README.md); idle stubs without `ECU_FUNCTIONAL_TESTS_ENABLED` |
