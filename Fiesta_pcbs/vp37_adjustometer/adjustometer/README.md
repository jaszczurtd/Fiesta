# Adjustometer PCB

[Polski](README.pl.md)

A 45 × 36 mm position-sensor board for the VP37 pump, revision 1.4. A Waveshare
RP2350-Zero or RP2040-Zero drives the pump's sensor coils directly and measures
their ratio; the [firmware guide](../../../src/Adjustometer/README.md) explains the
measurement. The current firmware does not run on the earlier oscillator board.

## Before connecting

- Supply regulated 5 V. The 12 V input feeds only the supply-voltage measurement, which
  serves diagnostics; the position measurement works without it. Use a common ground.
- Disconnect external 5 V before powering the module through USB: USB VBUS and the
  module's 5 V pin share a net.
- J1 pins 1-5 are coil end A, coil common point, coil end B, GND and fuel temperature,
  wired to pump harness pins 1, 2, 3, 4 and 7. J2 pins 1-5 are 5 V, GND, SDA, SCL and 12 V.
  Confirm orientation in the assembly notes.
- Fit 47k for R16 and R18. The firmware undoes the 10k/47k divider on the driven coil end
  with the 57/47 constant in `hardwareConfig.h`; other resistor values need matching
  constants, otherwise the module rejects every measurement.
- Use C0G/NP0 ceramics for C1-C5. These filters sit close to the excitation frequency,
  and a capacitance that drifts with board temperature moves the position reading.
- Build the firmware assembly that matches the module, `rp2350-zero` or `rp2040-zero`.
  The current firmware has run on this circuit with an RP2350-Zero only.

## Assembly and startup

The [assembly reference](ASSEMBLY.md) contains schematics, previews, connectors, component
selection and manufacturing requirements. It uses the KiCad project names and numbering.

After checking the hardware, follow the [firmware guide](../../../src/Adjustometer/README.md).
The module is ready a few milliseconds after power-up, in any actuator position.
