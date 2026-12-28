// Kiln remote handheld case: DFRobot DFR1092 3.5" display (95.0 x 54.5 x 5.7 mm) at the front,
// a 955565 LiPo (measured 68 x 56 x 9.75 mm) and a FireBeetle 2 ESP32-E (25.4 x 60 mm) behind it.
// The FireBeetle stands across the case's width: USB-C in the bottom wall for charging, PCB antenna
// at the top wall, clear of the battery and of metal.
//
// Five printed parts. Four screws from the front clamp the face, a ring of walls and the back
// together; a flip-out leg folds flush into a pocket in the back; a cover holds the battery to the
// back and keeps the display screws' tips away from it. The face, back and leg print standing on
// edge, the ring standing on its front edge.
//
// Printed in ABS-like resin on an Elegoo Saturn 4 Ultra.
// Units: mm. Origin = inner corner at the left wall (x = 0) and top wall (y = 0); z = 0 is the
// front face's outer surface and z increases toward the back.
//
// Render one part:  openscad -D 'part="face"'   -o face.stl   remote_case.scad
//                   openscad -D 'part="ring"'   -o ring.stl   remote_case.scad
//                   openscad -D 'part="back"'   -o back.stl   remote_case.scad
//                   openscad -D 'part="leg"'    -o leg.stl    remote_case.scad
//                   openscad -D 'part="battery_cover"' -o battery_cover.stl remote_case.scad

part = "assembly"; // "face", "ring", "back", "leg", "battery_cover", "assembly" or "standing"

/* [Case] */
inner_l = 97;
inner_w = 68;
wall = 2.2;
front_t = 2;
corner_r = 6;
back_t = 2;
seam_gap = 0.8;          // between the ring and the lips on the face and back, each side; 0.3 was very tight on a print
lip_in = 1.6;            // inner edge of the lip, from the wall; keep below 1.7, the battery cradle's edge

lip_h = 1.5;
seam_groove = 0.4;       // chamfer on both sides of each seam, so a small step looks deliberate

/* [Display] DFR1092 */
disp = [95.0, 54.5, 5.7];
disp_fit = 0.4;
active = [73.94, 48.96];
window_margin = 0.6;     // window is this much larger than the active area on each side
window_dx = 0;           // DFRobot drawing: active area within about 0.1 mm of centred
window_dy = 0;
// The display's 2 mm holes are on bare board at the ends, beyond the glass: 2.5 mm in from each
// edge, 90 x 50 mm apart. Posts from the face meet the board; M2 x 10 countersunk screws go in from
// the front, flush, through the posts and the board into M2 nuts behind the board.
disp_holes = [for (x = [2.5, 92.5]) for (y = [2.5, 52]) [x, y]];
glass_to_board = 3.75;   // measured: front of the glass to the front of the board at a hole
post_d = 6.4;            // at the face
post_top_d = 5;          // tapers to this at the display board, clear of its solder joints
disp_screw_l = 10;
disp_board_t = 1.6;      // not measured; a thinner board only moves the nuts toward the face
m2_csk_d = 4.2;          // M2 countersunk head 3.8 to 4.0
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

/* [Battery cover] a tray over the battery, screwed to the back by one tab on each long side:
   M2.5 x 8 countersunk from inside, into nuts in the leg pocket's floor */
cover_tip_gap = 0.5;     // display screw tips to the cover
cover_t = 1.5;
cover_batt_gap = 0.5;    // room for the battery to swell, or for thin foam
cover_pos = [[32, 2.5], [32, 65.5]];
cover_tab = [10, 3.6];   // along the wall, thickness
cover_pad_h = 2.5;       // pads on the back under the tabs
cover_nut_depth = 2.2;   // from the pocket floor

/* [Nuts] every screw ends in a nut; resin threads strip. All nuts press into hex pockets open to the
   outside: slots inside the case fill with supports when printed. */
m2_clear = 2.4;
m2_nut_af = 4.3;         // M2 nut 4.0 across flats + clearance
m2_nut_h = 1.9;          // M2 nut 1.6 thick + clearance
m25_clear = 2.8;
m25_nut_af = 5.4;        // M2.5 nut 5.0 across flats + clearance
m25_nut_h = 2.3;         // M2.5 nut 2.0 thick + clearance

/* [Back cover screws] M2.5 x 20 countersunk (90 degree), flush in the face, right through the ring's
   bosses into nuts in the floor of the leg pocket */
