// Satoshi Pet case v2 — parametric OpenSCAD source
// Heltec WiFi Kit 32 V3 + 802540 LiPo (8 x 25 x 40 mm) + 12 mm buzzer + 6x6 tactile button
//
// Coordinates (assembled): x across the width, y along the length
// (y = 0 is the keyring/buzzer end, y = L is the USB-C end), z = 0 is the
// front face (screen side). Each part is rotated flat for printing on export.
//
// Render one part at a time:
//   openscad -D 'PART="front"'  -D 'STYLE="classic"' -o front.stl satoshipet_case.scad
//   PART: front | back | screen_test | fit_test | prg_test | battery_test | assembly
//   STYLE: classic | pebble
//   PRG_KEY: false | true   (openscad -D 'PRG_KEY=true' ...)
//   BTN_BACKSTOP: false | true  (back half: post that holds the wired button)
//   RIGHT_HANDED: false | true  (artwork turned 180 degrees: button on the right)

include <artwork.scad>

PART  = "assembly";
STYLE = "classic";
BTN_BACKSTOP = false;  // true: a post on the back half presses the wired button's
                       // switch against the front wall so it can't sink
// Right-handed: the same case held the other way round (button on the right,
// keyring end on the left). Nothing inside moves, so the board fits exactly as
// before; only the engraved artwork turns 180 degrees to read upright. The
// pet's firmware flips its screen to match.
RIGHT_HANDED = false;
PRG_KEY = true;    // true: a flexing key in the front wall presses the Heltec's own
                   // PRG button (no wired button, no button hole or socket)

/* ---------- main dimensions ---------- */
W      = 33;     // outer width  (same as v1)
L      = 70.2;   // outer length (same as v1)
R      = 3;      // corner radius (top view)
T      = 24;     // total closed thickness (v1 was ~27). 21.5 -> 22.5 -> 24: the back half is
                 // 2.5 mm deeper than v2's first print; the board's battery plug (JST) still hit
                 // the battery at 22.5, so the case didn't close (the front is unchanged)
split  = 9.5;    // front-half height; back half = T - split
wall   = 1.8;    // side walls
floor_f= 1.6;    // front wall (thinner = screen closer to the surface)
floor_b= 1.6;    // back wall
edge_r = 3;      // pebble style: rounding of the front/back edges
R_peb  = 6;      // pebble style: corner radius seen from the front

/* ---------- fit ---------- */
clr    = 0.2;    // clearance per side between lip and front half
lip_h  = 3;      // lip height (back half slides into front half)
lip_t  = 1.4;    // lip thickness
snap   = 0;      // old round snap ridge on the lip (0.35 before the flexing tabs; 0 = none)
snap_len = 14;   // snap ridge length on each long side
// Flexing snap tabs: on each long side, a 10 mm section of the back half's lip
// is cut free by two slits and thinned, so it is a springy finger rooted 3 mm
// above the split. A bump on it (45-degree lead-in, steep back) rides over the
// front half's wall as the halves close, then drops into a groove: a crisp click.
SNAP_TABS = false;  // upright fingers: printed with the layers across them, one snapped off
// Snap beams (replace the fingers): on each long side a 20 mm stretch of the
// back half's lip is separated from the ledge above it by a thin slot, so it
// is a beam held at both ends that bows inward in the middle. It bends along
// the printed layers (the strong way) at full lip thickness. A bump in its
// middle (45-degree lead-in, near-square back) clicks into a groove in the
// front half's wall.
SNAP_BEAMS = true;
beam_len  = 16;    // free length of the beam (shorter = longer anchors; 20 left the keyring end ~2 mm)
beam_slot = 0.6;   // slot between the beam and the ledge above it
beam_bump = 0.5;   // bump height off the lip (0.7 at 20 mm, 0.6 at 18; lower on a shorter beam so it bends no harder,
                   // and so the case opens without forcing it)
beam_bump_len = 8; // bump length along the case
beam_lead = 1.0;   // lead-in ramp height below the peak
beam_back = 0.6;   // back face height above the peak: a ~40-degree catch that pulls the halves together
                   // and lets go when pulled (0.4, near-square, had to be forced open)
beam_preload = 0.15; // groove's catch face sits this much below the bump's: the beam stays a hair bent, so no play
beam_z    = split - beam_slot - 1.0;  // bump peak, on the beam's lower half
// Beam centres along the case, on each long side. Two per side: the halves
// hold about twice as hard. A beam hangs only from the lip at its two ends, so
// every end keeps >= 6 mm of lip that is joined to the wall: on the keyring
// side the lip only starts past the keyring column (y ~9.4), and a beam that
// began at y = 11 hung from ~2 mm of lip there, which broke off twice.
beam_cys  = [25.0, 49.0];   // beams 17-33 and 41-57: anchors ~7.6, 8 and ~9 mm
// Extra catch by the keyring: a short beam on the keyring-side long wall, so
// the seam holds right where tugs on the ring land. Shorter than the main
// beams, so it is thinner and its bump lower, to bend no harder than they do.
KEY_BEAM = false;  // replaced by the first of beam_cys (it was 1.0 mm thick and snapped)
kb_y0  = 11.0;     // beam start (clear of the keyring tube); ends 2 mm before the main beam
kb_len = 12;
kb_t   = 1.0;      // beam thickness (the lip is 1.4)
kb_bump = 0.45;
kb_bump_len = 5;
tab_w    = 12;    // finger width (along the case)
tab_slit = 0.6;   // slit each side of the finger
tab_t    = 1.0;   // finger thickness (the lip is 1.4)
tab_free = 4.5;   // finger continues this far above the split before its root (longer = bends further safely)
tab_bump = 0.8;   // bump height off the finger (reaches 0.6 into the front wall; 0.5 held too weakly)
tab_lead = 1.0;   // lead-in ramp height (below the bump's peak)
tab_back = 0.1;   // back face height (above the peak): near-square, so it catches and clicks
tab_groove_clr = 0.1;
tab_z    = split - lip_h/2;   // the bump's peak

/* ---------- board ---------- */
board_w   = 25.5;  // Heltec V3 PCB width
board_l   = 51.0;  // PCB length, keyring-end middle flat to the USB-C end's side extensions
                   // (measured: the USB-C end's middle is recessed ~1 mm, so it is 50 mm
                   // through the middle; the two side extensions rest against the end wall,
                   // and the socket in the recess ends about level with them).
usb_recess   = 1.0;   // USB-C end: middle recessed this far behind the side extensions
usb_recess_w = 11.0;  // ...over this width (socket 8.9 + angled transitions)
pcb_notch = 1.1;   // USB-C end: corners cut back ~1.1 mm (45 deg)
// Corner posts at the USB-C end: 45-degree posts that fill the PCB's cut
// corners, so the board can't slide side to side, each with a small ridge at
// the top that clicks over the board and holds that end down.
usb_post_size = 1.8;  // the PCB's cut corner, along each edge. 1.1 (spaced for a 25.5 mm board)
                      // left small gaps; 2.4 pushed the board along its length so the keyring
                      // end missed its pocket (post-test only had the USB-C end, so it hid that).
                      // 1.8 sits between: at most ~0.3 mm of push, inside the pocket's 0.8 mm play.
