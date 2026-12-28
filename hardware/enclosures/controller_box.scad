// Kiln controller enclosure: low-voltage parts only (FireBeetle 2 ESP32-E and the power
// parts on two 50 x 70 mm perfboards, an HW-125 microSD reader and up to three CT1780 thermocouple boards). Relays, heat
// sinks, the 5 V supply and the 2-pole breaker live in a separate metal box: never put mains parts in this printed box.
//
// Three layers: "back" carries every part and all the wiring, "walls" is a plain ring that lifts off
// over it, "front" is a flat plate. Four screws from the front hold them together. Taking them out
// also uncovers the FireBeetle's own USB-C, which has no opening to the outside.
//
// Units: mm. Seen from the front: x to the right, y up, z toward you. Inner origin = bottom left
// inner corner, on the back's floor. The FireBeetle's antenna points up (+y).
//
// Render one part:  openscad -D 'part="back"' -o back.stl controller_box.scad

part = "assembly"; // "front", "walls", "back" or "assembly"

/* [Box] */
inner_w = 153;
inner_d = 124;
inner_h = 30;          // the CT1780's screw terminal is the tallest part: 17.5 mm above its board, measured
wall = 2.5;
floor_t = 3;
front_t = 3;
corner_r = 5;

/* [Seams] locating lips on the back and front, inside the walls */
fit = 0.8;             // clearance between lip and wall, each side; 0.3 was very tight on a print
lip_h = 3;
lip_t = 1.6;

/* [Screws] M2.5 countersunk (90 degree) and M2.5 nuts from the kit */
m25_clear = 2.8;
csk_d = 5.3;           // head 5.0 (measured) + clearance
nut_af = 5.4;          // nut 5.0 across flats + clearance
part_nut_depth = 3.4;  // pockets for the boards' nuts, from behind; M2.5 x 10 with a washer
m2_clear = 2.4;        // perfboards and microSD reader: M2 x 10
m2_nut_af = 4.3;       // M2 nut 4.0 across flats + clearance
m2_nut_depth = 2.4;    // pockets from behind
m2_standoff_d = 5.5;
post_d = 9;            // case posts, part of the back
post_inset = 5;
post_gap = 0.2;        // posts end this far below the front, so the screws clamp the walls
case_nut_z = 10.7;     // top of the case nut above the floor: a 25 mm screw ends 2.7 below it

/* [Perfboards] two, each 70 wide x 50 tall here: FireBeetle on the left one, antenna up; power on the right one */
board = [70.12, 50];   // measured
boards = [[5, 64], [78, 64]];
board_hole_inset = 1.5; // corner hole centres from the board's edges, measured; M2 holes
standoff_h = 5;
standoff_d = 7;         // CT1780 boards, M2.5

/* [HW-125 microSD] bottom left on four standoffs, card slot at the bottom wall, M2 x 10 screws; measured */
sd_board = [23.6, 42.2];
sd_holes_pitch = [20, 37.5]; // hole centres, assumed centred on the board
sd_x = 25;                // centre of the reader and its card slot
sd_y = 1.1;               // gap between the reader and the bottom wall
sd_h = 5;                 // standoffs: underside of the reader above the floor
sd_z = sd_h + 1.52 + 1.75 / 2; // centre of the card socket: board 1.52 mm thick, socket 1.75 mm tall
sd_cut = [16, 5];

/* [CT1780 boards] 22 x 44 mm, screw terminals toward the bottom wall, Gravity socket at the top */
tc = [22, 44];
tc_x = [53, 78, 103];   // centres
tc_y = 17;              // terminal end; room below it for the cables to bend
tc_hole_y = 19;         // holes from the terminal end, measured
tc_hole_pitch = 16;     // spacing of the two holes, measured

/* [Cables] mouse holes in the bottom wall's back edge, each with a zip tie through the floor */
cable_w = 6;
cable_h = 6.5;
pwr_cable = 7;              // width and height of the 5 V cable's hole: two 18 AWG wires, sheathed or not
pwr_x = 120;                // 5 V cable from the metal box, below J4
ssr_x = 135;                // SSR control cable, below J1
tie_w = 1.8;
tie_l = 4;