back_boss_d = 5.5;       // boss depth from the wall is back_boss_pos y + back_boss_d / 2
back_boss_w = 9;         // boss width along the wall, room for the nut pocket
back_boss_pos = [[14, 2.5], [14, 65.5], [62, 2.5], [62, 65.5]]; // the FireBeetle blocks the right corners
back_pad_web = 1.7;      // back material in front of each M2.5 nut; the ring's bosses stop short of it
back_pad_gap = 0.15;     // so the walls, not the bosses, set the seam
back_screw_l = 20;
csk_d = 5.3;             // head 5.0 (measured) + clearance

/* [Leg] folds into a pocket in the outside of the back; the nuts are in the pocket's floor */
leg_in = 2.75;           // hinge axis to the leg's inner face, 0.25 clear of the pocket's floor
leg_out = 2.95;          // hinge axis to its outer face, 0.05 below the surface so the magnets get close
leg_t = leg_in + leg_out;
leg_pocket_h = 6;
leg_border = 2;          // rim around the pocket, top and bottom (the wall thickness at the ends)
leg_gap = 0.5;           // leg to rim
leg_y = 8.5;             // hinge line, just clear of the top nuts
leg_open = 55;           // the heel stops the leg here: the remote leans back about 30 degrees
// Hinge pins are M2.5 countersunk screws into nuts. Pin A (x 25) enters through the left side wall;
// pin B (x 16) sits between two ears. No metal beyond x = 60: the antenna is at the top right.
ear_half = 3.6;          // ear half-width across the hinge line
pin_a_l = 25;
ear_a = [17.6, 22.8];    // the nut's outer face is where the screw ends
ear_b = [44, 48.5, 55.5, 60];
leg_body_y = 5.1;        // leg plate starts this far below the hinge line, to swing past the ears
leg_hubs = [[0.5, 17.2], [48.9, 55.1], [60.4, 96.5]];
leg_heels = [[0.5, 9.7], [48.9, 55.1], [66.5, 96.5]];  // gaps leave the top nuts reachable
// Magnets: 10 x 3 mm neodymium discs, epoxied into pockets open to the leg's inner face. The skin
// takes the pull. None near the FireBeetle's antenna at the top right.
mag_d = 10.3;            // 10.0 + clearance
mag_skin = 0.6;          // plastic between a magnet and the shelf
mag_pos = [[12, 22], [32, 22], [52, 22], [12, 57], [48.5, 57], [85, 57]];
grip_w = 24;             // gap in the bottom rim to catch the leg with a fingernail

$fn = 48;
disp_z0 = front_t;                       // display front glass
disp_z1 = front_t + disp[2];             // display back
cover_z = disp_screw_l + cover_tip_gap;  // front of the battery cover
shell_h = cover_z + cover_t + cover_batt_gap + batt[2];
outer = [inner_l + 2 * wall, inner_w + 2 * wall];
disp_x = (inner_l - disp[0]) / 2;
disp_y = (inner_w - disp[1]) / 2;
usb_z = shell_h - fb_standoff - 1.6 - 1.6;
post_top = front_t + glass_to_board;
leg_floor = shell_h + back_t;            // pocket floor
leg_z = leg_floor + leg_pocket_h / 2;    // hinge axis
leg_end = inner_w + wall - leg_border - leg_gap;
back_nut_z = back_screw_l - 1.8;         // cover nuts bear here, the screw ends 0.2 short of their far face
back_pad_z = back_nut_z - back_pad_web;  // front of the pads on the back

// Back cover boss footprint: a block from its wall to back_boss_d / 2 past the screw
module back_boss_2d(p, grow = 0) {
    top = p[1] < inner_w / 2;
    y0 = top ? -1 : p[1] - back_boss_d / 2;
    y1 = top ? p[1] + back_boss_d / 2 : inner_w + 1;
    offset(r = grow) offset(r = 1) offset(delta = -1) translate([p[0] - back_boss_w / 2, y0]) square([back_boss_w, y1 - y0]);
}

module rounded_slab(w, d, h, r) {
    translate([r, r, 0]) linear_extrude(h) offset(r) square([w - 2 * r, d - 2 * r]);
}

