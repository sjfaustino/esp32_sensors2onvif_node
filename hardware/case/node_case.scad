// A printable case for a sensors2onvif node: a base holding the board and a single-18650 holder, and a lid that
// carries an HC-SR501's dome through a round window, screwed down with four M3 screws. The base hangs on two screws
// in the wall, by keyhole slots. Every size is a parameter below; the defaults fit an ESP32-C6 DevKitC-1, a
// single-18650 holder and an HC-SR501. Print both parts flat side down, in PETG for a warm or sunny place.
//
//   openscad -o base.stl -D 'part="base"' node_case.scad
//   openscad -o lid.stl  -D 'part="lid"'  node_case.scad
//
// Keep the board's antenna end against the short wall marked by the notch, away from the wall it hangs on, and nothing
// metal in front of it: see docs/hardware.md, "The case and where it goes". A radar sensor goes outside the case,
// 10 cm or more from the antenna; this case is for an infrared one.

part = "both";  // "base", "lid", or "both" side by side, to look at

// ---- what goes in ----
board_l = 52;     // the board, along the case
board_w = 26;
board_h = 10;     // with its headers and parts
cell_l = 78;      // the 18650 holder
cell_w = 21;
cell_h = 19;
pir_hole = 23.5;  // the HC-SR501's dome, through the lid
pir_screws = 28.2;  // its two mounting holes, apart along the case
pir_depth = 14;   // how far its board and parts hang below the lid

// ---- the case ----
wall = 2;
floor_t = 2;
lid_t = 2.5;
corner = 8;       // the room each corner screw post takes
gap = 2;          // around everything inside
screw_post = 7;   // the posts the lid is screwed to
screw_tap = 2.6;  // an M3 self-tapping screw's hole in a post
screw_free = 3.4; // and its hole through the lid
drain = true;     // a small hole at the low end, against condensation outdoors

inner_l = max(cell_l, board_l) + 2 * corner;
inner_w = cell_w + board_w + 3 * gap;
inner_h = max(cell_h, board_h) + pir_depth + gap;  // the sensor clears whatever is below it, so the lid fits either way round
outer_l = inner_l + 2 * wall;
outer_w = inner_w + 2 * wall;
outer_h = inner_h + floor_t;

$fn = 48;

module rounded_box(l, w, h, r = 3) {
  hull()
    for (x = [r, l - r], y = [r, w - r])
      translate([x, y, 0]) cylinder(r = r, h = h);
}

// Where the lid's four screws go, and the base's posts: in the corners, clear of the holder and the board.
function screw_spots() = [for (x = [wall + screw_post / 2 + 0.5, outer_l - wall - screw_post / 2 - 0.5],
                                y = [wall + screw_post / 2 + 0.5, outer_w - wall - screw_post / 2 - 0.5]) [x, y]];

// A keyhole for hanging: a head goes in at the round end and slides to the narrow one.
module keyhole() {
  hull() { cylinder(d = 4.5, h = floor_t + 1); translate([6, 0, 0]) cylinder(d = 4.5, h = floor_t + 1); }
  cylinder(d = 8.5, h = floor_t + 1);
}

module base() {
  difference() {
    rounded_box(outer_l, outer_w, outer_h);
    translate([wall, wall, floor_t]) rounded_box(inner_l, inner_w, inner_h + 1, 1.5);
    // Hung on the wall by these, 60 mm apart along the case.
    for (x = [outer_l / 2 - 30, outer_l / 2 + 30]) translate([x - 3, outer_w / 2, -0.5]) keyhole();
    if (drain) translate([wall + 2, outer_w / 2, -0.5]) cylinder(d = 2, h = floor_t + 1);
    // A notch on the rim marks the antenna's end.
    translate([outer_l - 1, outer_w / 2, outer_h - 1]) cube([3, 6, 3], center = true);
    // The USB lead, at the board's other end, for the first flash or a powered node.
    translate([-0.5, wall + gap + cell_w + gap + board_w / 2 - 6, floor_t + 2]) cube([wall + 1, 12, 7]);
  }
  // The posts the lid is screwed to.
  for (p = screw_spots())
    translate([p[0], p[1], 0]) difference() {
      cylinder(d = screw_post, h = outer_h);
      translate([0, 0, floor_t]) cylinder(d = screw_tap, h = outer_h);
    }
  // Low rails that keep the holder and the board where they belong; each is held with a pad of foam tape.
  translate([wall + (inner_l - cell_l) / 2, wall + gap - 1, floor_t]) cube([cell_l, 1, 4]);
  translate([wall + (inner_l - cell_l) / 2, wall + gap + cell_w, floor_t]) cube([cell_l, 1, 4]);
  translate([wall + (inner_l - board_l) / 2, wall + 2 * gap + cell_w + board_w, floor_t]) cube([board_l, 1, 3]);
}

module lid() {
  difference() {
    union() {
      rounded_box(outer_l, outer_w, lid_t);
      // A lip inside the walls, so the lid sits square; cut away around the corner posts, which it would sit on.
      difference() {
        translate([wall + 0.3, wall + 0.3, lid_t]) difference() {
          rounded_box(inner_l - 0.6, inner_w - 0.6, 2, 1.2);
          translate([1.2, 1.2, -0.5]) rounded_box(inner_l - 3, inner_w - 3, 3, 1);
        }
        for (p = screw_spots()) translate([p[0], p[1], lid_t - 0.5]) cylinder(d = screw_post + 1, h = 3);
      }
    }
    translate([outer_l / 2, outer_w / 2, -0.5]) cylinder(d = pir_hole, h = lid_t + 1);  // centred: the lid fits either way round
    for (p = screw_spots()) {
      translate([p[0], p[1], -0.5]) cylinder(d = screw_free, h = lid_t + 1);
      translate([p[0], p[1], -0.01]) cylinder(d1 = 6.5, d2 = screw_free, h = 1.6);  // countersunk, flush
    }
  }
  // Two posts the sensor's board is screwed to, with M2 screws, its dome through the window.
  for (x = [outer_l / 2 - pir_screws / 2, outer_l / 2 + pir_screws / 2])
    translate([x, outer_w / 2, lid_t]) difference() {
      cylinder(d = 5, h = 3);
      cylinder(d = 1.8, h = 4);
    }
}

if (part == "base") base();
else if (part == "lid") lid();
else if (part == "both") {
  base();
  translate([0, outer_w + 10, 0]) lid();
}