/* [Mounting ears] on the back, spaced at least 20 mm off any metal (antenna) */
ear_y = [10, inner_d - 10];
ear_len = 13;
ear_w = 12;
ear_hole = 4.5;

/* [Side mounting] on the metal box's right side, 20 mm spacers, top end sticking up past the steel */
mount = "ears";             // "ears", or "side": no ears, four M4 countersunk bolts through the back, heads under the boards
side_holes = [for (x = [26.5, 126.5], y = [30, 80]) [x, y]];
m4_clear = 4.4;
m4_csk_d = 8.6;             // assumed: M4 countersunk heads are about 8 mm across

$fn = 48;
e = 0.01;

post_pos = [for (x = [post_inset, inner_w - post_inset], y = [post_inset, inner_d - post_inset]) [x, y]];
board_holes = [for (b = boards, x = [0, 1], y = [0, 1])
    [b[0] + (x == 0 ? board_hole_inset : board[0] - board_hole_inset), b[1] + (y == 0 ? board_hole_inset : board[1] - board_hole_inset)]];
tc_holes = [for (x = tc_x, s = [-1, 1]) [x + s * tc_hole_pitch / 2, tc_y + tc_hole_y]];
sd_holes = [for (x = [-1, 1], y = [-1, 1]) [sd_x + x * sd_holes_pitch[0] / 2, sd_y + sd_board[1] / 2 + y * sd_holes_pitch[1] / 2]];

// rectangle grown by g beyond the inner walls, corners following the outside
module outline(g) { offset(max(corner_r - wall + g, 0.5)) offset(-max(corner_r - wall + g, 0.5)) translate([-g, -g]) square([inner_w + 2 * g, inner_d + 2 * g]); }

module lip() { difference() { outline(-fit); outline(-fit - lip_t); } }

module mouse_hole(h, w = cable_w) { // 2D, centred, open at the bottom
    translate([-w / 2, -1]) square([w, h - w / 2 + 1]);
    translate([0, h - w / 2]) circle(d = w);
}

module hex(af, h) { cylinder(d = af / cos(30), h = h, $fn = 6); }

// 90 degree countersink whose rim is at z = 0, opening toward +z
module countersink() {
    translate([0, 0, -(csk_d - m25_clear) / 2]) cylinder(d1 = m25_clear, d2 = csk_d, h = (csk_d - m25_clear) / 2 + e);
    cylinder(d = csk_d, h = 1);
}

module cable_cuts(extra = 0) {
    translate([ssr_x, 5, 0]) rotate([90, 0, 0]) linear_extrude(20) offset(extra) mouse_hole(cable_h);
    translate([pwr_x, 5, 0]) rotate([90, 0, 0]) linear_extrude(20) offset(extra) mouse_hole(pwr_cable, pwr_cable);
    for (x = tc_x) translate([x, 5, 0]) rotate([90, 0, 0]) linear_extrude(20) offset(extra) mouse_hole(cable_h);
}

// slots for a zip tie around something d wide, with a channel behind so the tie sits flush
module tie(d) {
    for (s = [-1, 1]) translate([s * (d / 2 + tie_w / 2) - tie_w / 2, -tie_l / 2, -floor_t - 1]) cube([tie_w, tie_l, floor_t + 2]);
    translate([-d / 2 - tie_w, -tie_l / 2, -floor_t - 1]) cube([d + 2 * tie_w, tie_l, 1 + 1.5]);
}

module ear(side) { // side 0 = left, 1 = right
    x = side == 0 ? -wall - ear_len : inner_w + wall;
    difference() {
        translate([side == 0 ? x : x - 6, -ear_w / 2, -floor_t]) cube([ear_len + 6, ear_w, floor_t]);
        translate([x + ear_len / 2 + (side == 0 ? -1 : 1), 0, -floor_t - 1]) cylinder(d = ear_hole, h = floor_t + 2);
    }
}

