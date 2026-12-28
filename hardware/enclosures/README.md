# Enclosures

Parametric OpenSCAD models for the two printed enclosures, sized for ABS-like resin on an
Elegoo Saturn 4 Ultra. Every part prints whole, but the controller's must be tilted or stood on edge.

| File | Parts | Holds |
|---|---|---|
| `controller_box.scad` | `front`, `walls`, `back` | FireBeetle 2 ESP32-E and the power parts on two 50 × 70 mm perfboards, an HW-125 microSD reader, up to three CT1780 boards. Low voltage only: the SSRs, heat sinks, 5 V supply and 2-pole breaker go in a separate metal box. |
| `remote_case.scad` | `face`, `ring`, `back`, `leg`, `battery_cover` | DFR1092 3.5" display, FireBeetle 2 ESP32-E, 955565 LiPo (68 × 56 × 9.75 mm measured). The display screws to four posts on the bezel through its own 2 mm corner holes; the posts are 3.75 mm tall, the measured step from the glass to the board. |

`controller_wiring.html` is the wiring diagram for the two controller perfboards, every wire coloured by what it
carries. `../mains_wiring.html` covers the metal box. Open them in a browser.

Export a part (OpenSCAD 2021.01 or later):

```
openscad -D 'part="back"' -o stl/controller_back.stl controller_box.scad
```

Ready-made exports are in `stl/`. Re-export after changing any measurement.

## Screws

Every screw that shows outside is an M2.5 countersunk (90°) hex socket screw, seated flush. The
countersinks are sized for the kit's 5.0 mm heads (measured), with 0.3 mm clearance (`csk_d = 5.3`).
Every screw ends in a nut: screws threaded straight into the resin stripped out. Nuts
press into hex pockets open to the outside, or sit loose behind a board: slots inside the
case filled with supports when printed. Block supports inside the pockets in the slicer.

| Where | Screw | Into |
|---|---|---|
| Controller case (4) | M2.5 × 25 countersunk, flush in the front, down into the back's corner posts | An M2.5 nut at the bottom of the deep hex pocket behind each post. Push it in with a screw or a rod. |
| Controller CT1780 boards (2 each) | M2.5 × 10 with a washer | An M2.5 nut pressed into the hex pocket behind each standoff. |
| Controller perfboards and microSD reader (4 each) | M2 × 10 countersunk, from the board's side, no washer | An M2 nut pressed into the hex pocket behind each standoff. |
| Remote case (4) | M2.5 × 20 countersunk, flush in the face, right through all three parts | An M2.5 nut pressed into the hex pocket in the floor of the leg's pocket. |
| Remote leg hinge, side (1) | M2.5 × 25 countersunk, flush in the left side wall | An M2.5 nut dropped into the notch in the first hinge ear. |
| Remote leg hinge, middle (1) | M2.5 × 16 countersunk, between the two middle ears | An M2.5 nut dropped into the notch in the far ear. |
| Remote display (4) | M2 × 10 countersunk, flush in the face, through the post and the display board | An M2 nut behind the display board. |
| Remote battery cover (2) | M2.5 × 8 countersunk, from inside, through the cover's tabs | An M2.5 nut pressed into the floor of the leg's pocket. |
| Remote FireBeetle (2) | M2 × 6, from the FireBeetle's side | An M2 nut pressed into the hex pocket in the floor of the leg's pocket, flush. |

The display and the FireBeetle have 2 mm holes, too small for M2.5, so they keep M2 screws.

## Remote: parts, printing and leg

The four case screws clamp the face, the ring of walls and the back together (101 × 72 × 30 mm
closed). A small groove marks each seam.

- Print the face, back and leg standing on edge, and the ring standing on its front edge (the end
  where the bosses are flush with the wall). On edge, the top side of the display window is a long
  overhang: tilt the face in its own plane, or support that side.
- The battery sits under its own cover, screwed to the back: 1.5 mm of plastic between it and the
  display screws, whose tips end 0.5 mm short of the cover. Don't use display screws longer than
  10 mm. The cover leaves 0.5 mm for the battery to swell, and its right end is open for the lead.
- The leg is nearly as large as the back (96 × 62 × 5.7 mm) and folds flush into it. Its heel stops
  it at 55°, where the remote leans back about 30° with the foot about 50 mm behind it. Catch the
  leg by the gap in the bottom rim.
