# Adjustometer fabrication specification

This page covers a bare-board order from JLCPCB, without assembly or a stencil. Generate the
package locally from the KiCad project with the commands in the
[assembly reference](ASSEMBLY.md#fabrication-files); generated archives are not stored in Git.
The PCB fabrication revision is 1.4. J1/J2 positions, mounting holes and the outline match the
Rev1_4 module footprint used by the ECU. Regenerate the package for every revision: one from an
earlier revision describes a different circuit.

## Order settings

| Setting | Requirement |
| --- | --- |
| Base material | FR-4, two copper layers |
| Dimensions | 45.00 x 36.00 mm, single board without a panel |
| PCB thickness | 1.6 mm |
| Outer copper weight | 1 oz, nominal 35 um per side |
| Surface finish | ENIG |
| Solder mask | Green, both sides; see the mask notes below before changing colour |
| Silkscreen | White, both sides |
| Via covering | Tented |
| Smallest via | 0.30 mm hole, 0.60 mm pad; no special via option needed |
| Board outline tolerance | +/-0.2 mm (regular) |
| Electrical test | All bare boards |
| Assembly, stencil | None |

The board needs no controlled impedance, blind/buried vias, filled vias, slots, castellated
holes or edge plating. The silkscreen has no reserved area for an order number or other mark.
Choose the marking option on the order page; check its current terms and price there.

The four mounting-hole centres are 3.50 mm from their adjacent edges, with 38.00 x 29.00 mm
spacing. They are unplated 3.20 mm holes without copper pads. Keep the copper-free screw-head
area of nominal radius 3.20 mm around each hole on both sides; the Gerbers retain the polygonal
keepout boundaries from the PCB.

## Manufacturing data

Upload `adjustometer-fabrication.zip` to JLCPCB. It contains only the files that define the
bare board:

- seven Gerber X2 layers with netlist attributes and Protel file extensions: front/back copper,
  solder mask and silkscreen, and the board outline (`.gm1`);
- separate metric PTH and NPTH Excellon files with decimal coordinates and absolute origin;
- the Gerber job file.

`adjustometer-fabrication-docs.zip` holds the material for review and parts purchase: this
specification as `JLCPCB-fabrication.md`, the PDF drill maps, a 1:1 mechanical drawing, a
schematic BOM and `SHA256SUMS` for the files of both archives. The BOM lists tolerance, TCR,
dielectric and voltage for each resistor and capacitor; manufacturer part numbers and the
header mounting variant still need selection.

Edge.Cuts centre lines define the finished outline; the Excellon files define finished hole
sizes and centres. All layers and both drill files share the KiCad absolute origin. Do not
mirror bottom layers or drill files.

## Design against JLCPCB limits

The layout follows the published JLCPCB
[capabilities](https://jlcpcb.com/capabilities/pcb-capabilities) for a two-layer, 1 oz board
and its [KiCad 9 export guide](https://jlcpcb.com/help/article/how-to-generate-gerber-and-drill-files-in-kicad-9).

| Item | Board | JLCPCB limit |
| --- | --- | --- |
| Track width / clearance | 0.25 mm signal, 0.50 mm power / 0.20 mm | 0.10 / 0.10 mm |
| Copper to routed edge | 0.50 mm | 0.20 mm |
| Hole edge to copper of another net | at least 0.28 mm | 0.28 mm |
| Pad hole to pad hole, edge to edge | at least 0.52 mm (TO-92) | 0.45 mm |
| Vias | 0.30 mm hole, 0.60 mm pad | 0.15 mm hole, 0.25 mm pad |
| PTH annular ring | 0.35-0.40 mm; TO-92: 0.15 mm | 0.18 mm minimum, 0.25 mm recommended |
| Solder mask web | 0.11 mm | 0.10 mm green; 0.13 mm black and white |
| Silkscreen line width | 0.15 mm | 0.15 mm |
| Silkscreen text height | 0.80 mm references and labels; 1.00 mm board name | 1.00 mm |
| Silkscreen to solder-mask opening | at least 0.16 mm | 0.15 mm |

Two items sit below the JLCPCB figures:

- Q1 and Q3 use the standard 1.27 mm-pitch TO-92 footprint: 1.05 x 1.50 mm pads with 0.75 mm
  finished holes. The ring is 0.15 mm across the pitch and 0.375 mm along the pad. Wider pads
  would cut the 0.11 mm mask bridges below the 0.10 mm minimum, and smaller holes would no
  longer fit BC547 leads. Check these pads in the JLCPCB DFM report; keep the hole sizes and
  centres, and review any proposed pad change before release.
- Reference designators and connector labels are 0.80 mm high with 0.15 mm strokes. They
  may print less sharply than text at the 1.00 mm figure.

The mask uses a 0.055 mm expansion. Keep green, or another colour with a 0.10 mm web limit:
black and white need 0.13 mm, which the TO-92 bridges do not meet. Resolve DFM comments
against this specification before releasing production. Fabrication review does not qualify
the electrical circuit or replace prototype testing.