usb_post_clr  = 0.1;  // clearance to the cut corner
usb_post_span = 25.0; // the board's measured width at its widest: the posts' board-facing
                      // sides line up with its two long edges (board_w, 25.5, is the
                      // looser width the rest of the pocket is laid out for)
usb_lip       = 0.2;  // ridge: how far it reaches over the board
usb_lip_gap   = 0.1;  // ...above the board's top face
// Keyring end (measured on a V3.1): a 10 mm flat in the middle; 4 mm flats at
// the corners, set back 4 mm from it; angled edges (~5.5 mm) between them.
// board_y0 is the middle flat.
pcb_mid_w    = 10;
pcb_corner_w = 4;
pcb_corner_back = 4;
stop_play = 0.2;   // lengthwise play between the board and the end stops
pcb_t     = 1.6;
oled_stack= 5.2;   // gap from the front wall to the PCB: the OLED glass and
                   // the USB-C socket sit on this side. Measured glass on a
                   // V3: 5 mm tall x 33 x 19 mm, plus 0.2 mm clearance.
rail_w    = 2.0;   // PCB rests on these along its long edges (keyring-corner side)
rail_w_hi = 1.2;   // ...on the other long side: narrower, clear of the OLED ribbon
// OLED ribbon cable: on the long side away from the keyring corner (high x),
// centred on the display, ~12 mm wide; it wraps around the glass's long edge
// down to the board, in the ~2.4 mm between the glass and that board edge.
// The rail on that side is left out over this span (from the PCB's middle flat).
ribbon_y0 = 12;  ribbon_y1 = 30;
// Board retention. Assembly: USB-C end first (the socket slides into its
// opening, which holds that end down), then lower the keyring end into a
// pocket: one continuous wall, fused to the floor and the buzzer ring, that
// hugs the keyring end of the board (corner flats, angled edges, middle
// flat). The OLED glass stays inside the board's outline, but it sits below
// the board and swings ~0.25 mm further out as the board is lowered USB-C end
// first; VARIANT sets the room for that. Above the board the wall rises only
// along the middle section (the two screw heads sit near the corners).
VARIANT = "2";
// Pocket distance beyond the board's end (room for the swing-down). Print all
// three and keep the one the board drops into without rattling.
//            gap     wall above   crush ribs   lip     mid wall
//            to PCB  PCB top      protrusion   reach   thickness
V = VARIANT == "1" ? [0.3, 1.0, 0, 0, 1.6] :
    VARIANT == "3" ? [1.3, 1.0, 0, 0, 1.6] :
                     [0.8, 1.0, 0, 0, 1.6];
kw_play   = V[0];  // gap from the pocket wall to the PCB edge
kw_above  = V[1];  // wall height above the PCB's top face (middle section)
rib_h     = V[2];  // crush ribs: protrusion from the middle-flat wall face
lip_reach = V[3];  // lip reach over the PCB at the middle flat
mid_t     = V[4];  // wall thickness at the middle flat
kw_t      = 1.6;   // wall thickness elsewhere
kw_top_x  = [6.0, 19.5];  // the part above the PCB spans this, across from the PCB's low-x edge
// OLED glass + clear frame, under the PCB. It stays inside the board's outline
// at the keyring end (checked on the board); across it spans ~3.0-23.1 mm from
// the PCB's low-x long edge, so it starts behind the corner flats. Used by the
// checks and the ribbon gap; the pocket follows the board itself.
oled_y0 = 4.2;  oled_x0 = 3.0;  oled_x1 = 23.1;
// Keyring end: where each angled wall turns into the short flat wall that runs
// out to the side, the wall's corner points into the pocket and the screen
// glass catches on it as the board comes down. That corner gets a smooth
// 45-degree taper on the board side: deepest at the top of the wall, still a
// little room at the floor (where the glass sits).
kw_taper_top   = 1.2;
kw_taper_floor = 0.4;
// Solder wells: the rails are cut away under the last two pin holes at the
// keyring end (GPIO 46/45 on one row, 1/2 on the other), so the buzzer leads
// can come up through the holes from the screen side and be soldered on top.
// Heltec V3 headers: 18 holes at 2.54 mm, first hole centre ~3.5 mm from the
// PCB end, hole centres ~1.3 mm in from the long edges.
pin_pitch  = 2.54;
pin_first  = 5.2;   // first hole centre from the PCB's middle flat (4 mm corner set-back + ~1.2)
well_holes = 2;     // holes cleared per row
well_pad   = 1.8;   // extra length past the outer hole centres (covers ±0.5 mm)

/* ---------- screen window ---------- */
win_cx = 14.7;                 // across: 13.3 on the v2 print showed the glass edge along one long side and clipped the last pixel row on the other; +1.4 mm centres the lit area
win_cy = L - wall - 31.0 - stop_play/2;  // along: OLED centre is 31.0 mm from the PCB's USB-C end
win_x  = 13.5; win_y  = 25;    // the OLED's dark area measured 25 mm long on the board
win_chamfer = true;            // 45 deg bevel out to the front face

/* ---------- other parts ---------- */
key_c   = [6, 6.6];  key_d = 4.5; key_od = 9;    // keyring column through both halves (solid with RING_TUNNEL)
// Keyring tunnel: a curved channel for a split ring. With TUN_END both of its
// openings are on the keyring end wall, one below the seam and one above it;
// without, it goes in through the back face and comes out of the end wall
// below the seam. Either way the ring holds both halves together at that
// corner (a tug can't peel them apart).
// It follows the ring's own curve (a split ring is a rigid circle), so a
// 20-25 mm ring with ~1.5 mm wire winds through it. It runs beside the
// corner post, clear of it and of the buzzer.
RING_TUNNEL = true;
ring_r   = 10;     // curve radius: a 20 mm ring
tun_d    = 3.6;    // channel (1.5 mm wire + room to wind)
tun_wall = 1.1;    // wall around the channel where it crosses the cavity
tun_x    = 7.8;    // across: the channel's plane
// TUN_MODE: "front": in through the front face (screen side), out of the end
//   wall above the seam, so the back lies flat with a keyring on.
//   "end": both openings on the end wall, one each side of the seam.
//   "back": in through the back face, out of the end wall below the seam.
TUN_MODE = "front";
TUN_END  = TUN_MODE == "end";
tun_lo_z = 3.8;    // TUN_END: the openings' centres on the end wall, from the front face.
tun_hi_z = 20.2;   // As far apart as the face allows (pebble edges round off 3 mm), so
                   // the ring's curve reaches ~4.3 mm in, leaving ~2.5 mm of wall in
                   // front of the channel where a tug on the ring pulls
tun_in_y = 5.0;    // "back"/"front": where it enters that face, from the keyring end
tun_out_z = 6.5;   // "back": where it leaves the end wall, from the front face (seam at split);
                   // "front": the same distance from the back face