module back(mount = mount) {
    difference() {
        union() {
            translate([0, 0, -floor_t]) linear_extrude(floor_t) outline(wall);
            difference() {
                translate([0, 0, -e]) linear_extrude(lip_h + e) lip();
                cable_cuts(0.5);
            }
            for (p = post_pos) translate([p[0], p[1], -e]) cylinder(d = post_d, h = inner_h - post_gap + e);
            for (p = tc_holes) translate([p[0], p[1], -e]) cylinder(d = standoff_d, h = standoff_h + e);
            for (p = board_holes) translate([p[0], p[1], -e]) cylinder(d = m2_standoff_d, h = standoff_h + e);
            for (p = sd_holes) translate([p[0], p[1], -e]) cylinder(d = m2_standoff_d, h = sd_h + e);
            if (mount == "ears") for (y = ear_y, s = [0, 1]) translate([0, y, 0]) ear(s);
        }
        // case screws from the front, nuts drawn up into deep hex pockets from behind
        for (p = post_pos) translate([p[0], p[1], 0]) {
            translate([0, 0, -floor_t - 1]) cylinder(d = m25_clear, h = inner_h + floor_t + 2);
            translate([0, 0, -floor_t - 1]) hex(nut_af, floor_t + case_nut_z + 1);
        }
        // board screws from the front, nuts pressed in from behind
        for (p = tc_holes) translate([p[0], p[1], -floor_t - 1]) {
            cylinder(d = m25_clear, h = floor_t + standoff_h + 2);
            hex(nut_af, part_nut_depth + 1);
        }
        for (p = concat(board_holes, sd_holes)) translate([p[0], p[1], -floor_t - 1]) {
            cylinder(d = m2_clear, h = floor_t + max(standoff_h, sd_h) + 2);
            hex(m2_nut_af, m2_nut_depth + 1);
        }
        if (mount == "side") for (p = side_holes) translate([p[0], p[1], 0]) {
            translate([0, 0, -floor_t - 1]) cylinder(d = m4_clear, h = floor_t + 2);
            translate([0, 0, -(m4_csk_d - m4_clear) / 2]) cylinder(d1 = m4_clear, d2 = m4_csk_d, h = (m4_csk_d - m4_clear) / 2 + e);
        }
        // zip ties: 5 V cable, SSR cable, thermocouple cables
        translate([pwr_x, 20, 0]) tie(6);
        translate([ssr_x, 20, 0]) tie(5);
        for (x = tc_x) translate([x, 8, 0]) tie(5);
    }
}

module walls() {
    difference() {
        linear_extrude(inner_h, convexity = 4) difference() { outline(wall); outline(0); }
        cable_cuts();
        // microSD slot, with a scoop for a fingertip
        translate([sd_x - sd_cut[0] / 2, -wall - 1, sd_z - sd_cut[1] / 2]) cube([sd_cut[0], wall + 2, sd_cut[1]]);
        translate([sd_x, -wall - 7.2, sd_z]) sphere(d = 18);
    }
}

module front() { // in place: its underside at z = inner_h
    difference() {
        union() {
            translate([0, 0, inner_h]) linear_extrude(front_t) outline(wall);
            difference() {
                translate([0, 0, inner_h - lip_h]) linear_extrude(lip_h + e) lip();
                for (p = post_pos) translate([p[0], p[1], inner_h - lip_h - 1]) cylinder(d = post_d + 2 * fit, h = lip_h + 1);
            }
        }
        for (p = post_pos) translate([p[0], p[1], 0]) {
            cylinder(d = m25_clear, h = inner_h + front_t + 1);
            translate([0, 0, inner_h + front_t]) countersink();
        }
    }
}

if (part == "front") translate([0, 0, inner_h + front_t]) rotate([180, 0, 0]) front();
else if (part == "walls") walls();
else if (part == "back") translate([0, 0, floor_t]) back();
else if (part == "assembly") {
    color("#cbbf9f") back();
    color("#7f97a3") translate([0, 0, 20]) walls();
    color("#e4dfd0") translate([0, 0, 40]) front();
}