- Six pockets in the leg's inner face take 10 × 3 mm neodymium discs, so the folded remote sticks to
  steel. Push each disc down against the 0.6 mm outer skin and hold it with epoxy, below the leg's
  surface. Estimated pull is about 0.9 kg per disc on thick steel (N35 assumed), less on thin or
  painted sheet. Pull the remote off by its top edge; pulling the bottom opens the leg.
- Never stick it to the kiln or anything hot: heat harms the battery, resin and magnets. Steel right
  behind the antenna shortens the radio range, so check the signal where it will hang.
- Tighten the hinge screws until the leg holds its position, with a drop of threadlocker that is
  safe for plastics; some kinds crack resin.
- No hinge metal goes near the FireBeetle's antenna at the top right.
- USB-C is on the bottom edge, so the remote charges lying down, not standing.

## Controller: parts, printing and wiring

Closed it is 158 × 129 × 36 mm, plus 13 mm for the ears at each side.

- `back` carries every part and all the wiring. `walls` is a plain ring that lifts off over it, with
  nothing to unplug; `front` is a flat plate. The same four screws hold all three.
- The FireBeetle's own USB-C has no opening. For a USB recovery, turn the breaker off, take out
  the four screws, lift off the front and walls, pull fuse F3 so the 5 V supply is disconnected, and plug in.
- Remove the microSD card before lifting the walls off.
- Along the bottom, left to right: microSD reader, three CT1780 boards, 5 V cable, SSR cable. Above them
  the left perfboard carries the FireBeetle and the microSD connector J3, the right one the 5 V input, fuse,
  relay driver and thermocouple connectors.
- A 5-pin 90° header pair, J5, joins the two perfboards: male on the left, female on the right. Plug it
  together and test both boards in the box before soldering it; the boards then lift in and out as one piece.
- The HW-125 sits on four standoffs with its card slot at the bottom wall, held by M2 × 10 screws. Six
  female-to-female jumper wires, 10 cm or less, run from its pins to J3. Pull them off its pins to make
  room for a USB cable at the FireBeetle.
- 5 V comes from the Mean Well in the metal box over 18 AWG wire, through the hole at the bottom below J4.
  Fuse F3 (2 A slow-blow, 5 × 20 mm, in a covered PCB holder) sits on the right perfboard after J4. Solder
  wires straight to the holder's pins. There is no power switch: the kiln's breaker switches the controller too.
- All cables leave through notches under the bottom wall.
  Zip-tie each one through its floor slots so a pull never reaches a terminal.
- The 5 V opening carries two wires: Mean Well `+V` to J4 `+` and `−V` (ground) to J4 `−`. The SSR opening carries
  J1 `+` and `−` to both SSRs' DC inputs. **J1 `−` is not ground:** Q1 connects it to ground only while heating.
  Joined to ground, both SSRs stay on and the controller can't turn them off.
- Give every CT1780 a different DIP address.
- At 129 mm the parts are too deep to lie flat on the Saturn 4 Ultra's 123 mm plate: tilt the back about
  45°, and print the walls and front on edge or tilted.

## Fit

The remote's face and back and the controller's front and back have a locating lip with 0.8 mm of clearance
on each side (`seam_gap` in the remote, `fit` in the controller); 0.3 mm was very tight on the first print. The screws set the
final position.

## Sizes the models use

They are set at the top of each file. Check anything not marked as measured before printing:

- `controller_box.scad`: all mounted boards are measured. Perfboards: 70.12 × 50 mm, M2 holes 1.5 mm in from the
  edges. CT1780: holes 16 mm apart, 19 mm from the terminal end, terminal block 17.5 mm above the board.
  HW-125: 23.6 × 42.2 × 1.52 mm, holes 20 × 37.5 mm apart, card socket 1.75 mm tall.
- `remote_case.scad`: the display's window and hole positions come from DFRobot's dimension
  drawing. The FireBeetle holes (`fb_holes`, 22.3 mm apart) were corrected against a print.
  The display posts are 6.4 mm across around the nut pockets and taper to 5 mm at the board:
  check they clear the glass and the header's solder joints on the display board. The M2 × 10
  display screws assume a display board about 1.6 mm thick (not measured): up to 2.6 mm still fills
  the nut.

## Mounting the controller box

Keep the FireBeetle's antenna (the end opposite USB-C) clear of metal: mount the box on spacers at
least 20 mm long, or beside the metal box, with the antenna end (the side opposite
the cables) clear of it. Keep it off the kiln's shell; ABS-like resins soften at roughly 50–70 °C.
