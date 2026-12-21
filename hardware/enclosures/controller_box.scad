// Kiln controller enclosure: low-voltage parts only (FireBeetle 2 ESP32-E on a 50 x 70 mm
// perfboard, HW-125 microSD reader, up to two CT1780 boards). Relays, heat sinks and the
// 2-pole breaker live in a separate metal box: never put mains parts in this printed box.
//
// Printed in ABS-like resin on an Elegoo Saturn 4 Ultra (both parts fit the plate).
// Units: mm. Inner origin = inner corner at the USB/SD wall (x = 0) and the top wall (y = 0),
// floor top at z = 0. Cables leave through the bottom wall (y = inner_d), away from the antenna.
//
// Render one part:  openscad -D 'part="base"' -o base.stl controller_box.scad
//                   openscad -D 'part="lid"'  -o lid.stl  controller_box.scad

part = "assembly"; // "base", "lid" or "assembly"

/* [Box] */
inner_w = 73;      // x: USB/SD wall to antenna wall
inner_d = 110;     // y: top wall to gland wall
inner_h = 26;      // floor top to rim
wall = 2.5;
floor_t = 2.5;
corner_r = 3;

/* [Perfboard] 50 x 70 mm, mounted on 4 standoffs */
board_x = 3.5;           // board's left edge (FireBeetle overhangs 3 mm toward the USB wall)
board_y = 5;
board_w = 50;
board_d = 70;
board_hole_inset = 2.5;  // measure: corner hole centres from the board edges
standoff_h = 5;
standoff_d = 7;          // M2.5 x 10 + washer from above, nut pressed up from under the floor

/* [FireBeetle 2 ESP32-E] on female headers */
fb_pcb_top_z = standoff_h + 1.6 + 8.5 + 1.6; // standoff + perfboard + header + FireBeetle PCB
usb_y = board_y + 15.24;                      // centre of the USB-C port
usb_z = fb_pcb_top_z + 1.6;
usb_cut = [12.5, 7.5];                        // room for a cable's overmould

/* [HW-125 microSD] card slot at the left wall */
sd_y = board_y + 43;     // measure: centre of the card slot
sd_z = 12;               // measure: card slot height above the floor
sd_cut = [16, 5];

/* [Cable glands] PG7, 12.5 mm thread */
gland_d = 12.6;
gland_x = [12, 36.5, 61]; // SSR control cable, thermocouple 1, thermocouple 2
gland_z = 13;

/* [Screws] M2.5 countersunk (90 degree) hex socket screws and M2.5 nuts from the kit */
m25_clear = 2.8;
csk_d = 5.3;             // head 5.0 (measured) + clearance
nut_af = 5.4;            // M2.5 nut 5.0 across flats + clearance
nut_h = 2.3;             // M2.5 nut 2.0 thick + clearance

/* [Lid] M2.5 x 16 countersunk, flush, into nuts slid into slots in the corner bosses */
lid_t = 3;
lip_h = 3;
lip_t = 1.6;
fit = 0.3;               // clearance between lip and wall
boss_d = 7;
boss_inset = 1.5;        // boss centre from the inner corner
lid_nut_z = 15;          // bottom of the nut slot above the floor; a 16 mm screw ends 2 mm below it

/* [Mounting ears] spaced at least 20 mm off the metal box (antenna) */
ear_y = [16, 94];
ear_len = 12;
ear_w = 12;
ear_t = 4;
ear_hole = 4.5;

$fn = 48;
outer_w = inner_w + 2 * wall;
outer_d = inner_d + 2 * wall;
base_h = floor_t + inner_h;

// 90 degree countersink whose rim is at z = top, with headroom above it
module countersink(top) {
    translate([0, 0, top - (csk_d - m25_clear) / 2]) cylinder(d1 = m25_clear, d2 = csk_d, h = (csk_d - m25_clear) / 2 + 0.001);
    translate([0, 0, top]) cylinder(d = csk_d, h = 1);
}

module rounded_box(w, d, h, r) {
    translate([r, r, 0]) linear_extrude(h) offset(r) square([w - 2 * r, d - 2 * r]);
}

boss_pos = [[boss_inset, boss_inset], [inner_w - boss_inset, boss_inset],
            [boss_inset, inner_d - boss_inset], [inner_w - boss_inset, inner_d - boss_inset]];

board_holes = [for (x = [board_hole_inset, board_w - board_hole_inset])
               for (y = [board_hole_inset, board_d - board_hole_inset])
               [board_x + x, board_y + y]];

