// Layout of the mains parts in a 16 x 20 x 8 in (400 x 500 x 200 mm) steel box. For planning only:
// nothing here is printed. Wiring rules are in mains_wiring.html, which wins if the two disagree.
//
// Units: mm. Seen from the front: x right, y up, z toward the viewer. Origin = the box's bottom left
// back corner, outside. Sizes marked "assumed" must be checked against the real part before drilling.

use <enclosures/controller_box.scad>

view = "open";        // "open" (door swung back), "nodoor" or "closed"
show_wires = true;

box = [400, 500, 200];
skin = 1.5;
plate_at = [30, 30, 15];  plate = [340, 440, 2];         // assumed
pz = plate_at[2] + plate[2];                              // front of the mounting plate

// each part: [x, y, z, width, height, depth]
sink1    = [120, 300, pz, 70, 125, 50];                   // assumed: heat sinks 125 x 70 x 50, fins vertical
sink2    = [225, 300, pz, 70, 125, 50];                   // assumed
ssr      = [45, 63, 23];
block    = [110, 222, pz, 120, 40, 25];                   // assumed
earthbar = [270, 232, pz, 80, 14, 12];                    // assumed
breaker_shoulder = 60;                                    // assumed: rail to the step that shows through the door
breaker  = [60, 78, box[2] - 2 - breaker_shoulder, 36, 105, 75]; // raised, so its handle reaches through the door
fuses    = [130, 90, pz + 7.5, 36, 82, 62];               // assumed
psu      = [250, 70, pz, 97, 99, 36];                     // the larger of the two 50 W Mean Well cases
fan      = [skin, 315, 50, 25, 120, 120];                 // left wall, high, blowing out
intake   = [box[0] - skin - 12, 60, 60, 12, 120, 120];    // right wall, low, with a filter
parts = [["sink1",sink1],["sink2",sink2],["block",block],["earthbar",earthbar],["breaker",breaker],
         ["fuses",fuses],["psu",psu],["fan",fan],["intake",intake]];
for (p = parts) echo(str("PART ", p[0]), p[1]);

L1 = "#1E2226"; L2 = "#D7263D"; mica = "#E3C48A"; earth = "#2E9E3E"; v5 = "#F08A24"; gnd = "#2563EB"; rel = "#8B5A2B"; neu = "#9AA0A8";
$fn = 24;

module at(p) { translate([p[0], p[1], p[2]]) cube([p[3], p[4], p[5]]); }
module wire(c, d, pts) color(c) for (i = [0 : len(pts) - 2]) hull() {
    translate(pts[i]) sphere(d = d, $fn = 12); translate(pts[i + 1]) sphere(d = d, $fn = 12); }
module screw(p) color("#d8dadd") translate(p) cylinder(d = 7, h = 2);

module enclosure() color("#d9dcdc") difference() {
    cube(box);
    translate([skin, skin, skin]) cube([box[0] - 2*skin, box[1] - 2*skin, box[2]]);
    // exhaust, intake, low-voltage cable hole, and the box's own opening in the bottom
    translate([-1, fan[1] + 60, fan[2] + 60]) rotate([0, 90, 0]) cylinder(d = 114, h = 5, $fn = 60);
    translate([box[0] - 4, intake[1] + 60, intake[2] + 60]) rotate([0, 90, 0]) cylinder(d = 114, h = 5, $fn = 60);
    translate([box[0] - 4, 268, 40]) rotate([0, 90, 0]) cylinder(d = 22, h = 5);
}
module gland_plate() color("#c2c6c7") difference() {
    translate([60, -2, 25]) cube([240, 2, 120]);
    translate([78, 1, 110]) rotate([90, 0, 0]) cylinder(d = 28, h = 5);
    translate([206, 1, 60]) rotate([90, 0, 0]) cylinder(d = 28, h = 5);
}
module gland(x, z) color("#33383d") translate([x, 12, z]) rotate([90, 0, 0]) difference() { cylinder(d = 38, h = 40, $fn = 6); translate([0, 0, -1]) cylinder(d = 24, h = 42); }

