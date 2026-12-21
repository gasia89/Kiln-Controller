# Enclosures

Parametric OpenSCAD models for the two printed enclosures, sized for ABS-like resin on an
Elegoo Saturn 4 Ultra. Every part fits the build plate whole.

| File | Parts | Holds |
|---|---|---|
| `controller_box.scad` | `base`, `lid` | FireBeetle 2 ESP32-E on a 50 × 70 mm perfboard, HW-125 microSD, up to two CT1780 boards. Low voltage only: the SSRs, heat sinks and 2-pole breaker go in a separate metal box. |
| `remote_case.scad` | `front`, `back` | DFR1092 3.5" display, FireBeetle 2 ESP32-E, 955565 LiPo (68 × 56 × 9.75 mm measured). The display screws to four posts on the bezel through its own 2 mm corner holes (M2 × 5 from behind); the posts are 3.75 mm tall, the measured step from the glass to the board. |

`controller_wiring.html` is the controller perfboard's wiring diagram, every wire coloured by what it carries. Open it in a browser.

Export a part (OpenSCAD 2021.01 or later):

```
openscad -D 'part="base"' -o stl/controller_base.stl controller_box.scad
```

Ready-made exports are in `stl/`. Re-export after changing any measurement.

## Screws

Every screw that shows outside is an M2.5 countersunk (90°) hex socket screw, seated flush. The
countersinks are sized for the kit's 5.0 mm heads (measured), with 0.3 mm clearance (`csk_d = 5.3`). All sizes come from one M2.5 kit with nuts and washers.

| Where | Screw | Into |
|---|---|---|
| Controller lid (4) | M2.5 × 16 countersunk, flush | An M2.5 nut slid into the slot in each corner boss, halfway up. Fit the nuts before the perfboard. |
| Controller perfboard (4) | M2.5 × 10 with a washer | An M2.5 nut pressed up into the hex pocket under each standoff, from below the floor. |
| Remote back cover (4) | M2.5 × 8 countersunk, flush | The boss itself: the screw cuts its own thread in a 2.2 mm pilot. Don't overtighten; resin is brittle. |
| Remote display (4) | M2 × 5 | The bezel posts, through the display's 2 mm holes. |
| Remote FireBeetle (2) | M2 × 5 | The standoffs on the back cover, through the FireBeetle's 2 mm holes. |

The display and the FireBeetle have 2 mm holes, too small for M2.5, so they keep M2 screws.

## Measure before printing

The models use published or estimated sizes where the parts weren't measured. Check and update
these variables at the top of each file:

- `controller_box.scad`: `board_hole_inset` (perfboard corner holes), `sd_y` and `sd_z` (HW-125 card
  slot), the CT1780 bay (outline of the boards), and the 8.5 mm female header height in `fb_pcb_top_z`.
- `remote_case.scad`: `fb_holes` (FireBeetle mounting holes at its USB-C end). The display's window
  and hole positions come from DFRobot's dimension drawing.

## Mounting the controller box

Keep the FireBeetle's antenna (the end opposite USB-C) clear of metal: mount the box on spacers at
least 20 mm long, or beside the metal box, with the antenna side facing away and the glands facing
down. Keep it off the kiln's shell; ABS-like resins soften at roughly 50–70 °C.