module base() {
    difference() {
        union() {
            // shell
            difference() {
                translate([-wall, -wall, -floor_t]) rounded_box(outer_w, outer_d, base_h, corner_r);
                translate([0, 0, 0]) rounded_box(inner_w, inner_d, inner_h + 1, max(corner_r - wall, 0.5));
            }
            // lid bosses, full height
            for (p = boss_pos) translate([p[0], p[1], -floor_t]) cylinder(d = boss_d, h = base_h);
            // perfboard standoffs
            for (p = board_holes) translate([p[0], p[1], 0]) cylinder(d = standoff_d, h = standoff_h);
            // mounting ears on both side walls
            for (y = ear_y, side = [0, 1])
                translate([side == 0 ? -wall - ear_len : inner_w + wall, y - ear_w / 2, -floor_t])
                    difference() {
                        hull() {
                            cube([ear_len, ear_w, ear_t]);
                        }
                        translate([side == 0 ? ear_len / 2 - 1 : ear_len / 2 + 1, ear_w / 2, -1])
                            cylinder(d = ear_hole, h = ear_t + 2);
                    }
        }
        // lid screw holes, blind, each through a nut slot that opens toward the middle of the box
        for (p = boss_pos) let(a = atan2(p[1] < inner_d / 2 ? 1 : -1, p[0] < inner_w / 2 ? 1 : -1)) {
            translate([p[0], p[1], lid_nut_z - 4]) cylinder(d = m25_clear, h = inner_h - lid_nut_z + 5);
            translate([p[0], p[1], lid_nut_z]) rotate([0, 0, a + 60]) cylinder(d = nut_af / cos(30), h = nut_h, $fn = 6);
            translate([p[0], p[1], lid_nut_z]) rotate([0, 0, a]) translate([0, -nut_af / 2, 0]) cube([boss_d, nut_af, nut_h]);
        }
        // perfboard screw holes, nuts pressed up into hex pockets from under the floor
        for (p = board_holes) {
            translate([p[0], p[1], -floor_t - 1]) cylinder(d = m25_clear, h = floor_t + standoff_h + 2);
            translate([p[0], p[1], -floor_t - 0.01]) cylinder(d = nut_af / cos(30), h = floor_t + 1, $fn = 6);
        }
        // USB-C on the left wall
        translate([-wall - 1, usb_y, usb_z]) rotate([0, 90, 0])
            linear_extrude(wall + 2) offset(1.5) square([usb_cut[1] - 3, usb_cut[0] - 3], center = true);
        // microSD slot on the left wall
        translate([-wall - 1, sd_y - sd_cut[0] / 2, sd_z - sd_cut[1] / 2]) cube([wall + 2, sd_cut[0], sd_cut[1]]);
        // cable glands on the bottom wall
        for (x = gland_x) translate([x, inner_d - 1, gland_z]) rotate([-90, 0, 0]) cylinder(d = gland_d, h = wall + 2);
        // zip-tie slots in the CT1780 bay, two per board
        for (cx = [18, 55], dy = [-9, 9])
            translate([cx - 2, (inner_d + board_y + board_d) / 2 + dy - 1.5, -floor_t - 1]) cube([4, 3, floor_t + 2]);
    }
}

module lid() {
    difference() {
        union() {
            translate([-wall, -wall, 0]) rounded_box(outer_w, outer_d, lid_t, corner_r);
            // locating lip inside the walls, cut back around the bosses
            difference() {
                translate([fit, fit, -lip_h]) rounded_box(inner_w - 2 * fit, inner_d - 2 * fit, lip_h, 0.8);
                translate([fit + lip_t, fit + lip_t, -lip_h - 1])
                    rounded_box(inner_w - 2 * (fit + lip_t), inner_d - 2 * (fit + lip_t), lip_h + 2, 0.5);
                for (p = boss_pos) translate([p[0], p[1], -lip_h - 1]) cylinder(d = boss_d + 2 * fit + 1, h = lip_h + 1.01);
            }
        }
        for (p = boss_pos) {
            translate([p[0], p[1], -lip_h - 1]) cylinder(d = m25_clear, h = lid_t + lip_h + 2);
            translate([p[0], p[1], 0]) countersink(lid_t);
        }
    }
}

if (part == "base") base();
else if (part == "lid") translate([0, 0, lid_t]) rotate([180, 0, 0]) lid();
else {
    color("#d8d4c8") base();
    color("#bfb8a6", 0.6) translate([0, 0, inner_h + 8]) lid();
}