module door() color("#ffffff") difference() {
    translate([0, 0, 0]) cube([box[0], box[1], 2]);
    translate([breaker[0] - 1, breaker[1] + 30, -1]) cube([breaker[3] + 2, 45, 4]);   // slot for the breaker's handle
}
module heatsink(p) {
    color("#a9b0b6") { translate([p[0], p[1], p[2] + p[5] - 8]) cube([p[3], p[4], 8]);
        for (i = [0 : 8]) translate([p[0] + i * (p[3] - 2) / 8, p[1], p[2]]) cube([2, p[4], p[5] - 7]); }
    o = [p[0] + (p[3] - ssr[0]) / 2, p[1] + 31, p[2] + p[5]];
    color("#f4f4f0") translate(o) cube(ssr);
    for (x = [7.5, 37.5], y = [5, 58]) screw(o + [x, y, ssr[2]]);
}
module breaker_part() {
    color("#8d949a") { translate([breaker[0] - 12, breaker[1] + 35, breaker[2] - 8]) cube([60, 35, 8]);
        for (x = [breaker[0] - 10, breaker[0] + 38]) translate([x, breaker[1] + 42, pz]) cube([8, 20, breaker[2] - 8 - pz]); }
    color("#eceeef") { translate([breaker[0], breaker[1], breaker[2]]) cube([36, 105, 46]);
        translate([breaker[0], breaker[1] + 30, breaker[2]]) cube([36, 45, breaker_shoulder + 4]); }
    color("#1d2023") translate([breaker[0] + 4, breaker[1] + 50, breaker[2] + 60]) cube([28, 9, 15]);
}
module fuse_part() {
    color("#8d949a") translate([fuses[0] - 12, fuses[1] + 24, pz]) cube([60, 35, 7.5]);
    color("#e4e7e9") for (i = [0, 1]) translate([fuses[0] + i*18 + .4, fuses[1], fuses[2]]) { cube([17.2, 82, 44]); translate([0, 18, 0]) cube([17.2, 46, 62]); }
}
module block_part() { color("#25292d") at(block);
    for (i = [0 : 5], y = [8, 32]) screw([tx(i + 1), block[1] + y, pz + 25]);
    color("#444a50") for (i = [0 : 6]) translate([block[0] + 7 + i*17.3, block[1], pz]) cube([1.5, 40, 31]); }
function tx(n) = block[0] + 7 + (n - .5) * 17.3 + .75;
module psu_part() { color("#b9c0c5") translate([psu[0], psu[1], psu[2]]) cube([97, 88, 36]);
    color("#25292d") translate([psu[0], psu[1] + 88, psu[2]]) cube([97, 11, 20]);
    color("#7d858b") for (i = [0 : 6], j = [0 : 5]) translate([psu[0] + 14 + i*11.5, psu[1] + 14 + j*11.5, psu[2] + 35.6]) cylinder(d = 6, h = .8); }
module fan_part() {
    color("#23272b") difference() { at(fan); translate([0, fan[1] + 60, fan[2] + 60]) rotate([0, 90, 0]) cylinder(d = 112, h = 40, $fn = 60); }
    color("#3a4046") translate([fan[0] + 4, fan[1] + 60, fan[2] + 60]) rotate([0, 90, 0]) { cylinder(d = 38, h = 18); for (a = [0 : 51.4 : 350]) rotate(a) translate([10, -9, 4]) cube([44, 18, 5]); }
    color("#c8ccd0") for (d = [30 : 26 : 110]) translate([-3, fan[1] + 60, fan[2] + 60]) rotate([0, 90, 0]) difference() { cylinder(d = d, h = 2, $fn = 60); translate([0, 0, -1]) cylinder(d = d - 3, h = 4, $fn = 60); }
}
module intake_part() { color("#23272b") difference() { at(intake); translate([intake[0] - 1, intake[1] + 60, intake[2] + 60]) rotate([0, 90, 0]) cylinder(d = 112, h = 40, $fn = 60); }
    color("#8fa3b0") translate([intake[0] + 3, intake[1] + 60, intake[2] + 60]) rotate([0, 90, 0]) cylinder(d = 112, h = 4, $fn = 60);
    color("#23272b") for (i = [-4 : 4]) translate([box[0], intake[1] + 58 + i*12, intake[2] + 8]) cube([3, 4, 104]); }

