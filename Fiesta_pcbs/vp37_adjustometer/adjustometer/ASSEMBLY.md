# Adjustometer PCB revision 1.4: assembly reference

[Board overview](README.md) · [Informacje po polsku](README.pl.md)

Open `adjustometer.kicad_pro` in KiCad 9 with the standard symbol and
footprint libraries installed. The project tables load the RP2040-Zero
symbol and footprint from `libraries/` through `${KIPRJMOD}`. No global
library edits are needed. The circuit values and component assignments
live in `adjustometer.kicad_sch`.

To mount the complete carrier on another PCB, use the
[Adjustometer module symbol and footprint](libraries/Adjustometer_Module.md).
The module instructions describe the assembly variant with J1/J2 headers
facing down.

The two-layer PCB measures 45 x 36 mm. It uses 0805 resistors and ceramic
capacitors, through-hole electrolytics, DO-35 Schottky diodes, headers and
TO-92 transistors. It includes routed connections, ground planes on both
copper layers and four M3 mounting holes. The module's USB end faces the
top edge; J1 sits along the bottom and J2 on the right.

See the [PCB layers](../adjustometer-pcb.pdf), [3D preview](../adjustometer-pcb.png)
and [manufacturing requirements](MANUFACTURING.md). The 3D preview
shows the carrier board and standard components; it has no model of the
RP2350-Zero module. Its outline and mounting pads are visible.

## Board geometry and fabrication

- FR-4, nominal 1.6 mm thickness, two copper layers, nominal 35 um copper.
- Four unplated 3.2 mm holes, with centres 3.5 mm from each adjacent edge;
  their rectangular spacing is 38 x 29 mm.
- Copper keepouts of 3.2 mm radius around the mounting-hole centres
  reserve space for screw heads on both sides.
- Signal tracks: 0.25 mm. Supply and ground tracks: 0.5 mm.
  Minimum copper clearance: 0.2 mm; copper-to-board-edge clearance: 0.5 mm.
- Through vias: 0.6 mm diameter with 0.3 mm drills. Ground planes use
  thermal reliefs and stitching vias.
- Fabrication revision 1.4 for JLCPCB: ENIG, green solder mask and white
  silkscreen on both sides. Silkscreen lines and text strokes are 0.15 mm
  wide; text is at least 0.8 mm high. Mask expansion is 0.055 mm, with a
  0.11 mm minimum web. The outline, mounting holes and J1/J2 positions match
  the Rev1_4 module footprint.
- For standalone use, all components mount on the top. In the plug-in
  variant, J1 and J2 mount from the underside as described in the module
  instructions above. Fit the module on headers with clearance for its
  underside components; keep access to USB and buttons.

