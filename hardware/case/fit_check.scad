// Fit checks for node_case.scad: each renders what two things share, which must be nothing, for "Current top level
// object is empty": openscad -o out.stl -D 'check="lid_x"' fit_check.scad, and lid_y, contents_base, pir_contents, pir_base.
include <node_case.scad>
part = "none";
check = "lid_x";
pir_w = 32.3;
pir_d = 24.3;
e = 0.02;  // lifted clear of the faces it only rests on, so touching is not taken for colliding

// The lid turned over onto the base: end over end (about the case's width), or side over side (about its length).
module lid_on(way) {
  if (way == "x") translate([0, outer_w, outer_h + lid_t + e]) rotate([180, 0, 0]) lid();
  else translate([outer_l, 0, outer_h + lid_t + e]) rotate([0, 180, 0]) lid();
}
module cell() { translate([wall + (inner_l - cell_l) / 2 + e, wall + gap + e, floor_t + e]) cube([cell_l - 2 * e, cell_w - 2 * e, cell_h]); }
module board() { translate([wall + (inner_l - board_l) / 2 + e, wall + 2 * gap + cell_w + e, floor_t + e]) cube([board_l - 2 * e, board_w - 2 * e, board_h]); }
module pir() { translate([outer_l / 2 - pir_w / 2, outer_w / 2 - pir_d / 2, outer_h - pir_depth]) cube([pir_w, pir_d, pir_depth]); }
module contents() { cell(); board(); }

if (check == "lid_x") intersection() { base(); lid_on("x"); }
if (check == "lid_y") intersection() { base(); lid_on("y"); }
if (check == "contents_base") intersection() { base(); contents(); }
if (check == "pir_contents") intersection() { pir(); contents(); }
if (check == "pir_base") intersection() { pir(); base(); }
if (check == "view") { color("teal") base(); color("orange", 0.45) lid_on("x"); color("red") pir(); color("gray") cell(); color("blue") board(); }