// the printed low-voltage box on the right side, on 20 mm spacers, its antenna end 30 mm above the steel
gap = 20; ctl_y = box[1] + 30 - 126.5; ctl_z = 90 + 76.5;   // where its inner corner goes; centred on the box's body, clear of the door
module on_side() { translate([box[0] + gap + 3, ctl_y, ctl_z]) rotate([0, 90, 0]) children(); }
module controller() {
    on_side() { color("#5b7d9e") { back("side"); walls(); } color("#7f9fbd") front(); }
    on_side() for (x = [26.5, 126.5], y = [30, 80]) translate([x, y, 0]) {
        color("#f4f4f0") translate([0, 0, -3 - gap]) difference() { cylinder(d = 9, h = gap); translate([0, 0, -1]) cylinder(d = 4.4, h = gap + 2); }
        color("#c9a24a") { translate([0, 0, -34.9]) cylinder(d = 4, h = 34); translate([0, 0, -3 - gap - skin - 5]) cylinder(d = 8, h = 5, $fn = 6); } }
    // thermocouple cables
    for (x = [53, 78, 103]) wire("#d8b400", 4, [[box[0] + gap + 6, ctl_y + 4, ctl_z - x], [box[0] + gap + 6, 300, ctl_z - x]]);
}

module wires() {
    top = block[1] + 32; bot = block[1] + 8; bz = pz + 28; sy = sink1[1] + 36; sz = pz + 50 + 25;
    // cord: L1, L2, neutral (capped), earth
    wire("#2b2f33", 24, [[78, -70, 110], [78, 18, 110]]);
    wire(L1, 7, [[72, 18, 110], [69, 50, 150], [69, 80, 160]]);
    wire(L2, 7, [[84, 18, 110], [87, 50, 150], [87, 80, 160]]);
    wire(neu, 6, [[74, 18, 104], [46, 44, 60], [46, 62, 40]]);  color("#f0c419") translate([46, 62, 40]) rotate([-90, 0, 0]) cylinder(d1 = 12, d2 = 6, h = 18);
    wire(earth, 6, [[84, 18, 102], [104, 40, 40], [240, 40, 40], [240, 215, 40], [280, 215, 40], [280, 239, 32]]);
    // breaker to block 1 and 2
    wire(L1, 5, [[69, 181, 160], [69, 200, 150], [69, 284, 70], [tx(1), 284, 70], [tx(1), top, bz]]);
    wire(L2, 5, [[87, 181, 160], [87, 200, 150], [87, 272, 85], [tx(2), 272, 85], [tx(2), top, bz]]);
    // block to the relays and back
    wire(L1, 5, [[tx(1), top, bz], [tx(1), 290, 60], [134, 318, 85], [140, sy, sz]]);
    wire(L1, 5, [[tx(3), top, bz], [tx(3), 290, 60], [170, 318, 85], [170, sy, sz]]);
    wire(L2, 5, [[tx(2), top, bz], [tx(2), 280, 75], [245, 280, 75], [245, sy, sz]]);
    wire(L2, 5, [[tx(4), top, bz], [tx(4), 268, 55], [275, 268, 55], [275, sy, sz]]);
    // block 3 and 4 to the kiln: mica
    wire(mica, 5, [[tx(3), bot, bz], [tx(3), 208, 50], [200, 208, 60], [200, -70, 60]]);
    wire(mica, 5, [[tx(4), bot, bz], [tx(4), 214, 60], [212, 214, 60], [212, -70, 60]]);
    wire(earth, 5, [[206, -70, 52], [206, 20, 52], [248, 48, 34], [248, 206, 34], [292, 206, 34], [292, 239, 32]]);
    // fuses to the 5 V supply
    wire(L1, 3, [[tx(1), bot, bz], [tx(1), 200, 50], [139, 186, 55], [139, 170, 55]]);
    wire(L2, 3, [[tx(2), bot, bz], [tx(2), 200, 50], [157, 186, 55], [157, 170, 55]]);
    wire(L1, 3, [[139, 92, 55], [139, 62, 30], [226, 62, 30], [226, 190, 30], [261, 190, 38], [261, 164, 38]]);
    wire(L2, 3, [[157, 92, 55], [157, 72, 30], [233, 72, 30], [233, 182, 30], [272, 182, 38], [272, 164, 38]]);
    wire(earth, 4, [[284, 164, 38], [284, 195, 38], [304, 206, 38], [304, 239, 32]]);
    wire(earth, 4, [[318, 239, 32], [318, 290, 45], [306, 320, 62], [292, 320, 66]]);
    wire(earth, 4, [[228, 312, 62], [207, 306, 68], [187, 312, 62]]);
    wire(earth, 4, [[340, 239, 32], [340, 212, 40], [385, 212, 40], [396, 212, 40]]);
    // low voltage, along the right side only
    wire(v5, 4, [[330, 164, 38], [330, 194, 38], [366, 194, 38], [366, 272, 44], [424, 272, 46], [427, 290, 48.5], [427, ctl_y + 4, 48.5]]);
    wire(gnd, 4, [[318, 164, 38], [318, 186, 38], [373, 186, 38], [373, 265, 42], [426, 265, 42], [427, 285, 44.5], [427, ctl_y + 4, 44.5]]);
    // fan: 5 V from the supply through its own 1 A inline fuse
    wire(v5, 2.5, [[338, 164, 38], [338, 200, 38], [379, 200, 38], [379, 290, 38], [368, 310, 38], [368, 460, 38], [40, 460, 38], [22, 432, 60]]);
    wire(gnd, 2.5, [[310, 164, 38], [310, 180, 38], [385, 180, 38], [385, 290, 38], [375, 310, 38], [375, 466, 38], [32, 466, 38], [18, 432, 60]]);
    color("#f4f4f0") translate([368, 330, 38]) rotate([-90, 0, 0]) cylinder(d = 10, h = 35);
    dy = sink1[1] + 89;
    wire(v5, 3, [[140, dy, sz], [140, 446, 92], [358, 446, 92], [358, 276, 36], [424, 276, 34], [426, 292, 33.5], [426, ctl_y + 4, 33.5]]);
    wire(v5, 3, [[245, dy, sz], [245, 446, 92]]);
    wire(rel, 3, [[170, dy, sz], [170, 438, 84], [350, 438, 84], [350, 262, 34], [424, 262, 32], [426, 285, 29.5], [426, ctl_y + 4, 29.5]]);
    wire(rel, 3, [[275, dy, sz], [275, 438, 84]]);
}

enclosure(); gland_plate(); gland(78, 110); gland(206, 60);
color("#c9cecf") translate(plate_at) cube(plate);
heatsink(sink1); heatsink(sink2); breaker_part(); fuse_part(); block_part(); psu_part(); fan_part(); intake_part();
color("#c79a3b") at(earthbar);
for (i = [0 : 6]) screw([earthbar[0] + 10 + i*10, 239, pz + 12]);
controller();
if (show_wires) wires();
if (view == "closed") translate([0, 0, box[2] - 2]) door();
if (view == "open") translate([0, 0, box[2]]) rotate([0, -115, 0]) translate([0, 0, -2]) door();
