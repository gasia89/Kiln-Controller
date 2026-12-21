# Enclosures

Parametric OpenSCAD models for the two printed enclosures, sized for ABS-like resin on an
Elegoo Saturn 4 Ultra. Every part fits the build plate whole.

| File | Parts | Holds |
|---|---|---|
| `controller_box.scad` | `base`, `lid` | FireBeetle 2 ESP32-E on a 50 × 70 mm perfboard, HW-125 microSD, up to two CT1780 boards. Low voltage only: the SSRs, heat sinks and 2-pole breaker go in a separate metal box. |
| `remote_case.scad` | `front`, `back` | DFR1092 3.5" display, FireBeetle 2 ESP32-E, 955565 LiPo (68 × 56 × 9.75 mm measured). The display screws to four posts on the bezel through its own 2 mm corner holes; the posts are 3.75 mm tall, the measured step from the glass to the board. |

`controller_wiring.html` is the controller perfboard's wiring diagram, every wire coloured by what it carries. Open it in a browser.

Export a part (OpenSCAD 2021.01 or later):

```
openscad -D 'part="base"' -o stl/controller_base.stl controller_box.scad
```

Ready-made exports are in `stl/`. Re-export after changing any measurement.

## Screws

Every screw that shows outside is an M2.5 countersunk (90°) hex socket screw, seated flush. The
countersinks are sized for the kit's 5.0 mm heads (measured), with 0.3 mm clearance (`csk_d = 5.3`).
Every screw ends in a nut: screws threaded straight into the resin stripped out. Nuts sit in
pockets or slots, inside the parts or flush with the outside.

| Where | Screw | Into |
|---|---|---|
| Controller lid (4) | M2.5 × 16 countersunk, flush | An M2.5 nut slid into the slot in each corner boss, halfway up. Fit the nuts before the perfboard. |
| Controller perfboard (4) | M2.5 × 10 with a washer | An M2.5 nut pressed up into the hex pocket under each standoff, from below the floor. |
| Remote back cover (4) | M2.5 × 10 countersunk, flush | An M2.5 nut slid into the slot in each boss, from the battery side. Fit the nuts before the battery. |
| Remote display (4) | M2 × 5, from behind the display | An M2 nut slid into the slot in each bezel post, from the end-wall side, under 1 mm of plastic. Fit the nuts before the display. |
| Remote FireBeetle (2) | M2 × 6, from the FireBeetle's side | An M2 nut pressed into the hex pocket on the outside of the back cover, flush. |

The display and the FireBeetle have 2 mm holes, too small for M2.5, so they keep M2 screws.

## Measure before printing

The models use published or estimated sizes where the parts weren't measured. Check and update
these variables at the top of each file:

- `controller_box.scad`: `board_hole_inset` (perfboard corner holes), `sd_y` and `sd_z` (HW-125 card
  slot), the CT1780 bay (outline of the boards), and the 8.5 mm female header height in `fb_pcb_top_z`.
- `remote_case.scad`: the display's window and hole positions come from DFRobot's dimension
  drawing. The FireBeetle holes (`fb_holes`, 22.3 mm apart) were corrected against a print.
  The display posts are now 6.4 mm across to hold the nuts: check they clear the glass and the
  header's solder joints on the display board.

## Mounting the controller box

Keep the FireBeetle's antenna (the end opposite USB-C) clear of metal: mount the box on spacers at
least 20 mm long, or beside the metal box, with the antenna side facing away and the glands facing
down. Keep it off the kiln's shell; ABS-like resins soften at roughly 50–70 °C.