// Outer plate or ring blank from z = 0 to h, with the seam chamfer at the bottom and/or top
module outer_slab(h, bottom, top) {
    g = seam_groove;
    module at(z, inset) translate([inset - wall, inset - wall, z])
        rounded_slab(outer[0] - 2 * inset, outer[1] - 2 * inset, 0.01, corner_r - inset);
    hull() {
        at(0, bottom ? g : 0);
        at(bottom ? g : 0, 0);
        at(h - 0.01 - (top ? g : 0), 0);
        at(h - 0.01, top ? g : 0);
    }
}

// Everything the plates put inside the ring stays seam_gap clear of its walls
module inside_ring(h) {
    translate([seam_gap, seam_gap, 0]) rounded_slab(inner_l - 2 * seam_gap, inner_w - 2 * seam_gap, h, corner_r - wall - seam_gap);
}

module lip() {
    difference() {
        inside_ring(lip_h);
        translate([lip_in, lip_in, -1]) rounded_slab(inner_l - 2 * lip_in, inner_w - 2 * lip_in, lip_h + 2, corner_r - wall - lip_in);
    }
}

module face() {
    difference() {
        union() {
            outer_slab(front_t, false, true);
            difference() {
                translate([0, 0, front_t - 0.01]) lip();
                for (p = back_boss_pos) translate([0, 0, front_t]) linear_extrude(10) back_boss_2d(p, seam_gap + 0.45);
            }
            // rails that centre the display across the width and stiffen the face, notched for the
            // ring's bosses
            difference() {
                for (y = [disp_y - disp_fit - 1.5, disp_y + disp[1] + disp_fit])
                    translate([10, y, front_t - 0.01]) cube([inner_l - 20, 1.5, disp[2] + 0.01]);
                for (p = back_boss_pos) translate([p[0] - back_boss_w / 2 - seam_gap, p[1] - 5, front_t])
                    cube([back_boss_w + 2 * seam_gap, 10, 20]);
            }
            intersection() {
                inside_ring(20);
                union() {
                    // display posts: from the bezel to the board, at the display's own holes
                    for (h = disp_holes) translate([disp_x + h[0], disp_y + h[1], 0]) {
                        cylinder(d1 = post_d, d2 = post_top_d, h = post_top);
                    }
                }
            }
        }
        // display window with a chamfer toward the viewer
        let(cx = inner_l / 2 + window_dx, cy = inner_w / 2 + window_dy,
            w = active[0] + 2 * window_margin, d = active[1] + 2 * window_margin)
            hull() {
                translate([cx, cy, front_t / 2]) cube([w, d, front_t + 0.02], center = true);
                translate([cx, cy, -0.01]) linear_extrude(0.01)
                    square([w + 2 * window_chamfer, d + 2 * window_chamfer], center = true);
            }
        // display and cover screws, flush in the face
        for (h = disp_holes) translate([disp_x + h[0], disp_y + h[1], -0.01]) {
            cylinder(d = m2_clear, h = post_top + 1);
            cylinder(d1 = m2_csk_d, d2 = m2_clear, h = (m2_csk_d - m2_clear) / 2);
        }
        for (p = back_boss_pos) translate([p[0], p[1], -0.01]) {
            cylinder(d = m25_clear, h = 20);
            cylinder(d1 = csk_d, d2 = m25_clear, h = (csk_d - m25_clear) / 2);
        }
    }
}

module ring() {
    difference() {
        union() {
            difference() {
                translate([0, 0, front_t]) outer_slab(shell_h - front_t, true, true);
                translate([0, 0, front_t - 1]) rounded_slab(inner_l, inner_w, shell_h, corner_r - wall);
            }
            // bosses, from the face to the back's pads
            intersection() {
                translate([0, 0, front_t]) linear_extrude(back_pad_z - back_pad_gap - front_t)
                    for (p = back_boss_pos) back_boss_2d(p);
                translate([-1, -1, 0]) cube([inner_l + 2, inner_w + 2, 100]);
            }
        }
        for (p = back_boss_pos) translate([p[0], p[1], 0.5]) cylinder(d = m25_clear, h = shell_h + 1);
        // relief in the corner beside the outer FireBeetle standoff, which otherwise sits 0.05 mm from
        // the wall; deep enough for the board's corner and the screw head
        translate([fb_x + fb_holes[1][0], fb_y + fb_holes[1][1], shell_h - fb_standoff - 4])
            cylinder(d = fb_standoff_d + 2, h = fb_standoff + 5);
        // USB-C through the bottom wall
        translate([fb_x + fb[0] / 2, inner_w - 1, usb_z]) rotate([-90, 0, 0])
            linear_extrude(wall + 2) offset(1.5) square([usb_cut[0] - 3, usb_cut[1] - 3], center = true);
    }
}