tun_seam_gap = 0.15; // the back half's sleeve stops this far above the seam
                                                 // (hole 5.5 -> 4.5 to make room for the corner post; still takes a split ring)
// Corner locating post: a thick crescent on the back half that drops into a
// matching slot in the front half, between the keyring tube and the corner
// wall. (It replaces the thin sliver of lip that was left there and kept breaking.)
// It snapped off at 3 mm tall and ~2 mm thick (it prints standing, so it breaks
// between layers): now half as tall, reaching further into the keyring column
// and wider around it, so ~3x the area at its root and half the lever arm.
post_r_in = 2.0;         // post's inner face, from the keyring centre (was 3.55)
post_clr  = 0.3;         // clearance per side in the slot
post_a    = [180, 275];  // angular span around the keyring centre (229 = the corner; was 195-262)
post_h    = 1.5;         // how far it reaches below the split (was 3.0)
post_slot = post_h + 0.5;
buz_c   = [16.8, wall + 12.4/2]; buz_d = 12.4; buz_h = 4.8;  // ring hole touches the end wall, clear of the keyring tube;  // buzzer ring (top stays under the back half's lip at 6.5), sound grille in front
buz_body_h = 9.5;   // 12 mm active buzzer is ~9.5 mm tall: it stands ~1.6 mm above the split
buz_top_clear = 2.5; // room above it for the soldered leads
buz_notch_w = 14;   // the back half's lip and its bridge are cut away over the buzzer this wide
buz_grip = 11.55;    // crush ribs inside the ring: a 12 mm buzzer presses in snug (11.9 printed loose, 11.4 a bit too tight)
buz_ribs = 8;        // evenly spaced around the ring
btn_c   = [27, 13];  btn_hole = 3.8; btn_sock = 6.4; btn_sock_h = 3.0; // 6x6 tactile
btn_body_h = 3.5;    // switch body height (6x6 switches: 3.5 mm whatever the plunger length)
stop_gap   = 0.3;    // backstop clearance above the switch body when closed
stop_tip   = 3.2;    // backstop tip (square); fits between the 2 legs at the body's edges
pin_c   = [25, 63.6]; pin_d = 2.0;               // reset pinhole over RST (kept from v1)
usb_w   = 9.8;  usb_h = 4.2;                      // USB-C opening: the socket's metal shell (8.9 x 3.2) + ~0.45 mm a side
usb_z0  = floor_f + oled_stack - 1.6 - usb_h/2;   // centred on the socket (3.2 mm tall, under the PCB)
// Battery pocket. Its USB-C end stays 5 mm short of the end wall: the board's
// battery connector (JST, with its plug) sits under there and stands taller
// than the ~2.9 mm between the board and the battery.
bat_usb_end = 63.3;                              // pocket end at the USB-C side (y)
bat     = [25.6, 42.0, 8.6];                     // 802540 is 40 mm; its wire end (protection
                                                 // board + tape) needs the extra length
bat_cy  = bat_usb_end - bat[1]/2;                // pocket centre along y
bat_rib_h  = 5.5;   // pocket ribs (the battery is 8 mm thick)
bat_stop_w = 10;    // wire end (keyring end): one centre stop, both corners open
                    // so the leads can leave from either corner
bat_stop_t = 2.0;   // stop thickness; a sloped brace behind it ties it to the back wall
bat_brace  = 3.0;   // brace length at the back wall
// Battery ledges (BAT_LEDGE): the battery lifted out of the 5.5 mm ribs. The
// wire-end stop grows to the battery's full height with a ledge over its front
// face (tuck the wire end under it), and near the USB-C end a short stretch of
// each side rib reaches past the battery with a small click lip (press that
// end down past them). The lips stay inside the pocket's length, clear of the
// board's battery plug beyond the USB-C end.
BAT_LEDGE  = true;
hold_h     = bat[2] + 0.8;  // rib height under a ledge: the pocket depth + ledge thickness
hook_over  = 1.2;           // wire-end ledge overhang over the battery
click_over = 0.6;           // click lips: the pouch squeezes past them
click_len  = 6;             // click lip length
click_y    = 30;            // click lips start this far from the wire end (pocket is 42)
engrave = 0.7;                                   // artwork depth

/* ---------- PRG key (PRG_KEY = true) ---------- */
// The Heltec V3's PRG button sits on the screen side, 3.7 mm from the PCB's
// USB-C end and 4.7 mm in from the long edge the screen is offset toward
// (Heltec HTIT-WB32LA V3.2 drawing). A round pad cut free from the front wall
// on three sides hangs off a thinned arm; a nub under the pad reaches down to
// the button.
prg_btn_h = 1.5;    // PRG button height above the PCB (measure yours; see prg_test)
prg_gap   = 0.6;    // nub clearance above the button at rest (prg-test-B)
key_pad_d = 6.5;    // pad you press
key_slot  = 0.6;    // cut around pad and arm
key_arm_w = 3.5;
key_arm_l = 6;      // arm length from the pad edge to where it joins the wall
key_arm_t = 0.9;    // arm thickness (front wall is floor_f); thinner = softer
key_nub_d = 2.4;
logo_shift_prg = 3.6;   // logo moves right by this much with the key...
logo_scale_prg = 0.85;  // ...and shrinks to fit
logo_dy_prg = -2.2;     // ...and moves 2.2 mm toward the screen, clear of the reset pinhole

$fn = 48;
eps = 0.01;

board_x0 = (W - board_w) / 2;
board_y0 = L - wall - board_l;
pcb_z0   = floor_f + oled_stack;

prg_c   = [board_x0 + 4.7, L - wall - 3.7];      // PRG button centre
pad_c   = [prg_c[0] + 0.15, prg_c[1] - 1.7];     // pad moved off the rounded corner; nub stays over PRG
arm_y0  = pad_c[1] - key_pad_d/2 - key_arm_l;    // where the arm joins the wall
nub_end = pcb_z0 - prg_btn_h - prg_gap;          // nub tip (z)

/* ---------- helpers ---------- */
module rrect(w, l, r, h) {
  r2 = max(min(r, w/2 - eps, l/2 - eps), eps);
  translate([r2, r2, 0]) linear_extrude(h) offset(r = r2) square([w - 2*r2, l - 2*r2]);
}

// outer body of the whole closed case
module outer_body() {
  if (STYLE == "pebble") {
    hull() for (x = [R_peb, W - R_peb], y = [R_peb, L - R_peb], z = [edge_r, T - edge_r])
      translate([x, y, z]) {
        // corner piece: front/back edges rounded by edge_r, corner radius R_peb
        rotate_extrude($fn = 48) translate([R_peb - edge_r, 0]) circle(r = edge_r - 0.001, $fn = 32);
      }
  } else {
    // classic: v1 box with a 0.8 mm chamfer on the front/back edges
    c = 0.8;
    hull() {
      translate([c, c, 0]) rrect(W - 2*c, L - 2*c, R - c, eps);
      translate([0, 0, c]) rrect(W, L, R, T - 2*c);
      translate([c, c, T - eps]) rrect(W - 2*c, L - 2*c, R - c, eps);
    }
  }
}

