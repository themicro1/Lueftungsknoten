// Lüfterknoten – Gehäuse v2 (Unterteil + Rastdeckel)
// Platine 100 x 100 mm, 4x M3-Befestigung (H1–H4)
// - Deckel mit abgerundeter Oberseite, wird aufgerastet (4 Rastzungen)
// - Kabelöffnungen als dünne Ausbrechfelder vorgesehen (geschlossen gedruckt)
// - 2 Senkbohrungen im Boden zur Wandbefestigung
// Maße in mm, alle Parameter oben anpassbar.

part = "beide";          // "unterteil", "deckel", "beide" (Vorschau)

// ---------------- Platine ----------------
pcb      = [100, 100];
pcb_t    = 1.6;
pcb_holes = [[7.44, 20.97], [8.53, 91.17], [77.46, 7.66], [88.89, 91.35]];

// ---------------- Gehäuse ----------------
gap        = 1.5;    // Luft Platine <-> Innenwand
wall       = 2.5;
floor_t    = 3.0;
standoff_h = 6.0;
standoff_d = 7.0;
pcb_screw_pilot = 2.6;   // M3 selbstschneidend
above      = 32.0;   // Luft über Platinenoberseite bis Deckelinnenseite
corner_r   = 7.0;    // Eckradius senkrechte Kanten

// Deckel
lid_h      = 9.0;    // Gesamthöhe Deckelschale
lid_top    = 2.5;    // Deckenstärke
lid_round  = 6.0;    // Rundung der oberen Kante (< corner_r, <= lid_h)
fit        = 0.3;    // Spiel Deckel <-> Wand
lip_t      = 1.6;    // Stärke Zentrierrand / Rastzungen
lip_h      = 9.0;    // Rand ragt so weit ins Unterteil
snap_w     = 14;     // Breite Rastzunge
snap_slit  = 1.0;    // Schlitz neben den Zungen
hook_h     = 2.4;    // Höhe Rastnase
hook_d     = 0.8;    // Überstand Rastnase
pocket_d   = 1.1;    // Tiefe Rastmulde in der Wand

// Ausbrechfelder für Kabel
knock_web  = 0.6;    // Reststärke (mit Cutter/Bohrer öffnen)

// Wandbefestigung
wall_screw_d   = 4.5;
wall_screw_csk = 8.5;
wall_screws    = [[20, 50], [80, 50]];   // relativ zur Platinenecke

// ---------------- abgeleitet ----------------
inner  = [pcb[0] + 2*gap, pcb[1] + 2*gap];
outer  = [inner[0] + 2*wall, inner[1] + 2*wall];
off    = wall + gap;
pcb_z  = floor_t + standoff_h;
wall_h = pcb_z + pcb_t + above - (lid_h - lid_top);   // Höhe Unterteil
open_z = pcb_z + pcb_t + 2;                           // Unterkante Kabelöffnung

// [Wand, Start, Ende, Höhe]  Wand: "L","R","U"(y=0),"O"(y=max); Start/Ende in Gehäusekoordinaten
openings = [
  ["L", 31, 64, 11],   // J1A/J1B  Busleitung
  ["L", 69, 90,  6],   // J4/J5    NTC
  ["O", 18, 42,  6],   // J6/J7    NTC
  ["R", 26, 68,  7],   // J2/J3    Lüfter + SPS30 (J8)
  ["U", 14, 31,  6],   // J12      I²C-Sensor
  ["U", 86, 103, 6],   // J11      I²C-Sensor
];

$fn = 64;

// abgerundeter Grundriss als 2D
module footprint(sz, r) {
  hull() for (x = [r, sz[0]-r], y = [r, sz[1]-r]) translate([x, y]) circle(r = r);
}

// Körper mit abgerundeter Oberkante
module rounded_top(sz, r, f, h) {
  hull() for (x = [r, sz[0]-r], y = [r, sz[1]-r]) translate([x, y, 0]) {
    cylinder(r = r, h = h - f);
    translate([0, 0, h - f]) rotate_extrude() translate([r - f, 0]) intersection() { circle(r = f); translate([0, -f]) square([f, 2*f]); }
  }
}

// Rastzungen-Positionen: Mitte jeder Seite  [x, y, Richtung]
snaps = [
  [outer[0]/2, wall, "U"], [outer[0]/2, outer[1]-wall, "O"],
  [wall, outer[1]/2, "L"], [outer[0]-wall, outer[1]/2, "R"]
];

module opening_cut(o) {
  w = o[0]; a = o[1]; b = o[2]; h = o[3];
  d = wall - knock_web;
  // Tasche von außen, innen bleibt eine dünne Haut stehen
  if (w == "L") translate([-1, a, open_z])                 cube([d + 1, b - a, h]);
  if (w == "R") translate([outer[0] - d, a, open_z])       cube([d + 1, b - a, h]);
  if (w == "U") translate([a, -1, open_z])                 cube([b - a, d + 1, h]);
  if (w == "O") translate([a, outer[1] - d, open_z])       cube([b - a, d + 1, h]);
}