// Extrude a (y, z) profile along x, with the hinge axis at the origin of the profile
module along_hinge(x0, x1) {
    translate([x0, leg_y, leg_z]) rotate([90, 0, 90]) linear_extrude(x1 - x0) children();
}

module leg_pocket() {
    y0 = leg_border - wall;
    translate([0, y0, leg_floor]) rounded_slab(inner_l, inner_w + 2 * (wall - leg_border), leg_pocket_h + 1, corner_r - leg_border);
    translate([inner_l / 2 - grip_w / 2, inner_w, leg_floor]) cube([grip_w, 10, leg_pocket_h + 1]);
}

module hinge_ears() {
    for (e = [ear_a, [ear_b[0], ear_b[1]], [ear_b[2], ear_b[3]]])
        along_hinge(e[0], e[1]) translate([-ear_half, -leg_pocket_h / 2 - 0.01]) square([2 * ear_half, leg_pocket_h + 0.01]);
}

module hinge_cuts() {
    csk_h = (csk_d - m25_clear) / 2;
    // pin holes
    along_hinge(-wall - 1, ear_a[1] + 1) circle(d = m25_clear);
    along_hinge(ear_b[0] - 1, ear_b[3] + 1) circle(d = m25_clear);
    // countersinks: in the left side wall and in the first ear of pin B
    for (x = [-wall, ear_b[0]]) translate([x - 0.01, leg_y, leg_z]) rotate([0, 90, 0]) cylinder(d1 = csk_d, d2 = m25_clear, h = csk_h);
    // nut pockets at the pins' ends, open to the outside of the back
    for (x = [ear_a[1], ear_b[3]]) along_hinge(x - m25_nut_h, x + 0.01) {
        rotate(30) circle(d = m25_nut_af / cos(30), $fn = 6);
        translate([-m25_nut_af / 2, 0]) square([m25_nut_af, 10]);
    }
}

// Folded into the back; leg_at() swings it open
module leg() {
    t = leg_in;
    stop = leg_pocket_h / 2 - 0.1;       // the heel's bevel meets the floor at leg_open
    difference() {
        union() {
            translate([0, 0, leg_z - t]) intersection() {
                translate([leg_gap, leg_y + leg_body_y, 0]) cube([inner_l - 2 * leg_gap, leg_end - leg_y - leg_body_y, leg_t]);
                translate([leg_gap, 0, 0]) rounded_slab(inner_l - 2 * leg_gap, leg_end, leg_t, corner_r - leg_border - leg_gap);
            }
            for (h = leg_hubs) along_hinge(h[0], h[1]) {
                circle(r = t);
                translate([0, -t]) square([leg_body_y + 0.01, leg_t]);
            }
            for (h = leg_heels) along_hinge(h[0], h[1]) hull() {
                circle(r = t);
                polygon([[-stop * sin(leg_open), -stop * cos(leg_open)],
                         [-(stop + leg_out * cos(leg_open)) / sin(leg_open), leg_out], [0, leg_out]]);
            }
        }
        along_hinge(-1, leg_hubs[1][1] + 1) circle(d = m25_clear);
        for (p = mag_pos) translate([p[0], p[1], leg_z - t - 1]) cylinder(d = mag_d, h = leg_t - mag_skin + 1);
        // fingernail undercut at the foot, facing the gap in the rim
        translate([inner_l / 2 - grip_w / 2, leg_end, leg_z - t]) rotate([45, 0, 0]) translate([0, -2, -2]) cube([grip_w, 4, 4]);
    }
}

module leg_at(angle) {
    translate([0, leg_y, leg_z]) rotate([angle, 0, 0]) translate([0, -leg_y, -leg_z]) leg();
}

module cover_tab_2d(p) {
    y0 = p[1] < inner_w / 2 ? seam_gap : inner_w - 5.8;
    translate([p[0] - cover_tab[0] / 2, y0]) square([cover_tab[0], 5.8 - seam_gap]);
}