module cavity() {  // inside of the closed case
  translate([wall, wall, floor_f]) rrect(W - 2*wall, L - 2*wall, R - wall, T - floor_f - floor_b);
}

module lip_ring(grow = 0) {
  ow = W - 2*wall - 2*clr + 2*grow;
  ol = L - 2*wall - 2*clr + 2*grow;
  o  = wall + clr - grow;
  difference() {
    translate([o, o, 0]) rrect(ow, ol, R - wall, lip_h);
    translate([o + lip_t, o + lip_t, -eps]) rrect(ow - 2*lip_t, ol - 2*lip_t, R - wall - lip_t, lip_h + 2*eps);
  }
}

module cavity_2d() {
  translate([R, R]) offset(r = R - wall) square([W - 2*R, L - 2*R]);
}
module wedge_2d(a0, a1, r = 20) {
  translate(key_c) polygon(concat([[0, 0]], [for (a = [a0:3:a1]) r * [cos(a), sin(a)]], [r * [cos(a1), sin(a1)]]));
}
// post outline; grow = post_clr gives the slot (from the eaten tube to the wall)
module post_2d(grow = 0) {
  intersection() {
    difference() {
      offset(delta = grow - post_clr) cavity_2d();
      translate(key_c) circle(r = post_r_in - grow);
    }
    wedge_2d(post_a[0] - (grow > 0 ? 4 : 0), post_a[1] + (grow > 0 ? 4 : 0));
  }
}

// Bump / groove profile in (out-from-finger, z), side 0 (x = wall side); grow adds clearance
module tab_profile_2d(grow = 0) {
  polygon([[-grow, tab_z - tab_lead - grow], [tab_bump + grow, tab_z], [tab_bump + grow, tab_z + 0.05],
           [-grow, tab_z + tab_back + grow]]);
}
// The fingers (back half), both long sides
module snap_tabs() {
  if (SNAP_TABS) for (side = [0, 1]) mirror_x_if(side) {
    y0 = L/2 - tab_w/2;
    fx = wall + clr;                          // finger's outer face (toward the case wall)
    // finger: from the lip's bottom edge up past the split
    translate([fx, y0, split - lip_h]) cube([tab_t, tab_w, lip_h + tab_free]);
    // root: sloped 45 degrees out to the case wall, so it prints without support
    hull() {
      translate([fx, y0, split + tab_free - eps]) cube([tab_t, tab_w, eps]);
      translate([wall - eps, y0, split + tab_free + clr + tab_t]) cube([clr + tab_t + eps, tab_w, eps]);
    }
    // bump on the finger's outer face
    translate([fx, y0, 0]) rotate([90, 0, 0]) translate([0, 0, -tab_w])
      linear_extrude(tab_w) mirror([1, 0]) tab_profile_2d();
  }
}
// Clear the lip and its sloped join around each finger (back half)
module snap_tab_clear() {
  if (SNAP_TABS) for (side = [0, 1]) mirror_x_if(side)
    translate([wall + eps, L/2 - tab_w/2 - tab_slit, split - lip_h - 1])
      cube([clr + lip_t + 2, tab_w + 2*tab_slit, lip_h + 1 + tab_free + clr + tab_t + 0.01]);
}
// Grooves in the front half's inner wall for the bumps
module snap_tab_grooves() {
  if (SNAP_TABS) for (side = [0, 1]) mirror_x_if(side) {
    y0 = L/2 - tab_w/2 - 0.5;
    translate([wall + clr, y0, 0]) rotate([90, 0, 0]) translate([0, 0, -(tab_w + 1)])
      linear_extrude(tab_w + 1) mirror([1, 0]) tab_profile_2d(tab_groove_clr);
  }
}
module beam_profile_2d(grow = 0, bump = beam_bump) {
  polygon([[-grow, beam_z - beam_lead - grow], [bump + grow, beam_z], [bump + grow, beam_z + 0.05],
           [-grow, beam_z + beam_back + grow]]);
}
// Bumps on the beams (back half)
module snap_beams() {
  if (SNAP_BEAMS) for (side = [0, 1], cy = beam_cys) mirror_x_if(side)
    translate([wall + clr, cy - beam_bump_len/2, 0]) rotate([90, 0, 0]) translate([0, 0, -beam_bump_len])
      linear_extrude(beam_bump_len) mirror([1, 0]) beam_profile_2d();
}
// The slot that frees each beam from the ledge above (back half)
module snap_beam_clear() {
  if (SNAP_BEAMS) for (side = [0, 1], cy = beam_cys) mirror_x_if(side)
    translate([wall + eps, cy - beam_len/2, split - beam_slot]) cube([clr + lip_t + 0.5, beam_len, beam_slot + 0.02]);
}
// Grooves in the front half's inner wall for the bumps
module snap_beam_grooves() {
  if (SNAP_BEAMS) for (side = [0, 1], cy = beam_cys) mirror_x_if(side)
    translate([wall + clr, cy - beam_bump_len/2 - 0.5, 0]) rotate([90, 0, 0]) translate([0, 0, -(beam_bump_len + 1)])
      linear_extrude(beam_bump_len + 1) mirror([1, 0]) translate([0, -beam_preload]) beam_profile_2d(0.1);
}
// Braces at the keyring end of each long side: a triangular rib on the lip's
// inner face, from just below the split up to the wall, tying the lip that the
// first beam hangs from to the wall (that end broke off twice). It stays past
// the front half's keyring column and before the board's end.
ANCHOR_BRACE = true;
// One per anchor on each side: [y start, y end, how far below the split it
// starts]. The lip sits on the wall along one layer line, which peels when
// the case is pried open (a whole strip came away from the USB-C end and
// the middle); each brace is a rib across that line. Over the board (y from
// board_y0) its top is 1.1 mm under the split, so those start 0.8 mm under
// (0.3 mm above the board) and stand out only 1.0 mm.
brace_ys = [[11.8, 16.2, 1.0], [34.0, 40.0, 0.8], [58.0, 64.0, 0.8]];
brace_out = 1.2;          // how far it stands off the lip's inner face, at the bottom (1.0 over the board)
brace_h = 3.0;            // how far up the wall it reaches above the split
module anchor_braces() {
  if (ANCHOR_BRACE && SNAP_BEAMS) for (side = [0, 1], b = brace_ys) mirror_x_if(side) {
    out = b[0] >= board_y0 ? 1.0 : brace_out;
    hull() {
      translate([wall + clr + lip_t - eps, b[0], split - b[2]]) cube([out, b[1] - b[0], b[2]]);
      translate([wall - eps, b[0], split + brace_h]) cube([0.4, b[1] - b[0], eps]);
    }
  }
}
// Extra catch by the keyring (side 0 only): bump, the cuts that free and thin
// the beam, and its groove in the front half
module key_beam() {
  if (KEY_BEAM)
    translate([wall + clr, kb_y0 + kb_len/2 - kb_bump_len/2, 0]) rotate([90, 0, 0]) translate([0, 0, -kb_bump_len])
      linear_extrude(kb_bump_len) mirror([1, 0]) beam_profile_2d(0, kb_bump);
}
module key_beam_clear() {
  if (KEY_BEAM) {
    translate([wall + eps, kb_y0, split - beam_slot]) cube([clr + lip_t + 0.5, kb_len, beam_slot + 0.02]);
    translate([wall + clr + kb_t, kb_y0, split - lip_h - 1]) cube([lip_t - kb_t + 0.5, kb_len, lip_h + 1]);
  }
}
module key_beam_groove() {
  if (KEY_BEAM)
    translate([wall + clr, kb_y0 + kb_len/2 - kb_bump_len/2 - 0.5, 0]) rotate([90, 0, 0]) translate([0, 0, -(kb_bump_len + 1)])
      linear_extrude(kb_bump_len + 1) mirror([1, 0]) translate([0, -beam_preload]) beam_profile_2d(0.1, kb_bump);
}