module snap_pocket(s) {
  z0 = wall_h - lip_h - 0.3;
  hh = hook_h + 0.8;
  ww = snap_w + 1;
  if (s[2] == "U") translate([s[0] - ww/2, wall - pocket_d, z0]) cube([ww, pocket_d + 0.01, hh]);
  if (s[2] == "O") translate([s[0] - ww/2, outer[1] - wall - 0.01, z0]) cube([ww, pocket_d, hh]);
  if (s[2] == "L") translate([wall - pocket_d, s[1] - ww/2, z0]) cube([pocket_d + 0.01, ww, hh]);
  if (s[2] == "R") translate([outer[0] - wall - 0.01, s[1] - ww/2, z0]) cube([pocket_d, ww, hh]);
}

// kleine Hebelkerbe an der Oberkante zum Öffnen
module pry_notch(s) {
  if (s[2] == "U") translate([s[0] - 5, -1, wall_h - 1.2]) cube([10, wall + 2, 2]);
  if (s[2] == "O") translate([s[0] - 5, outer[1] - wall - 1, wall_h - 1.2]) cube([10, wall + 2, 2]);
}

module unterteil() {
  difference() {
    union() {
      difference() {
        linear_extrude(wall_h) footprint(outer, corner_r);
        translate([wall, wall, floor_t]) linear_extrude(wall_h) footprint(inner, corner_r - wall);
      }
      for (p = pcb_holes) translate([off + p[0], off + p[1], 0]) cylinder(d = standoff_d, h = pcb_z);
    }
    for (p = pcb_holes) translate([off + p[0], off + p[1], floor_t]) cylinder(d = pcb_screw_pilot, h = 50);
    for (p = wall_screws) translate([off + p[0], off + p[1], 0]) {
      translate([0, 0, -1]) cylinder(d = wall_screw_d, h = floor_t + 2);
      translate([0, 0, floor_t - (wall_screw_csk - wall_screw_d)/2])
        cylinder(d1 = wall_screw_d, d2 = wall_screw_csk, h = (wall_screw_csk - wall_screw_d)/2 + 0.01);
    }
    for (o = openings) opening_cut(o);
    for (s = snaps) { snap_pocket(s); pry_notch(s); }
  }
}

// eine Rastzunge (inkl. Nase), lokal: Zunge in x-Richtung, Außenseite bei y=0
module snap_tongue() {
  translate([-snap_w/2, 0, -lip_h]) {
    cube([snap_w, lip_t, lip_h + lid_h - lid_top + 0.5]);   // Wurzel an der Deckelinnenseite
    // Nase: flache Rastfläche oben, Anlaufschräge unten
    hull() {
      translate([0, -hook_d, 0.8]) cube([snap_w, hook_d + 0.01, hook_h - 0.8]);
      translate([0, 0, 0]) cube([snap_w, 0.01, 0.01]);
    }
  }
}

module deckel() {
  // Schale mit runder Oberkante; z=0 = Auflage auf dem Unterteil
  difference() {
    rounded_top(outer, corner_r, lid_round, lid_h);
    translate([wall, wall, -0.01])
      rounded_top(inner, corner_r - wall, lid_round - wall, lid_h - lid_top);
  }
  // Zentrierrand mit Aussparungen für die Rastzungen
  difference() {
    translate([wall + fit, wall + fit, -lip_h])
      linear_extrude(lip_h + lid_h - lid_top + 0.5) difference() {
        footprint([inner[0] - 2*fit, inner[1] - 2*fit], corner_r - wall);
        translate([lip_t, lip_t]) footprint([inner[0] - 2*fit - 2*lip_t, inner[1] - 2*fit - 2*lip_t], corner_r - wall - lip_t);
      }
    for (s = snaps) {
      cw = snap_w + 2*snap_slit;
      if (s[2] == "U" || s[2] == "O") translate([s[0] - cw/2, s[1] - 5, -lip_h - 1]) cube([cw, 10, lip_h + lid_h]);
      if (s[2] == "L" || s[2] == "R") translate([s[0] - 5, s[1] - cw/2, -lip_h - 1]) cube([10, cw, lip_h + lid_h]);
    }
  }
  // Rastzungen
  translate([outer[0]/2, wall + fit, 0])                 snap_tongue();
  translate([outer[0]/2, outer[1] - wall - fit, 0])      rotate([0, 0, 180]) snap_tongue();
  translate([wall + fit, outer[1]/2, 0])                 rotate([0, 0, -90]) snap_tongue();
  translate([outer[0] - wall - fit, outer[1]/2, 0])      rotate([0, 0, 90]) snap_tongue();
}

module pcb_dummy() {
  color("green", 0.8) translate([off, off, pcb_z]) cube([pcb[0], pcb[1], pcb_t]);
}

if (part == "unterteil") unterteil();
if (part == "deckel")    translate([0, 0, lid_h]) mirror([0, 0, 1]) deckel();   // druckfertig: Oberseite aufs Bett
if (part == "beide") {
  unterteil();
  pcb_dummy();
  translate([0, 0, wall_h + 20]) deckel();
}
