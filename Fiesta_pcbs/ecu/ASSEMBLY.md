# Fiesta ECU PCB3: assembly reference

[Board overview](README.md) · [Informacje po polsku](README.pl.md)

Open `ECU/ECU.kicad_pro` in KiCad 9. The project contains the ECU schematic and
its two-layer PCB for the Ford EEC-V housing. Relative library paths include
the shared Adjustometer module library. The current [parts list](ECU/ECU-bom.csv)
and [placement table](ECU/ECU-assembly.csv) cover 139 schematic components.
The board also carries seven plated chassis contacts.

The [schematic preview](ECU/ECU.pdf), [top view](ECU/ECU-top.png),
[bottom view](ECU/ECU-bottom.png), [angled view](ECU/ECU-3d.png),
[assembly drawing](ECU/ECU-assembly.pdf), [copper plots](ECU/ECU-copper.pdf)
and local fabrication ZIP belong to earlier revisions.
Use the current KiCad project for the revised hole positions, component
placement and fabrication plots.

The [mechanical baseline](baselines/README.md) preserves the layout accepted by
the owner. The full PCB retains its outline, Ford connector, six chassis GND
contact holes, edge-mounted power stages and wired resistor mounting. The
[placement example](layout_example/README.md) remains available separately.
The Ford connector and board outline derive from rusEFI's EEC-V Blank Board;
the [rusEFI hardware licence](layout_example/RUSEFI-LICENSE.txt) is included.

`ECU/ECU-connector-map.csv` lists all 104 physical Ford pins. J50 is the only
vehicle connector, including all VP37 signals. The former individual pin
symbols are net labels tied to J50. J42 is a separate two-pin GPIO header
for the existing extension signals; it is not a VP37 connector.
Pins 67 and 69 share `EECV_69`, Q20 drain and D25 anode 3. Both harness contacts
must connect to the same VP37 coil terminal to share current. Pin 68 remains
a separate output. The connector has 45 connected contacts and 59 NC contacts.

The [previous mechanical drawing](ECU-mechanical-fit.pdf) shows the CAN module
and power resistor dimensions at 1:1. Plot the current PCB at actual size
for a housing fit check with the revised U8 position and chassis holes.

## Assembly choices

| Parts | Mounting |
| --- | --- |
| R2-R42, R50-R52, R55-R57 | 0805 SMD |
| Non-polarized capacitors | 0805 SMD |
| Polarized capacitors | Radial THT, 25 V; 1/10 µF: Ø5 mm, pitch 2 mm; 100 µF: Ø6.3 mm, pitch 2.5 mm; 2200 µF: Ø16 mm, pitch 7.5 mm |
| U6 CD4051B | SOIC-16, 3.9 × 9.9 mm, 1.27 mm pitch |
| U1/U2 TC4427 | DIP-8, 7.62 mm row spacing; non-inverting |
| Q3, Q5-Q12 2N6037 | TO-126-3, vertical; pins 1=E, 2=C, 3=B |
| Q1 2N7000, Q2 BC307 | TO-92 inline, 1.27 mm pitch; Q1 pins 1=S, 2=G, 3=D; Q2 pins 1=C, 2=B, 3=E |
| U3 L7805 | TO-220-3, vertical |
| D27 P6KE33CA | Bidirectional TVS, horizontal DO-15, 10.16 mm pitch, 1.20 mm finished holes |
| D28/D31 P6KE33CA | Bidirectional TVS, DO-15 THT, vertical; 2.54 mm pitch, 1.20 mm finished holes |
| D32/D38 NUP2105L | Dual-line CAN TVS, SOT-23; D32 on the bottom, D38 on the top under U8 |
| D19/D30 BAT48RL | DO-35 THT, vertical, cathode up; 2.54 mm pitch, 0.80 mm finished holes |
| D29 BAT48RL | DO-35 THT, vertical, anode up; 2.54 mm pitch, 0.80 mm finished holes |
| D26 1N4003 | DO-41 THT, vertical, cathode up; 2.54 mm pitch, 1.10 mm finished holes |
| U10 AT24C256 | SOIC-8, 3.9 × 4.9 mm, 1.27 mm pitch |
| D37 1N4728A, 3.3 V | DO-41 THT, vertical, cathode up; 2.54 mm pitch, 1.10 mm finished holes |
| D25 MBR20100CTG | One TO-220-3 package; units A/B share cathode pin 2 |
| A1 MCU | Pico-compatible module on two 1×20 THT headers/sockets |
| U9 Adjustometer | Shared module footprint, revision 1.4 |
| F1, 10 A | External harness fuse shown as a wiring callout; no PCB footprint |
| J32 OBD-II | External socket; excluded from PCB and PCB BOM |
| U7/U8 MCP2515 + TJA1050 | Plug-in modules, components up; headers fitted underneath |
| R1, 0.22 Ω / 50 W | Aluminium body screwed to PCB; solder lugs connected by wires |