// Keyring tunnel: an arc of radius ring_r in the plane x = tun_x, between two
// points on the end wall (TUN_END), or from the back face (y = tun_in_y) to the
// end wall (z = tun_out_z). Points are [y, z].
// Ordered so the ring's centre lands outside the case.
tun_p1 = TUN_MODE == "end" ? [0, tun_hi_z] : TUN_MODE == "front" ? [0, T - tun_out_z] : [tun_in_y, T];
tun_p2 = TUN_MODE == "end" ? [0, tun_lo_z] : TUN_MODE == "front" ? [tun_in_y, 0] : [0, tun_out_z];
tun_ch = norm(tun_p2 - tun_p1);
tun_u  = (tun_p2 - tun_p1) / tun_ch;
tun_c  = (tun_p1 + tun_p2) / 2 + sqrt(ring_r * ring_r - tun_ch * tun_ch / 4) * [tun_u[1], -tun_u[0]];  // ring centre, outside the corner
function tun_ang(p) = atan2(p[0] - tun_c[0], -(p[1] - tun_c[1]));
tun_a0 = tun_ang(tun_p2) - 15;   // run on past both faces
tun_a1 = tun_ang(tun_p1) + 15;
module tun_arc(d) {
  translate([tun_x, tun_c[0], tun_c[1]]) rotate([0, 90, 0]) rotate([0, 0, tun_a0])
    rotate_extrude(angle = tun_a1 - tun_a0, $fn = 120) translate([ring_r, 0]) circle(d = d, $fn = 32);
}
module tun_sleeve(front) {
  if (RING_TUNNEL) intersection() {
    tun_arc(tun_d + 2 * tun_wall);
    outer_body();
    if (front) translate([-1, -1, -1]) cube([W + 2, L + 2, split + 1]);
    else translate([-1, -1, split + tun_seam_gap]) cube([W + 2, L + 2, T]);
  }
}
module tun_hole() { if (RING_TUNNEL) tun_arc(tun_d); }

module mirror_x_if(m) { if (m) translate([W, 0, 0]) mirror([1, 0, 0]) children(); else children(); }

module snap_ridges(extra = 0) {  // on the outside of the lip's long sides
  if (snap > 0)
    for (side = [0, 1]) {
      x = side == 0 ? wall + clr : W - wall - clr;
      translate([x, L/2 - snap_len/2, split - lip_h/2])
        rotate([-90, 0, 0]) cylinder(r = snap + extra, h = snap_len, $fn = 16);
    }
}

/* ---------- PRG key pieces ---------- */
module key_2d() {  // pad + arm outline
  translate(pad_c) circle(d = key_pad_d);
  translate([pad_c[0] - key_arm_w/2, arm_y0]) square([key_arm_w, pad_c[1] - arm_y0]);
}
module key_slot_cut() {  // U-shaped cut through the front wall, open at the arm root
  translate([0, 0, -1]) linear_extrude(floor_f + 2) difference() {
    offset(delta = key_slot) key_2d();
    key_2d();
    translate([pad_c[0] - key_arm_w/2 - key_slot - 1, arm_y0 - key_slot - 1]) square([key_arm_w + 2*key_slot + 2, key_slot + 1.05]);
  }
  // thin the arm from the inside so it flexes
  translate([pad_c[0] - key_arm_w/2, arm_y0 - 0.05, key_arm_t]) cube([key_arm_w, pad_c[1] - arm_y0 - key_pad_d/2 + 0.6, floor_f]);
  // keep the board rail off the pad and arm (the side guide outboard of it stays)
  translate([board_x0 - 0.1, arm_y0 - key_slot, floor_f + eps])
    cube([pad_c[0] + key_pad_d/2 + key_slot - board_x0 + 0.1, pad_c[1] + key_pad_d/2 + key_slot - arm_y0 + key_slot, oled_stack]);
}
module key_nub() {
  translate([prg_c[0], prg_c[1], floor_f - eps]) cylinder(d = key_nub_d, h = nub_end - floor_f + eps, $fn = 24);
}