Generate the fabrication archives locally with the commands under
[Fabrication files](#fabrication-files); generated archives are not stored in Git.
Regenerate them for every board revision: a package from an earlier revision describes a
different circuit. Order the bare boards with the settings in the [JLCPCB fabrication
specification](MANUFACTURING.md). Resolve the manufacturer's DFM comments and check the
physical parts before ordering.

After schematic edits, run ERC, then **Tools -> Update PCB from Schematic**
(`F8`). Review placement and tracks, refill zones with `B`, and run DRC
with schematic parity before regenerating outputs. Parity also compares
component values, so a value changed only on the schematic shows up there.

## Connections and power

| Connector | Pins | Connection |
| --- | --- | --- |
| J1 | 1, 3 | VP37 sensor coil ends A and B |
| J1 | 2 | VP37 sensor coil common point |
| J1 | 4 | GND |
| J1 | 5 | Fuel temperature sensor (pump harness pin 7) |
| J2 | 1, 2, 3, 4, 5 | Regulated 5 V input, GND, SDA, SCL, 12 V input |

With USB at the top and the component side facing you, J1 pin 1 is on
the left and J2 pin 1 is at the top. The back of the board numbers the
J1 pins `1A` to `5T`; the front labels A, C, B, G and T mark coil end A,
the common point, coil end B, ground and temperature.

J1 is a five-pin 2.54 mm board header. Its pins 1-5 connect to pump
harness pins 1, 2, 3, 4 and 7, respectively. Fit the temperature wire
to J1 pin 5. The header does not represent the mechanical connector
fitted to the pump.

J2 pin 1 feeds the module's 5 V input. The module's 3.3 V regulator
supplies the coil drive stages, the I2C pull-ups and the input bias.
J2 pin 5 feeds only the R6/R7 divider of the supply-voltage measurement;
the position measurement does not need it, and the ECU uses the reading
for diagnostics. Use external supply protection suitable for the
installation. Disconnect external 5 V when powering the module through
USB: its 5 V pin and USB VBUS share a net.

## Circuit

The firmware drives both coil ends in antiphase from one PWM slice.
GP2 switches Q3 through R1 (470 Ω) and GP3 switches Q1 through R2. Each
collector pulls up to 3.3 V through 150 Ω (R3, R4) and drives its coil
end through 10 Ω (R5 to end A, R11 to end B). C3 and C5 (10 nF) load the
coil ends to ground.

Coil end A reaches GP26 through R13 (10k), with R16 (47k) to ground, so
the converter sees 47/57 of it. C2 (2.2 nF) filters that node, and D3/D4
clamp it to ground and 3.3 V. R17 and R18 with C4 load coil end B in the
same way; that node goes to no pin. `EXCITATION_DIVIDER_NUM` and
`EXCITATION_DIVIDER_DEN` in the firmware's `hardwareConfig.h` must
describe the R13/R16 divider.

The coil common point reaches GP27 through R12 (1k). R14 and R15 (1M)
bias it to half of 3.3 V, C1 (10 nF) filters it, and D1/D2 clamp it.

Keep both halves equal: R3 = R4, R13/R16 = R17/R18 and the same transistor
type in both stages, so that both coil ends see the same drive and load.

Fuel temperature enters at GP28 with R8 (3.3k) to 3.3 V and C9 (1 µF).
The 12 V input reaches GP29 through R6 (47k) and R7 (10k), filtered by
C6 (0.33 µF). R9 and R10 (1.5k) pull up the I2C lines.

Firmware connections are GP0/SDA, GP1/SCL, GP2/coil drive A, GP3/coil
drive B, GP26/coil end A divider, GP27/coil common point, GP28/fuel
temperature and GP29/supply divider. See the
[firmware documentation](../../../src/Adjustometer/README.md).

## Assembly choices

The schematic carries tolerance, TCR, dielectric and voltage in the
`Tolerance`, `TCR`, `Dielectric` and `Voltage` fields, so the exported BOM
lists them next to each value.

- R1-R18: 0805 (2012 metric) SMD resistors, 1% tolerance, TCR 100 ppm/K or
  better. The R13/R16 and R17/R18 dividers must match the firmware constant,
  and both drive stages should see the same resistances.
- C1, C3, C5 (10 nF) and C2, C4 (2.2 nF): ceramic capacitors, 0805, C0G/NP0
  dielectric, 50 V. C1 and C2 have 2% tolerance, C3-C5 5%. The C2 and C1
  filters have corner frequencies of about 8.8 and 16 kHz, close to the
  12 kHz excitation, so the measured phase depends on these capacitances.
  X7R and similar dielectrics change with temperature and would move the
  position reading.
- C6-C9: radial aluminium electrolytics, 5 mm diameter, 2 mm lead spacing,
  20% tolerance. Use parts rated for at least 25 V. Pad 1 is positive.
- D1-D4: BAT41 Schottky diodes, DO-35, horizontal with 7.62 mm pad spacing.
  Pad 1, with the rounded-square outline, is the cathode.
- Q1, Q3: BC547, TO-92, pads 1/2/3 = C/B/E. Fit the same type in both places.
- U2: Waveshare RP2350-Zero on through-hole headers, with 2.54 mm pitch
  and 15.24 mm between side rows. The current firmware has run on this
  circuit with an RP2350-Zero only. An RP2040-Zero fits the same footprint;
  build the firmware assembly that matches the fitted module. The
  footprint follows the project's symbol numbering; other RP2040-Zero
  libraries may number the same pads differently. Leave clearance for the
  underside components, USB plug and BOOT/RESET buttons.

These package choices define the prototype BOM. Power protection still
needs review for the installation. The circuit has run on the engine test
stand; revision 1.4 boards themselves and operation in a vehicle are not
tested yet.

## References

- [Waveshare RP2040-Zero schematic](https://files.waveshare.com/upload/4/4c/RP2040_Zero.pdf)
  and [mechanical drawing](https://www.waveshare.com/img/devkit/RP2040-Zero/RP2040-Zero-details-size.jpg).
- [Local library provenance and licence](libraries/README.md).

## Fabrication files

Check the project and regenerate the JLCPCB package from this directory:

```sh
kicad-cli sch erc --exit-code-violations -o /tmp/adjustometer-erc.rpt adjustometer.kicad_sch
kicad-cli pcb drc --schematic-parity --exit-code-violations -o /tmp/adjustometer-drc.rpt adjustometer.kicad_pcb
F=/tmp/adjustometer-fabrication; mkdir -p $F/upload $F/docs
kicad-cli pcb export gerbers -o $F/upload/ --disable-aperture-macros --layers F.Cu,B.Cu,F.Mask,B.Mask,F.SilkS,B.SilkS,Edge.Cuts adjustometer.kicad_pcb
kicad-cli pcb export drill -o $F/upload/ --format excellon --excellon-separate-th --excellon-units mm --excellon-zeros-format decimal --excellon-oval-format alternate --drill-origin absolute --generate-map --map-format pdf adjustometer.kicad_pcb
mv $F/upload/*_map.pdf $F/docs/
kicad-cli sch export bom -o $F/docs/adjustometer-bom.csv \
  --fields 'Reference,Value,Footprint,Tolerance,TCR,Dielectric,Voltage,${QUANTITY},${DNP}' \
  --labels 'Refs,Value,Footprint,Tolerance,TCR,Dielectric,Voltage,Qty,DNP' \
  --group-by 'Value,Footprint,Tolerance,TCR,Dielectric,Voltage' adjustometer.kicad_sch
cp MANUFACTURING.md $F/docs/JLCPCB-fabrication.md
```

Zip the contents of `upload/` as `adjustometer-fabrication.zip`, the file to send to JLCPCB.
Add the 1:1 mechanical drawing and `SHA256SUMS` to `docs/` and zip it as
`adjustometer-fabrication-docs.zip`.

To regenerate the previews:

```sh
kicad-cli sch export pdf -o ../adjustometer.pdf adjustometer.kicad_sch
kicad-cli pcb export pdf --mode-multipage --black-and-white --layers F.Cu,B.Cu,F.SilkS,F.Fab --common-layers Edge.Cuts -o /tmp/adjustometer-pcb/ adjustometer.kicad_pcb
cp /tmp/adjustometer-pcb/adjustometer.pdf ../adjustometer-pcb.pdf
kicad-cli pcb render -o ../adjustometer-pcb.png -w 1568 -h 1376 --background opaque --quality high --perspective --rotate '-45,0,25' --zoom 0.7 adjustometer.kicad_pcb
```