R23-R30 replace the eight 1 kΩ branches of the former RN1 bussed resistor array.

D29 and D30 carry no K mark on the silkscreen. Their cathode is pad 1, the
rounded square one. Both bodies stand in the circles nearer the board edge.
The TO-92 inline pads leave a 0.22 mm gap. A project DRC rule accepts it for
Q1 and Q2 only, and their solder mask openings match the pads.

U6 retains the existing schematic pin positions in a project symbol. Replacing it
with a stock 4051 symbol without checking pin positions can detach wires.
D25 uses anodes 1/3 and common cathode 2, including the metal tab, according to the
[onsemi datasheet](https://www.onsemi.com/pdf/datasheet/mbr20100ct-d.pdf).
The CAN symbols describe SO as tri-state and INT as open-drain; this removes false
output conflicts without suppressing ERC checks.

The project symbol for 2N6037 uses the E-C-B pinout in the
[Central Semiconductor datasheet](https://my.centralsemi.com/datasheets/2N6034-2N6039.PDF).
These medium-power Darlingtons occupy the board interior. Only D21/D25,
Q4/Q16/Q20 and U3/U4 require the accepted edge positions for spring clips.
Their thermal design still depends on the actual loads and available cooling.
C21/C40 are mounted on the bottom directly between the DIP driver supply and
ground pins. C3/C10 are also on the bottom, beside the regulators.

A1 uses the project symbol `Fiesta_Modules:RaspberryPi_Pico_ECU`, with AGND
(pin 33) defined as a passive ground connection. Its pin positions, numbering
and footprint match the original symbol. J32 chassis ground connects to GND;
intentionally unused pins carry NC markers. `PWR_FLAG` identifies the external
12 V source at harness pin 97 and the supply after D2 feeding L7805.

Adjustometer uses I2C0 on GP0/SDA and GP1/SCL, with pull-ups on its module.
The PCF8574 and EEPROM U10 share I2C1 on GP2/SDA and GP3/SCL.
Each line has a 3.3 kΩ pull-up to 3.3 V (R31 and R32).
R33 (10 Ω) feeds A1 ADC_VREF from U4. R34 (47 kΩ), R35 (10 kΩ) and C12
(100 nF) condition J50 pin 39 for U6 input X6. R36 (10 kΩ) pulls the J50
pin 41 input to ground. R14 is 470 Ω, matching the physical fuel level circuit.
Firmware adaptation follows manufacture of the new PCB.

GP4 takes two injector inputs. J50 pin 35 (`INJECTOR`) pulls GP4 low through
D20, and D15/D18 clamp GP4 to 3.3 V and ground. J50 pin 36 (`INJECTOR-INV`) has
its own stage at the right board edge. R40 (4.7 kΩ) biases the pin from the 5 V
rail, and D29/D30 clamp it to 5 V and ground. While the pin stays below about
4.4 V (0.6 V under the 5 V rail), PNP transistor Q2 (BC307) conducts through
R41 (10 kΩ), with R42 (4.7 kΩ) as its collector load. C28 (1 µF) and R39 (330 Ω)
pass the rising collector edge to the gate of Q1 (2N7000), and R38 (10 kΩ)
discharges the gate. Q1 then pulls GP4 low for a single pulse. R37 (3.3 kΩ)
pulls GP4 up to 3.3 V.

GP4 therefore falls when pin 36 drops below the threshold. By calculation the
pulse lasts about 5-18 ms, depending on the Q1 gate threshold. While the pin
stays above the threshold, C28 discharges with a time constant of about 15 ms.
A shorter interval shortens the next pulse or suppresses it. The firmware does
not read GP4 yet. Measure both inputs with the actual harness signals before
it does.

D27, D28 and D31 protect the harness inputs at J50 pins 35, 21 and 36.
D31 sits beside the pin 36 stage, at the end of a track about 100 mm long
from the connector.
The bidirectional CA part can be fitted in either orientation, irrespective of
the K marking on the standard axial footprint. Its working standoff voltage is 28 V. The maximum
clamping voltage is 45.7 V at 13.1 A for a 10/1000 µs surge. The previous SD05C-01F had a 5 V standoff.
See the [P6KE33CA data sheet](https://www.st.com/resource/en/datasheet/p6ke33ca.pdf).

Two NUP2105L parts protect the CAN pairs. Each clamps both lines of one pair
to GND next to the module's J3 header; the CAN lines run through the TVS pads
on their way to J3. D32 serves U7 (J50 pins 100/96) from the bottom side. D38 serves U8
(J50 pins 16/15) on the top side, under the module. The part is symmetric, so
pins 1 and 2 may take either line. It has a 24 V working voltage, 26.2-32 V
breakdown and at most 30 pF per line. In an 8/20 µs surge it clamps at 44 V
or less at 8 A. See the
[NUP2105L data sheet](https://www.onsemi.com/pdf/datasheet/nup2105l-d.pdf).
Check the voltage reaching the input stages and the CAN waveforms on the assembled
board.

## Checks before fabrication

PCB3 follows the selected schematic. Electrical and thermal qualification remains necessary:

- U1/U2 use GND on pin 3 and the existing `12V_PWR` power-stage rail on pin 6.
  C21/C22/C40 decouple that rail. TC4427 is deliberately non-inverting: LOW
  turns the MOSFET off. The firmware inverts the PWM pins for it; validate
  that on the new hardware.
  Review startup/reset bias and transient protection of the driver
  supply. The specified driver supply range is 4.5-18 V; see the
  [Microchip datasheet](https://ww1.microchip.com/downloads/en/DeviceDoc/20001422G.pdf).
  The [IRF540N datasheet](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irf540n-datasheet-en.pdf)
  specifies on-resistance at a 10 V gate drive.
- U7/U8 remain on 3.3 V by the owner's decision, based on operation of the
  existing modules. This is outside the TJA1050 specified 4.75-5.25 V supply
  range. That operating observation does not establish the full temperature,
  supply or CAN loading range. See the
  [NXP datasheet](https://www.nxp.com/docs/en/data-sheet/TJA1050.pdf).
  A future 5 V option requires review of SPI and interrupt logic levels; it is
  not part of the selected assembly.
- The owner confirmed the RP2040-Plus/RP2350-Plus pin and outline compatibility
  with Pico. A1 uses the THT footprint. Fit socket height to clear underside
  joints, and check access to the USB connector. The preview uses a standard
  Pico model; it does not reproduce the exact Plus module.
- J50 uses the accepted Ford connector geometry. Capacitor diameters, pitches
  and 25 V ratings are selected; verify actual heights against the housing.
  Check resistor dissipation and component ratings against the load. An 0805
  footprint alone does not specify a power or voltage rating.
- Check R1 temperature and heat removal under the actual load. A PCB mounting
  pattern does not establish the dissipation available without a heatsink.

The PCB requires 70 µm finished copper on both outer layers and at least 25 µm
plating in the current-sharing vias. Overall board thickness remains 1.6 mm.
Do not substitute 35 µm copper without resizing the current paths.

| Current path | Routing |
| --- | --- |
| J50.67/69 to Q20 drain | 4 mm trunk; each connector exit uses 1 mm on both layers, widening to 2 mm per layer before merging |
| Q20 drain to D25.3 | Parallel 2 mm tracks on both layers |
| Q20 source to R1.2 | 4 mm trunk; short 2 mm tracks on both layers at Q20 |
| Q16 drain and D25.1 | 3 mm trunk, 2 mm terminal connections; connector escape uses 0.8 mm on both layers |
| D25.2 supply and main GND return | 4 mm trunks; short paired terminal connections |

The provisional allocation is 12 A for Q20, 6 A for Q16 and 18 A for their shared
supply and return. These are design assumptions, not measured continuous-current
ratings. Using the external-layer IPC-2221 estimate documented in the
[KiCad calculator manual](https://docs.kicad.org/5.1/en/pcb_calculator/pcb_calculator.html#_track_width),
4 mm of 70 µm copper gives approximately 13 °C rise at 12 A and 32 °C at 18 A.
The estimate does not qualify an enclosed automotive assembly. Check total rail
loading, current sharing, voltage drop and temperature on the prototype,
including cold-coil startup calibration and the freewheel interval. The shunt
telemetry measures the MOSFET on interval and does not establish full-cycle RMS
current. Keep the existing harness protection; this allocation does not specify
a replacement fuse rating.

Layer transitions use groups of 1 mm / 0.5 mm vias, with six or eight vias at
the relevant transitions. Q16 has a short 1 mm fan-out into its six-via row
between the main power trunks. A single signal via is not a substitute. Critical
tracks are locked; custom DRC rules protect the connector escape widths and
separation of the three sensor nets from the Q20/Q16 current nets.

Signal tracks use 0.25-0.3 mm and low-voltage supplies use 0.45-0.6 mm.
The other actuator outputs use 0.45-1.2 mm, depending on the available routing
space; qualify their current against each connected load. The Q20/Q16 power
paths follow the wider dimensions listed above. The global minimum trace width
and copper clearance are 0.25 mm; copper-to-edge clearance remains 0.4 mm.
Both outer layers carry GND pours with stitching vias. The ADC branch runs
separately to the R1 terminal pad. The resistor's two connecting wires still
contribute their resistance to the measurement; this is not a four-wire shunt connection.
ERC and DRC do not establish supply, reset or thermal behaviour.

U9 is beside J50 pins 79, 81 and 82. SENSOR_A (pin 81) and SENSOR_C, the coil
common (pin 82), have short front-layer routes with a continuous GND guard
between them, joined to the ground plane by stitching vias and to U9 ground.
SENSOR_B runs from J50 pin 79 to U9 pin 3 on the back layer, crossing under
the pair where the guard stays on the front only. Outside the immediate connector escape, the other actuator routes also
stay at least 3 mm from the three sensor nets on either layer. The fixed
neighbouring connector pads limit separation within that escape. The high-current
returns have their own wide paths.

The front silkscreen identifies the project and author in two lines above the
ground return near the bottom edge.

Preserve electrical insulation between live TO-220 tabs and the grounded
housing where required by the part pinout. Seven chassis contacts expose GND
copper on both PCB faces, nominally Ø9.75 mm around unchanged plated Ø4.75 mm
holes. H3 is clipped by 0.405 mm at the left edge and 0.025 mm at the bottom;
H4 is clipped by 0.025 mm at the bottom. H5 retains its original 0.055 mm
flat on the left of the contact. H7 is a full round contact at
(78.74, 178.34) mm, joined to the wide ground run along the bottom edge. The two middle holes are now at
(33.45, 105.59) mm for H5 and (153.47, 105.59) mm for H6 in KiCad board
coordinates. Both moved inward by 5.00 mm. The mask openings follow the
contact shapes on both sides.
The accepted spring-clip mounting does not add individual TO-220 screw holes.

## Custom footprints

The project registers `footprints.pretty` as `FiestaFootprints`. U7/U8 and R1
already reference the new footprints. Their dimensions come from the owner's
measurements, with the assumptions below. Check the printed fit sheet against
both physical parts before ordering a PCB. It includes a 20 mm scale.

### MCP2515/TJA1050 module

`MCP2515_TJA1050_Module_J3_40x27mm` represents the module above the ECU PCB,
components facing up. Refit its 7-pin header and two-pin J3 underneath and use
mating sockets on the ECU. Choose socket height to clear solder joints and any
components below the module. Under U8 this includes D38, a SOT-23 beside J3;
solder it before fitting the socket. A custom DRC rule allows its courtyard
inside the module outline. The module's corner mounting holes are not drilled
through the ECU; their positions have not been measured.

Coordinates below are a top view, in mm, with VCC at (0, 0) and INT above it.
The header pitch is 2.54 mm. CAN L is pad 8; CAN H is pad 9, nearer the crystal.

| Pad | Signal | X | Y |
| --- | --- | ---: | ---: |
| 1 | VCC | 0 | 0 |
| 2 | GND | 0 | -2.54 |
| 3 | CS | 0 | -5.08 |
| 4 | SO | 0 | -7.62 |
| 5 | SI | 0 | -10.16 |
| 6 | SCK | 0 | -12.70 |
| 7 | INT | 0 | -15.24 |
| 8 | CAN L / J3 | 29 | -6.35 |
| 9 | CAN H / J3 | 29 | -8.89 |

The body measures 40 × 27 mm, extending from X = -1 to 39 mm. The main header
is centred vertically, giving 5.88 mm from each end pin to the corresponding
edge, consistent with the approximately 6 mm measurement. J3 uses the midpoints
between CS/SO and SO/SI. Its exact vertical alignment still needs the physical
fit check. Pads are 1.7 mm with 1 mm drills. The footprint reserves the module
outline and socket bodies in the courtyard; it contains no host-board edge cuts.

The older `MCP2515_CAN_Module_7P54` footprint has unverified generic geometry
and a 5.08 mm CAN pad pitch. Do not use it for this J3 connection. It remains
in the library because other, unreviewed projects still reference it.

### Aluminium resistor

`R_Aluminium_50W_50x26mm_Mount40x20mm_Wired` follows a 50 × 15 mm body with
two diagonal mounting ears, each 8.5 mm wide along the 50 mm axis. The ears
extend the overall height in the PCB plane to 26 mm. They are centred at
X = -20 mm on the lower side and X = +20 mm on the upper side. The screw
centres remain (-20, +10) and (+20, -10) mm, giving a 40 × 20 mm separation.

The footprint assumes M3 screws and 3.2 mm unplated clearance holes. Confirm
screw size against the part; its hole diameter was not supplied. Electrical pads
1 and 2 lie at (-34.5, 0) and (+34.5, 0) mm, giving a 69 mm centre pitch
matching the owner's revised terminal span. Each has a 5 mm pad and a
2 mm plated hole for a short wire. Verify wire size and strain
relief against the actual current and mounting arrangement.

A keepout follows the body and ears with a 0.5 mm margin on both outer copper
layers. The courtyard follows the same contour and adds narrow corridors for
the terminals and wire pads. The areas beside the ears and terminal corridors
remain available for other components. Heat removal, insulation, underside
clearances and the resistor's actual temperature remain part of physical
validation.