/* ---------- keyring end pocket ---------- */
// what the pocket must clear: the PCB's keyring end (corner flats, angled
// edges, middle flat) plus the OLED glass under it, extended well into the
// board so offsets only act on the end
module kw_end_2d() {
  c = pcb_corner_w; m = pcb_mid_w; b = pcb_corner_back;
  translate([board_x0, board_y0]) polygon([[0, b], [c, b], [board_w/2 - m/2, 0], [board_w/2 + m/2, 0],
                                           [board_w - c, b], [board_w, b], [board_w, 30], [0, 30]]);
}
// band from a to b outside that outline, kept in front of the corner flats'
// line and within the PCB's width
module kw_band_2d(a, b) {
  intersection() {
    difference() { offset(delta = b) kw_end_2d(); offset(delta = a) kw_end_2d(); }
    translate([board_x0, board_y0 - 10]) square([board_w, 10 + pcb_corner_back]);
  }
}
// A 45-degree cut of depth d across each of the two inside corners where the
// corner flat meets the angled edge (the wall's inner face there is kw_play
// out from the PCB outline, as in kw_band_2d): a diamond centred on the corner.
module kw_corner_2d(d) {
  c = pcb_corner_w; b = pcb_corner_back; m = pcb_mid_w;
  ax = board_w/2 - m/2 - c;                                    // angled edge run (x)
  nx = b / sqrt(ax*ax + b*b);  ny = ax / sqrt(ax*ax + b*b);    // its outward normal
  dx = kw_play * (1 - ny) / nx;                                // corner sits back this far from x = c
  for (s = [0, 1]) {
    px = s == 0 ? board_x0 + c - dx : board_x0 + board_w - c + dx;
    py = board_y0 + b - kw_play;
    translate([px, py]) rotate(45) square(d * sqrt(2), center = true);
  }
}
module kw_mid_2d() {  // the middle-flat stretch
  translate([board_x0 + board_w/2 - pcb_mid_w/2, board_y0 - 5]) square([pcb_mid_w, 5]);
}
module board_retention() {
  z_pcb = pcb_z0 + pcb_t;          // PCB top face
  z_top = z_pcb + kw_above;
  module band() {
    difference() { kw_band_2d(kw_play, kw_play + kw_t); kw_mid_2d(); }
    intersection() { kw_band_2d(kw_play, kw_play + mid_t); kw_mid_2d(); }
  }
  // floor to the PCB's top face: continuous, fused to the floor, with the
  // glass taper cut into the two inside corners
  difference() {
    translate([0, 0, floor_f - eps]) linear_extrude(z_pcb - floor_f + eps) band();
    hull() {
      translate([0, 0, floor_f - 1]) linear_extrude(1) kw_corner_2d(kw_taper_floor);
      translate([0, 0, z_pcb]) linear_extrude(1) kw_corner_2d(kw_taper_top);
    }
  }
  // above the PCB: the middle section only (clear of the screw heads)
  translate([0, 0, z_pcb - eps]) linear_extrude(kw_above + eps)
    intersection() { band(); translate([board_x0 + kw_top_x[0], board_y0 - 10]) square([kw_top_x[1] - kw_top_x[0], 10 + pcb_corner_back]); }
  // fill between the pocket wall and the buzzer ring so they are one piece
  // (never inside the ring's hole)
  difference() {
    translate([board_x0 + board_w/2 - pcb_mid_w/2, buz_c[1], floor_f - eps])
      cube([pcb_mid_w, board_y0 - kw_play - mid_t - buz_c[1] + eps, buz_h + eps]);
    translate([buz_c[0], buz_c[1], floor_f - 1]) cylinder(d = buz_d, h = buz_h + 2);
  }
  // crush ribs on the middle-flat wall face (variants B, D)
  if (rib_h > 0)
    for (f = [0.15, 0.5, 0.85])
      translate([board_x0 + board_w/2 - pcb_mid_w/2 + f * pcb_mid_w, board_y0 - kw_play - 0.4 + rib_h, floor_f])
        cylinder(r = 0.4, h = z_top - floor_f - 0.4, $fn = 16);
  // small lip over the middle flat, ramped on top (variant C)
  if (lip_reach > 0)
    translate([board_x0 + board_w/2 - pcb_mid_w/2 + 0.6, 0, 0]) hull() {
      translate([0, board_y0 - kw_play - mid_t, z_pcb + 0.05]) cube([pcb_mid_w - 1.2, mid_t + kw_play + lip_reach, 0.3]);
      translate([0, board_y0 - kw_play - mid_t, z_top - eps]) cube([pcb_mid_w - 1.2, mid_t, eps]);
    }
}

/* ---------- front half (screen side) ---------- */
module front_half() {
  union() {
  difference() {
    union() {
      difference() {
        intersection() { outer_body(); translate([-1, -1, -1]) cube([W + 2, L + 2, split + 1]); }
        cavity();
      }
      // board rails + side guides
      for (s = [0, 1]) {
        rw = s == 0 ? rail_w : rail_w_hi;
        xr = s == 0 ? board_x0 : board_x0 + board_w - rw;
        difference() {
          translate([xr, board_y0, floor_f - eps]) cube([rw, board_l, oled_stack + eps]);
          // no rail beside the OLED ribbon
          if (s == 1) translate([xr - 1, board_y0 + ribbon_y0, floor_f - 1]) cube([rw + 2, ribbon_y1 - ribbon_y0, oled_stack + 2]);
        }
        // side guide fused to the rail and the outer wall (one solid ledge)
        xg = s == 0 ? wall - eps : board_x0 + board_w - 0.5;
        gw = s == 0 ? board_x0 + 0.5 - wall + eps : W - wall - xg + eps;
        difference() {
          translate([xg, board_y0, floor_f - eps]) cube([gw, board_l, min(oled_stack + pcb_t, split - lip_h - 0.3 - floor_f) + eps]);
          // beside the ribbon, keep the ledge out from under the board
          if (s == 1) translate([xg - 1, board_y0 + ribbon_y0, floor_f]) cube([board_x0 + board_w - xg + 1, ribbon_y1 - ribbon_y0, oled_stack + 2]);
        }
      }
      board_retention();
      // keyring column (+ the tunnel's sleeve)
      translate([key_c[0], key_c[1], 0]) cylinder(d = key_od, h = split);
      tun_sleeve(true);
      // buzzer ring
      translate([buz_c[0], buz_c[1], floor_f - eps]) difference() {
        union() {
          difference() {
            cylinder(d = buz_d + 2, h = buz_h);
            translate([0, 0, -eps]) cylinder(d = buz_d, h = buz_h + 1);
          }
          // crush ribs, chamfered at the top so the buzzer starts in easily
          intersection() {
            cylinder(d = buz_d + 2, h = buz_h);
            for (i = [0 : buz_ribs - 1]) rotate(90 + i * 360 / buz_ribs) translate([buz_grip/2 + 0.5, 0, 0])
              hull() { cylinder(r = 0.5, h = buz_h - 1, $fn = 12); translate([0.6, 0, 0]) cylinder(r = 0.5, h = buz_h, $fn = 12); }
          }
        }
      }
      // tactile button socket (not needed with the PRG key)
      if (!PRG_KEY) translate([btn_c[0] - btn_sock/2 - 1, btn_c[1] - btn_sock/2 - 1, floor_f - eps])
        difference() {
          cube([btn_sock + 2, btn_sock + 2, btn_sock_h]);
          translate([1, 1, -eps]) cube([btn_sock, btn_sock, btn_sock_h + 1]);
          translate([btn_sock/2 - 1, -eps, 1]) cube([2, 1.2, btn_sock_h]);  // leg/wire slot
        }
    }
    // solder wells in both rails under the first holes at the keyring end
    for (xr = [board_x0])  // GPIO 46/45 row only
      translate([xr - eps, board_y0 + pcb_corner_back, floor_f])
        cube([rail_w + 2*eps, pin_first + (well_holes - 1) * pin_pitch + well_pad - pcb_corner_back, oled_stack + 1]);
    // screen window (+ bevel)
    translate([win_cx, win_cy, 0]) {
      translate([-win_x/2, -win_y/2, -1]) cube([win_x, win_y, floor_f + 2]);
      if (win_chamfer)
        hull() {
          translate([-win_x/2, -win_y/2, floor_f - eps]) cube([win_x, win_y, eps]);
          translate([-win_x/2 - floor_f, -win_y/2 - floor_f, -eps]) cube([win_x + 2*floor_f, win_y + 2*floor_f, eps]);
        }
    }
    // keyring hole: the curved tunnel, or the old straight hole
    if (RING_TUNNEL) tun_hole(); else translate([key_c[0], key_c[1], -1]) cylinder(d = key_d, h = T + 2);
    // slot for the back half's corner post (eats into the keyring tube)
    translate([0, 0, split - post_slot]) linear_extrude(post_slot + 1) post_2d(post_clr);
    // buzzer sound grille
    translate([buz_c[0], buz_c[1], -1])
      for (a = [0:60:359]) rotate(a) translate([3, 0, 0]) cylinder(d = 1.4, h = floor_f + 2, $fn = 12);
    translate([buz_c[0], buz_c[1], -1]) cylinder(d = 1.4, h = floor_f + 2, $fn = 12);
    // button hole + pinhole
    if (!PRG_KEY) translate([btn_c[0], btn_c[1], -1]) cylinder(d = btn_hole, h = floor_f + 2);
    if (PRG_KEY) key_slot_cut();
    // reset pinhole over the board's RST button (mirror of PRG, beside the USB-C port)
    translate([pin_c[0], pin_c[1], -1]) cylinder(d = pin_d, h = floor_f + 2, $fn = 16);
    // USB-C opening in the end wall
    translate([W/2 - usb_w/2, L - wall - 1, usb_z0]) cube([usb_w, wall + 2, usb_h]);
    // groove for the snap ridges
    snap_ridges(extra = 0.1);
    snap_tab_grooves();
    snap_beam_grooves();
    key_beam_groove();
    // Bitcoin logo, engraved in the front face
    // (with the PRG key the logo moves right and shrinks a little to clear the key)
    translate([W/2 + (PRG_KEY ? logo_shift_prg : 0), L/2 + (PRG_KEY ? logo_dy_prg : 0), -eps])
      linear_extrude(engrave) translate([0, 25.2]) rotate(RIGHT_HANDED ? 180 : 0) scale(PRG_KEY ? logo_scale_prg : 1) translate([0, -25.2]) btc_logo();  // scale (and turn) about the logo's centre
  }
  if (PRG_KEY) key_nub();
  usb_corner_posts();
  }
}

