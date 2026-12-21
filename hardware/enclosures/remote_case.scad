// Kiln remote handheld case: DFRobot DFR1092 3.5" display (95.0 x 54.5 x 5.7 mm) at the front,
// a 955565 LiPo (measured 68 x 56 x 9.75 mm) and a FireBeetle 2 ESP32-E (25.4 x 60 mm) behind it.
// The FireBeetle stands across the case's width: USB-C in the bottom wall for charging, PCB antenna
// at the top wall, clear of the battery and of metal.
//
// Printed in ABS-like resin on an Elegoo Saturn 4 Ultra.
// Units: mm. Origin = inner corner at the left wall (x = 0) and top wall (y = 0); z = 0 is the
// front face's outer surface and z increases toward the back.
//
// Render one part:  openscad -D 'part="front"'  -o front.stl  remote_case.scad
//                   openscad -D 'part="back"'   -o back.stl   remote_case.scad

part = "assembly"; // "front", "back" or "assembly"

/* [Case] */
inner_l = 97;
inner_w = 68;
wall = 2.2;
front_t = 1.6;
corner_r = 6;
back_t = 2;

/* [Display] DFR1092 */
disp = [95.0, 54.5, 5.7];
disp_fit = 0.4;
active = [73.94, 48.96];
window_margin = 0.6;     // window is this much larger than the active area on each side
window_dx = 0;           // DFRobot drawing: active area within about 0.1 mm of centred
window_dy = 0;
// The display's 2 mm holes are on bare board at the ends, beyond the glass: 2.5 mm in from each
// edge, 90 x 50 mm apart. Posts from the bezel meet the board; M2 x 5 screws go in from behind,
// into M2 nuts slid into slots inside the posts, under 1 mm of plastic.
disp_holes = [for (x = [2.5, 92.5]) for (y = [2.5, 52]) [x, y]];
glass_to_board = 3.75;   // measured: front of the glass to the front of the board at a hole
post_d = 6.4;
post_nut_cover = 1;      // plastic between the nut and the display board
window_chamfer = 1.2;

/* [Battery] 955565 LiPo, measured */
batt = [68, 56, 9.75];
batt_x = 2;

/* [FireBeetle] */
fb = [25.4, 60];
fb_x = 71;
fb_y = 6.5;              // antenna end; the USB-C end is at fb_y + 60
fb_standoff = 3;
fb_holes = [[1.55, 57.7], [23.85, 57.7]]; // from the antenna-end corner; 22.3 apart, checked on a print
fb_standoff_d = 4.2;     // the outer hole sits 2.15 mm from the wall
usb_cut = [12.5, 7.5];

/* [Behind the display] */
head_gap = 1.5;          // room for the display screws' heads under the battery

/* [Nuts] every screw ends in a nut; resin threads strip */
m2_clear = 2.4;
m2_nut_af = 4.3;         // M2 nut 4.0 across flats + clearance
m2_nut_h = 1.9;          // M2 nut 1.6 thick + clearance
m25_clear = 2.8;
m25_nut_af = 5.4;        // M2.5 nut 5.0 across flats + clearance
m25_nut_h = 2.3;         // M2.5 nut 2.0 thick + clearance

/* [Back cover screws] M2.5 x 10 countersunk (90 degree), flush, into nuts in slots in the bosses */
back_boss_d = 5.5;       // boss depth from the wall is back_boss_pos y + back_boss_d / 2
back_boss_w = 9;         // boss width along the wall, room for the nut slot
back_boss_pos = [[36, 2.5], [36, 65.5], [62, 2.5], [62, 65.5]];
back_screw_l = 10;
csk_d = 5.3;             // head 5.0 (measured) + clearance

$fn = 48;
disp_z0 = front_t;                       // display front glass
disp_z1 = front_t + disp[2];             // display back
shell_h = disp_z1 + head_gap + batt[2] + 0.75;
outer = [inner_l + 2 * wall, inner_w + 2 * wall];
disp_x = (inner_l - disp[0]) / 2;
disp_y = (inner_w - disp[1]) / 2;
usb_z = shell_h - fb_standoff - 1.6 - 1.6;
back_nut_z = shell_h + back_t - back_screw_l + 1.5;   // nut slot bottom; the screw ends 1.5 mm below it
post_top = front_t + glass_to_board;

// Back cover boss footprint: a block from its wall to back_boss_d / 2 past the screw
module back_boss_2d(p, grow = 0) {
    top = p[1] < inner_w / 2;
    y0 = top ? -1 : p[1] - back_boss_d / 2;
    y1 = top ? p[1] + back_boss_d / 2 : inner_w + 1;
    offset(r = grow) offset(r = 1) offset(delta = -1) translate([p[0] - back_boss_w / 2, y0]) square([back_boss_w, y1 - y0]);
}

// Hex nut pocket at z0 with a slot to slide the nut in along +y (dir 1) or -y (dir -1);
// flats face +-x so the slot is exactly as wide as the nut
module nut_slot(af, h, dir, len) {
    rotate([0, 0, 30]) cylinder(d = af / cos(30), h = h, $fn = 6);
    translate([-af / 2, dir > 0 ? 0 : -len, 0]) cube([af, len, h]);
}

module rounded_slab(w, d, h, r) {
    translate([r, r, 0]) linear_extrude(h) offset(r) square([w - 2 * r, d - 2 * r]);
}

