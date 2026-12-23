# ECU PCB 3

[Polski](README.pl.md)

This is the new two-layer ECU layout for the Ford EEC-V housing. The firmware follows its I²C buses and its non-inverting PWM drivers; check the startup and reset levels before connecting a load.

## Before connecting

- The `rp2350-plus` and `rp2040-plus` assemblies follow the PCB 3 buses: the Adjustometer on I²C0 (GP0/GP1) and the PCF8574P expander at `0x20` on I²C1 (GP2/GP3). GP4 takes the output of the G80 needle lift module U11 (Ford pin 78); the module circuit is still to be designed and the firmware does not read GP4 yet.
- TC4427 drive is non-inverting: LOW turns the MOSFET off. The assemblies set `activeLow` false for the `vp37` and `turbo` nodes, so the firmware inverts those PWM pins. Check startup/reset behaviour before connecting a load.
- Electrical and thermal validation remains necessary. CAN modules retain the existing 3.3 V arrangement, outside the TJA1050 specified supply range. This requires prototype checks.
- Use the connector map and assembly notes for power wiring, current-sharing contacts and component ratings. The required outer copper is 70 µm; the layout does not establish a measured continuous-current rating.

## Assembly and startup

The [assembly reference](ASSEMBLY.md) contains schematics, previews, connectors, component
selection and manufacturing requirements. It uses the KiCad project names and numbering.

After checking the hardware, follow the [firmware guide](../../src/ECU/README.md).