// Two 45-degree posts in the PCB's cut corners at the USB-C end, fused to the
// end wall and the side ledge, from the floor to a little above the board.
// Near the top each has a ridge that reaches usb_lip over the board's top
// face: flat underneath (it holds the board down), ramped on top so the board
// pushes past it on the way in.
// Room in the back half for the corner posts (and their ridges): each post's
// footprint grown by 0.4 mm, from below the lip to 0.6 mm above the post's top
module usb_post_keepout() {
  n = usb_post_size - usb_post_clr + usb_lip * sqrt(2);
  y1 = L - wall;
  h = pcb_z0 + pcb_t + usb_lip_gap + 0.4 + 1.0;
  for (s = [0, 1]) {
    x = W/2 + (s == 0 ? -1 : 1) * usb_post_span/2;
    sx = s == 0 ? 1 : -1;
    translate([0, 0, split - lip_h - 1]) linear_extrude(h + 0.6 - (split - lip_h - 1))
      offset(delta = 0.4) polygon([[x - sx * 0.6, y1 + 1], [x + sx * n, y1 + 1], [x + sx * n, y1], [x - sx * 0.6, y1 - n - 0.6]]);
  }
}

module usb_corner_posts() {
  n = usb_post_size - usb_post_clr;
  y1 = L - wall;
  zl = pcb_z0 + pcb_t + usb_lip_gap;     // underside of the ridge
  h = zl + 0.4 + 1.0;                    // top of the post
  // the post's footprint for a cut corner of size k (hypotenuse faces the board)
  function tri(x, sx, k) = [[x - sx * 0.6, y1 + eps], [x + sx * k, y1 + eps], [x - sx * 0.6, y1 - k - 0.6]];
  for (s = [0, 1]) {
    x = W/2 + (s == 0 ? -1 : 1) * usb_post_span/2;   // the board's long edge
    sx = s == 0 ? 1 : -1;
    // body
    translate([0, 0, floor_f - eps]) linear_extrude(h - floor_f + eps) polygon(tri(x, sx, n));
    // ridge: 0.4 mm flat band reaching usb_lip past the hypotenuse, then a ramp
    hull() {
      translate([0, 0, zl]) linear_extrude(0.4) polygon(tri(x, sx, n + usb_lip * sqrt(2)));
      translate([0, 0, h - eps]) linear_extrude(eps) polygon(tri(x, sx, n));
    }
  }
}

// A ledge along +x (length len) reaching 'over' into +y. Its flat face toward
// +z holds the battery; the other side slopes back at 45 degrees (the back half
// prints face down, so the slope is what the ledge is built on)
module ledge_lip(len, over) {
  hull() {
    cube([len, over, 0.8]);
    translate([0, 0, -over]) cube([len, eps, eps]);
  }
}