module front() {
    difference() {
        union() {
            difference() {
                translate([-wall, -wall, 0]) rounded_slab(outer[0], outer[1], shell_h, corner_r);
                translate([0, 0, front_t]) rounded_slab(inner_l, inner_w, shell_h, corner_r - wall);
            }
            // rails that centre the display across the width
            for (y = [disp_y - disp_fit - 1.5, disp_y + disp[1] + disp_fit])
                translate([10, y, front_t]) cube([inner_l - 20, 1.5, disp[2]]);
            // display posts: from the bezel to the board, at the display's own holes
            for (h = disp_holes) translate([disp_x + h[0], disp_y + h[1], front_t]) cylinder(d = post_d, h = glass_to_board);
            // back cover bosses, full height, against the top and bottom walls
            for (p = back_boss_pos) translate([0, 0, front_t]) linear_extrude(shell_h - front_t) back_boss_2d(p);
        }
        // display window with a chamfer toward the viewer
        let(cx = inner_l / 2 + window_dx, cy = inner_w / 2 + window_dy,
            w = active[0] + 2 * window_margin, d = active[1] + 2 * window_margin)
            hull() {
                translate([cx, cy, front_t / 2]) cube([w, d, front_t + 0.02], center = true);
                translate([cx, cy, -0.01]) linear_extrude(0.01)
                    square([w + 2 * window_chamfer, d + 2 * window_chamfer], center = true);
            }
        // display posts: screw hole and an M2 nut slot opening away from the glass (top posts
        // toward the top wall, bottom posts toward the bottom wall)
        for (h = disp_holes) translate([disp_x + h[0], disp_y + h[1], 0]) {
            translate([0, 0, front_t + 0.2]) cylinder(d = m2_clear, h = glass_to_board);
            translate([0, 0, post_top - post_nut_cover - m2_nut_h])
                nut_slot(m2_nut_af, m2_nut_h, h[1] < disp[1] / 2 ? -1 : 1, post_d);
        }
        // back cover bosses: screw hole and an M2.5 nut slot opening toward the battery
        for (p = back_boss_pos) translate([p[0], p[1], 0]) {
            translate([0, 0, back_nut_z - 3]) cylinder(d = m25_clear, h = shell_h - back_nut_z + 4);
            translate([0, 0, back_nut_z]) nut_slot(m25_nut_af, m25_nut_h, p[1] < inner_w / 2 ? 1 : -1, back_boss_d);
        }
        // USB-C through the bottom wall
        translate([fb_x + fb[0] / 2, inner_w - 1, usb_z]) rotate([-90, 0, 0])
            linear_extrude(wall + 2) offset(1.5) square([usb_cut[0] - 3, usb_cut[1] - 3], center = true);
    }
}

module back() {
    // modelled in place: plate at the back, features pointing toward the front (-z)
    difference() {
        union() {
            translate([-wall, -wall, shell_h]) rounded_slab(outer[0], outer[1], back_t, corner_r);
            // locating lip just inside the walls
            difference() {
                translate([0.3, 0.3, shell_h - 1.5]) rounded_slab(inner_l - 0.6, inner_w - 0.6, 1.5, corner_r - wall);
                translate([1.5, 1.5, shell_h - 2]) rounded_slab(inner_l - 3, inner_w - 3, 3, corner_r - wall - 1);
                for (p = back_boss_pos) translate([0, 0, shell_h - 2]) linear_extrude(2.01) back_boss_2d(p, 0.75);
            }
            // FireBeetle standoffs at its USB end and a rest under its antenna end
            for (h = fb_holes) translate([fb_x + h[0], fb_y + h[1], shell_h - fb_standoff]) cylinder(d = fb_standoff_d, h = fb_standoff);
            translate([fb_x + 1, fb_y, shell_h - fb_standoff]) cube([fb[0] - 2, 2.5, fb_standoff]);
            // battery cradle rim
            difference() {
                translate([batt_x - 1.2, (inner_w - batt[1]) / 2 - 1.2, shell_h - 2])
                    cube([batt[0] + 2.4, batt[1] + 2.4, 2]);
                translate([batt_x - 0.3, (inner_w - batt[1]) / 2 - 0.3, shell_h - 3])
                    cube([batt[0] + 0.6, batt[1] + 0.6, 4]);
                translate([batt_x + batt[0] - 1, inner_w / 2 - 6, shell_h - 3]) cube([4, 12, 4]); // lead exit
                for (p = back_boss_pos) translate([0, 0, shell_h - 3]) linear_extrude(4) back_boss_2d(p, 0.5);
            }
        }
        for (p = back_boss_pos) {
            translate([p[0], p[1], shell_h - 1]) cylinder(d = m25_clear, h = back_t + 2);
            translate([p[0], p[1], shell_h + back_t - (csk_d - m25_clear) / 2]) cylinder(d1 = m25_clear, d2 = csk_d, h = (csk_d - m25_clear) / 2 + 0.001);
            translate([p[0], p[1], shell_h + back_t]) cylinder(d = csk_d, h = 1);
        }
        // FireBeetle: M2 x 6 from the board's side through the standoff, into an M2 nut set flush
        // into the outside of the cover
        for (h = fb_holes) translate([fb_x + h[0], fb_y + h[1], 0]) {
            translate([0, 0, shell_h - fb_standoff - 1]) cylinder(d = m2_clear, h = fb_standoff + back_t + 2);
            translate([0, 0, shell_h + back_t - m2_nut_h]) rotate([0, 0, 30]) cylinder(d = m2_nut_af / cos(30), h = m2_nut_h + 1, $fn = 6);
        }
    }
}

if (part == "front") front();
else if (part == "back") translate([0, 0, shell_h + back_t]) rotate([180, 0, 0]) back();
else {
    color("#d8d4c8") front();
    color("#bfb8a6", 0.5) translate([0, 0, 10]) back();
}