// Over the battery: a plate, a wall at the left end, and side walls between the ring's bosses that
// carry the screw tabs. The right end is open for the battery's lead.
module battery_cover() {
    z1 = shell_h - cover_pad_h;          // all of it stops above the cradle rim
    x0 = seam_gap;
    x1 = batt_x + batt[0] + 0.3;
    sx = [back_boss_pos[0][0] + back_boss_w / 2 + seam_gap + 0.2, back_boss_pos[2][0] - back_boss_w / 2 - seam_gap - 0.2];
    difference() {
        union() {
            translate([x0, 6.2, cover_z]) cube([x1 - x0, inner_w - 12.4, cover_t]);
            translate([x0, 6.2, cover_z]) cube([1, inner_w - 12.4, z1 - cover_z]);
            for (y = [4.6, inner_w - 5.8]) {
                translate([sx[0], y, cover_z]) cube([sx[1] - sx[0], 1.2, z1 - cover_z]);
                translate([sx[0], y == 4.6 ? 4.6 : inner_w - 6.3, cover_z]) cube([sx[1] - sx[0], 1.7, cover_t]);
            }
            for (p = cover_pos) translate([0, 0, z1 - cover_tab[1]]) linear_extrude(cover_tab[1]) cover_tab_2d(p);
        }
        for (p = cover_pos) translate([p[0], p[1], z1 - cover_tab[1]]) {
            translate([0, 0, -20]) cylinder(d = csk_d, h = 20);
            translate([0, 0, -0.01]) cylinder(d1 = csk_d, d2 = m25_clear, h = (csk_d - m25_clear) / 2);
            cylinder(d = m25_clear, h = 20);
        }
    }
}

module back() {
    // modelled in place: plate at the back, features pointing toward the front (-z)
    difference() {
        union() {
            difference() {
                translate([0, 0, shell_h]) outer_slab(back_t + leg_pocket_h, true, true);
                leg_pocket();
            }
            hinge_ears();
            // locating lip just inside the ring
            difference() {
                translate([0, 0, shell_h - lip_h + 0.01]) lip();
            }
            intersection() {
                inside_ring(60);
                for (p = back_boss_pos) translate([0, 0, back_pad_z]) linear_extrude(shell_h - back_pad_z + 0.01) back_boss_2d(p);
            }
            // pads under the battery cover's tabs
            intersection() {
                inside_ring(60);
                for (p = cover_pos) translate([0, 0, shell_h - cover_pad_h]) linear_extrude(cover_pad_h + 0.01) cover_tab_2d(p);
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
            }
        }
        for (p = back_boss_pos) translate([p[0], p[1], 0]) {
            cylinder(d = m25_clear, h = 60);
            translate([0, 0, back_nut_z]) cylinder(d = m25_nut_af / cos(30), h = leg_floor - back_nut_z + 0.5, $fn = 6);
        }
        for (p = cover_pos) translate([p[0], p[1], 0]) {
            cylinder(d = m25_clear, h = 60);
            translate([0, 0, leg_floor - cover_nut_depth]) cylinder(d = m25_nut_af / cos(30), h = cover_nut_depth + 0.5, $fn = 6);
        }
        // FireBeetle: M2 x 6 from the board's side through the standoff, into an M2 nut set flush
        // into the pocket's floor
        for (h = fb_holes) translate([fb_x + h[0], fb_y + h[1], 0]) {
            translate([0, 0, shell_h - fb_standoff - 1]) cylinder(d = m2_clear, h = fb_standoff + back_t + 2);
            translate([0, 0, shell_h + back_t - m2_nut_h]) rotate([0, 0, 30]) cylinder(d = m2_nut_af / cos(30), h = m2_nut_h + 1, $fn = 6);
        }
        hinge_cuts();
    }
}

if (part == "face") face();
else if (part == "ring") translate([0, 0, -front_t]) ring();
else if (part == "leg") translate([0, 0, -leg_z + leg_in]) leg();
else if (part == "battery_cover") translate([0, 0, -cover_z]) battery_cover();
else if (part == "standing") { face(); ring(); back(); battery_cover(); leg_at(leg_open); }
else if (part == "back") translate([0, 0, shell_h + back_t + leg_pocket_h]) rotate([180, 0, 0]) back();
else {
    color("#d8d4c8") face();
    color("#8fa3ad") translate([0, 0, 15]) ring();
    color("#9a86b8") translate([0, 0, 22]) battery_cover();
    color("#bfb8a6") translate([0, 0, 40]) back();
    color("#c98f5a") translate([0, 0, 60]) leg();
}