/* ---------- back half (battery side) ---------- */
module back_half() {
  difference() {
    union() {
      difference() {
        intersection() { outer_body(); translate([-1, -1, split]) cube([W + 2, L + 2, T]); }
        cavity();
      }
      // lip that slides into the front half
      difference() {
        union() {
          translate([0, 0, split - lip_h]) lip_ring();
          // Join the lip to the back half's walls (the lip sits clr inside
          // them). The back prints face down, so this ledge is printed upside
          // down: a flat shelf would be a 1.6 mm overhang in mid-air (it
          // sagged and strung). Instead it slopes in at 45 degrees, in 0.2 mm
          // steps, from the wall's inner face to the lip's inner face.
          lip_in = clr + lip_t;
          lip_steps = ceil(lip_in / 0.2);
          for (i = [0 : lip_steps]) {
            o = wall + max(0, lip_in - i * 0.2);   // inner edge of this step
            translate([0, 0, split - eps + i * 0.2]) difference() {
              translate([wall - eps, wall - eps, 0]) rrect(W - 2*wall + 2*eps, L - 2*wall + 2*eps, R - wall, 0.2 + 2*eps);
              translate([o, o, -1]) rrect(W - 2*o, L - 2*o, max(0.5, R - o + wall - wall), 3);
            }
          }
        }
        translate([key_c[0], key_c[1], split - lip_h - 1]) cylinder(d = key_od + 2*clr + 0.4, h = lip_h + 2);
        // the thin leftover of lip in the keyring corner (the post replaces it)
        translate([0, 0, split - lip_h - 1]) linear_extrude(lip_h + 2) intersection() { wedge_2d(170, 280); translate(key_c) circle(r = 7); }
        // notch over the buzzer: it stands above the split, right under the
        // lip and bridge at the keyring end (the outer wall itself stays)
        // From just past the corner post to the far side of the buzzer, so no
        // thin sliver of lip is left standing on its own between them (it
        // printed as a flimsy prong and an extra island for the nozzle to
        // string between on the last layers)
        translate([key_c[0] + 0.6, wall - eps, split - lip_h - 1])
          cube([buz_c[0] + buz_notch_w/2 - key_c[0] - 0.6, clr + lip_t + 0.6, lip_h + 1 + floor_f + buz_body_h + buz_top_clear - split + 1]);
        // clear the PCB end at the USB-C wall
        translate([board_x0 - 0.3, L - wall - lip_t - clr - 1, split - lip_h - 1]) cube([board_w + 0.6, lip_t + clr + 1.5, pcb_z0 + pcb_t + 0.4 - (split - lip_h) + 1]);
        // and room for the front's USB-C corner posts, which stand above the split
        usb_post_keepout();
        snap_tab_clear();
        snap_beam_clear();
        key_beam_clear();
      }
      snap_ridges();
      snap_tabs();
      snap_beams();
      key_beam();
      anchor_braces();
      // corner locating post, rooted in a block that fills the corner between
      // the keyring tube and the wall; the tip is stepped in for an easy start
      translate([0, 0, split - eps]) linear_extrude(2.5) post_2d(post_clr);
      translate([0, 0, split - post_h + 0.9]) linear_extrude(post_h - 0.9 + eps) post_2d();
      for (i = [0:2]) translate([0, 0, split - post_h + 0.3 * i]) linear_extrude(0.3 + eps) offset(delta = -0.15 * (3 - i)) post_2d();
      // keyring column (+ the tunnel's sleeve)
      translate([key_c[0], key_c[1], split]) cylinder(d = key_od, h = T - split);
      tun_sleeve(false);
      // button backstop: tapered post from the back wall down to just above the
      // switch body, between its legs (the battery pocket starts ~6 mm further in)
      if (BTN_BACKSTOP) hull() {
        translate([btn_c[0] - stop_tip/2, btn_c[1] - stop_tip/2, floor_f + btn_body_h + stop_gap]) cube([stop_tip, stop_tip, 1]);
        translate([btn_c[0] - 2.5, btn_c[1] - 2.5, T - floor_b - 1]) cube([5, 5, 1 + eps]);
      }
      // battery pocket: corner ribs at the USB-C end; at the wire end (keyring
      // end) a single centre stop, so the leads leave freely from either corner
      translate([W/2 - bat[0]/2, bat_cy - bat[1]/2, T - floor_b - bat_rib_h]) {
        for (cx = [0, 1])
          translate([cx * bat[0], bat[1], 0]) mirror([cx, 0, 0]) mirror([0, 1, 0])
            difference() {
              translate([-1.2, -1.2, 0]) cube([7, 7, bat_rib_h + eps]);
              translate([0, 0, -1]) cube([8, 8, bat_rib_h + 2]);
            }
        // side ribs along the long edges, starting clear of the wire corners
        for (cx = [0, 1])
          translate([cx * bat[0] - (cx ? 0 : 1.2), 8, 0]) cube([1.2, 14, bat_rib_h + eps]);
        // centre stop at the wire end, braced toward the keyring (full height
        // with a ledge when BAT_LEDGE)
        stop_h = BAT_LEDGE ? hold_h : bat_rib_h;
        translate([bat[0]/2 - bat_stop_w/2, 0, bat_rib_h - stop_h]) hull() {
          translate([0, -bat_stop_t, 0]) cube([bat_stop_w, bat_stop_t, stop_h + eps]);
          translate([0, -bat_stop_t - bat_brace, stop_h - eps]) cube([bat_stop_w, bat_stop_t + bat_brace, 2*eps]);
        }
        if (BAT_LEDGE) {
          translate([bat[0]/2 - bat_stop_w/2, -eps, bat_rib_h - hold_h]) ledge_lip(bat_stop_w, hook_over);
          for (cx = [0, 1])
            translate([cx * bat[0], click_y, 0]) mirror([cx, 0, 0]) {
              // The lip's wall, solid out to the case's side wall and on into
              // the corner rib: on its own it was a 1.2 mm fin standing 0.7 mm
              // off the side wall and 0.2 mm short of the corner, held only
              // along its foot, and one snapped off
              fill = W/2 - bat[0]/2 - wall + 0.3;   // out to (and into) the side wall
              translate([-fill, 0, bat_rib_h - hold_h]) cube([fill, bat[1] - click_y - 4.8, hold_h + eps]);
              translate([0, click_len, bat_rib_h - hold_h]) rotate([0, 0, -90]) ledge_lip(click_len, click_over);
            }
        }
      }
    }
    if (RING_TUNNEL) tun_hole(); else translate([key_c[0], key_c[1], -1]) cylinder(d = key_d, h = T + 2);
    // paw + heart, engraved in the back face
    translate([W/2, L/2, T - engrave + eps]) linear_extrude(engrave) rotate(RIGHT_HANDED ? 180 : 0) paw_heart();
  }
}

/* ---------- print orientation ---------- */
module print_front() front_half();
module print_back()  translate([0, L, T]) rotate([180, 0, 0]) back_half();

// quick check of screen depth / window position: front wall + rails only
module screen_test() {
  intersection() {
    front_half();
    translate([0, board_y0 - 2, -1]) cube([W, board_l + 4, floor_f + oled_stack + pcb_t + 2]);
  }
}
// quick check of lip fit, snap and USB-C opening: the last 20 mm of both halves
module fit_test() {
  translate([0, -(L - 20), 0]) intersection() { front_half(); translate([-1, L - 20, -1]) cube([W + 2, 21, T + 2]); }
  translate([W + 6, 0, 0])
    intersection() { print_back(); translate([-1, -1, -1]) cube([W + 2, 21, T + 2]); }
}

// quick check of the PRG key: the USB-C end of the front half (~12 min).
// Lay it over the board's USB-C end and press: one click, and no click at rest.
// quick check of the USB-C corner posts: the USB-C end of the front half
// (~10 min). Drop the board's USB-C end in: it should click under both ridges
// and not move side to side.
module post_test() {
  intersection() { front_half(); translate([-1, L - 14, -1]) cube([W + 2, 15, split + 2]); }
}

// quick check of the snap: the middle 30 mm of both halves (~15 min).
// Press them together: a click on both sides, and they shouldn't pull apart easily.
// The keyring-end 30 mm (y 8-38): the first beam on each side, both its
// anchors and the brace (print_back flips y, so its window is mirrored)
snap_y0 = 8;
module snap_test() {
  translate([0, -snap_y0, 0]) intersection() { front_half(); translate([-1, snap_y0, -1]) cube([W + 2, 30, split + 2]); }
  translate([W + 6, -(L - snap_y0 - 30), 0])
    intersection() { print_back(); translate([-1, L - snap_y0 - 30, -1]) cube([W + 2, 30, T + 2]); }
}

// quick check of the battery hold: the back wall under the battery pocket and
// everything that holds the battery (~25 min). Tuck the battery's wire end
// under the ledge, press the USB-C end down past the click lips: it should
// stay put when shaken and lift out with a fingernail at the USB-C end.
module battery_test() {
  y0 = bat_cy - bat[1]/2 - bat_stop_t - bat_brace - 1;
  y1 = bat_usb_end + 2.5;
  translate([0, -(L - y1), 0]) intersection() {
    print_back();
    translate([-1, L - y1, -1]) cube([W + 2, y1 - y0, floor_b + hold_h + 2]);
  }
}

module prg_test() {
  intersection() { front_half(); translate([-1, arm_y0 - 4, -1]) cube([W + 2, L, split + 2]); }
}

if (PART == "front") print_front();
else if (PART == "back") print_back();
else if (PART == "screen_test") screen_test();
else if (PART == "fit_test") fit_test();
else if (PART == "prg_test") prg_test();
else if (PART == "battery_test") battery_test();
else if (PART == "snap_test") snap_test();
else if (PART == "post_test") post_test();
else { color("hotpink") front_half(); color("lightsteelblue") translate([0, 0, 6]) back_half(); }
