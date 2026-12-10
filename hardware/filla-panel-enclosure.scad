// =============================================================================
//  FillaPanel enclosure  —  ws43 stack (Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3
//  + backbox-poe carrier) in a snap-together box for the Makera Z1 Pro.
//
//  Concept after JourneyOnLabs/bitcue's Z1 housing (front frame + shell that
//  snap together, a tilt plate taped to the Z1's front base, and a table stand
//  that takes the same pivot pins).  Own design: no bitcue files were used.
//  Stack dimensions and the halo light-guide aperture come from the NuVoxel Keypad's ws43 stack CAD.
//
//  Parts (select with -D 'part="..."'):
//    bezel       front frame: holds the cover glass, ws43 USB-C #1 opening,
//                carries the front covers ("wings") of the two cable bays
//    lightguide  3 mm halo ring, clamped between bezel and shell (print clear)
//    shell       rear shell: snap arms, press posts, cable bays, pivot pins
//    j3cover     snap-in service plug for the carrier J3 USB-C hatch
//    z1mount     tilt plate for the Z1 front base (VHB), pivot cheeks + rest
//    stand       table stand, same pivot cheeks + rest
//    assembly    preview only (box on the Z1 mount)   -- not for export
//    exploded    preview only                          -- not for export
//
//  FRAMES
//  Box frame ("E"), mm:  X = along the display's long axis (right, seen from
//  the front), Y = up, Z = out of the screen toward the operator.
//  Origin = center of the cover glass in X/Y; Z = 0 is the BACK face of the
//  ws43 PCB (same Z as the Keypad's ws43stack-v21 models and the Waveshare
//  STEP).  Mapping from the Waveshare STEP / mmkeypad STLs (portrait):
//      X_E = STEP_y,  Y_E = -STEP_x,  Z_E = STEP_z      (landscape, rotated -90)
//  Mapping from the backbox-poe KiCad board (rev C/D, top view = from front):
//      X_E = 121.70 - kicad_x,   Y_E = kicad_y - 82.00
//  Machine frame (mount/stand): X = same as box X, Y = toward the Z1 (away
//  from the operator), Z = up.  Y = 0 is the Z1 base front face (or, for the
//  stand, the back face of the backrest).
// =============================================================================

part = "assembly";

/* [Quality] */
$fn = 48;
eps = 0.01;

// -----------------------------------------------------------------------------
//  STACK  (measured / from CAD — see README "Stack source")
// -----------------------------------------------------------------------------
glass_l   = 114.4;   // cover glass, X   (Waveshare STEP "Glass")
glass_h   = 66.8;    // cover glass, Y
glass_t   = 1.0;     // cover glass thickness
glass_z0  = 6.31;    // back face of the glass (LCD 1.6..6.3, PCB 0..1.6)
pcb_x0    = -53.8;   // ws43 PCB/LCD extent in X (glass is centerd, PCB is not)
pcb_x1    = 48.7;
gap_b2b   = 4.10;    // ws43 back -> carrier F face (measured sandwich gap)
carrier_t = 1.6;
carrier_b_z = -(gap_b2b + carrier_t);   // carrier B (rear) face, = -5.70
// Carrier extent in Y_E.  Rev-D / trimmed rev-C = -30.0 .. +32.3.
// Untrimmed rev-C is -30.0 .. +34.0 -> set carrier_y1 = 34.0.
carrier_y0 = -30.0;
carrier_y1 = 32.3;
// 4 x M2.5 carrier->ws43 screws (heads on the carrier B face)
screw_pts = [[43.45, 25], [43.45, -25], [-48.55, 25], [-48.55, -25]];

// ws43 native USB-C ports (on the -X short edge of the ws43, mouth faces -X)
usb_mouth_x = -55.1;   // receptacle mouth plane
usb1_y      = -8.6;    // USB-C #1 = P4 HS OTG (the permanent cable to the Z1)
usb2_y      =  8.6;    // USB-C #2 = UART bridge (service)
usb_axis_z  = -1.0;    // receptacle center (Z -3.2 .. +1.2)
usb_plug_w  = 12.6;    // generous USB-C overmold width (Y)
usb_plug_h  = 7.0;     // overmold thickness (Z)
usb2_open   = false;   // also open USB-C #2 (UART) through the bezel

// Carrier RJ45 (J2, HY931147C, on the B face, mouth faces +X) — rev C/D place.
rj45_y      = -1.55;   // jack center line, Y_E
rj45_mouth_x= 19.08;   // mouth plane, X_E (plug runs +X over the carrier)
rj45_h      = 15.0;    // jack height above carrier B face (pins excluded) ASSUMED
rj45_axis_dz= 7.0;     // plug axis height above carrier B face           ASSUMED
// Carrier J3 USB-C (console), rev C/D place.  (rev-C J3 cannot seat a plug —
// see backbox-poe BRINGUP-LOG; rev-E moves it to the +X edge, into the RJ45 bay.)
j3_x0 = 9.99;  j3_x1 = 20.63;  j3_y0 = -20.9;  j3_y1 = -11.5;
// Tallest rear components: RJ45 ~15, DP9900 PoE module 13.4, J7 header ~11.
rear_clear  = 16.3;    // carrier B face -> inside of shell back wall

// -----------------------------------------------------------------------------
//  HALO LIGHT GUIDE
// -----------------------------------------------------------------------------
lg_t      = 3.0;                 // same as mmkeypad ws43stack-v21-lightguide
lg_gap    = 0.28;                // carrier B face -> guide front face
lg_z1     = carrier_b_z - lg_gap;  // guide front face (-5.98)
lg_z0     = lg_z1 - lg_t;          // guide back face  (-8.98)
// "dxf": take the LED-facing inner aperture from the mmkeypad light-guide DXF
// (portrait, rotated into this frame).  "param": rectangle with the same extents.
lightguide_source = "dxf";
lightguide_dxf = "cad/ws43stack-v21-lightguide.dxf";  // copied from the NuVoxel Keypad's enclosure CAD
lg_ap_x0 = -52.45; lg_ap_x1 = 47.35; lg_ap_y0 = -29.50; lg_ap_y1 = 32.84;

// -----------------------------------------------------------------------------
//  ENVELOPE
// -----------------------------------------------------------------------------
body_hx   = 62.7;    // body half length (X)  -> 125.4
body_hy   = 38.9;    // body half height (Y)  -> 77.8
body_r    = 1.5;     // body corner radius (plan view)
wall      = 2.4;     // side walls
back_wall = 2.4;
bore_x0 = -55.8;  bore_x1 = 55.8;           // stack bore in the bezel
bore_y0 = -32.0;  bore_y1 = carrier_y1 + 0.4;
glass_clr   = 0.25;  // per side, glass pocket
glass_clr_z = 0.10;
lip_overlap = 2.0;   // bezel lip over the glass edge (black border only)
lip_t       = 1.6;   // bezel front lip thickness
front_z   = glass_z0 + glass_t + glass_clr_z + lip_t;   // 9.01
bezel_rim_z = lg_z1;                                   // bezel back rim
shell_rim_z = lg_z0;                                   // shell front rim
back_in_z = carrier_b_z - rear_clear;                  // -22.0
back_z    = back_in_z - back_wall;                     // -24.4 (outer back)
wing_t    = 2.4;     // bezel front covers over the bays

// Cable bays (hooded, open at the bottom).  -X bay: ws43 USB-C #1 plug.
// +X bay: RJ45 cable (rev C/D) or RJ45 + J3 plugs (rev E, edge connectors).
bay_gap     = 0.3;   // bezel end -> bay (clearance)
bay_len_usb = 20;    // inside length, -X.  20 = right-angle USB-C plug;
                     // use ~32 for a straight plug with a short boot.
bay_len_rj  = 18;    // inside length, +X (cable bend room)
function x_out(len) = body_hx + bay_gap + len + wall;
x_out_usb = x_out(bay_len_usb);
x_out_rj  = x_out(bay_len_rj);

// -----------------------------------------------------------------------------
//  RETENTION: snap arms, press posts, backup screws
// -----------------------------------------------------------------------------
latch_xs  = [-38, 38];  // arm positions on top and bottom walls
arm_w     = 8;
arm_t     = 1.8;
ch_d      = 2.0;        // channel depth in bezel / guide outer wall
hook_d    = 1.0;        // hook protrusion
hook_h    = 2.5;        // hook length along Z (ramp)
pocket_d  = 1.2;        // catch pocket depth beyond channel floor
catch_z   = -2.0;       // Z of the hook's catch face (bezel pocket lower edge)
flex_ext  = 8;          // arm root extends this far into the shell wall
pry_len   = 2.5;        // channel continues past hook for a screwdriver tip

post_od   = 8.0;        // press posts on the M2.5 screw heads
post_id   = 5.4;        // clears an M2.5 pan / socket head
post_preload = 0.2;     // posts end this far INTO the carrier plane (clamp)

m3_backup = true;       // optional M3 x 16 backup screws (shell -> bezel)
m3_pts    = [[59.25, 25], [59.25, -25], [-59.25, 25], [-59.25, -25]];
m3_pilot  = 2.6;        // self-tapping pilot in the bezel
m3_clear  = 3.4;
m3_head_d = 6.2;
m3_seat   = 4.0;        // material under the head (shell)

// Strain relief: zip-tie bars inside each bay (for 2.5-4.8 mm ties)
tie_y     = -28;
tie_gap   = 2.2;

// Ventilation (all openings face down or open into the hooded bays)
vent_bottom = true;
vent_ends   = true;

// J3 service hatch in the shell back (rev C/D J3 position)
j3_hatch = true;
hatch_x0 = 6;  hatch_x1 = 38;  hatch_y0 = -26;  hatch_y1 = -6;

// -----------------------------------------------------------------------------
//  PIVOT INTERFACE (shared by z1mount and stand)
// -----------------------------------------------------------------------------
pin_r     = 4.0;        // pivot pins on the bay outer walls
pin_y     = 26;         // pivot axis, box frame: upper ...
pin_z     = -17;        // ... rear.  The box hangs and its back rests on pads.
cheek_t   = 5;
cheek_gap = 0.5;
pin_len   = cheek_gap + cheek_t + 0.5;
slot_r    = pin_r + 0.4;
boss_r    = pin_r + 6;
plate_t   = 4;
back_clr  = 1.5;        // box top-back edge -> plate clearance
rest_s    = -42;        // rest contact, measured down the box back from the pin
rest_len  = 14;
rest_xs   = [-48, 48];
rest_w    = 16;

tilt_deg       = 25;    // screen tilt back from vertical on the Z1
stand_tilt_deg = 25;    // ... on the table stand

// Z1 mount
vhb_w = 50; vhb_h = 20; vhb_depth = 0.4;     // locating recesses for VHB pads
mount_hook   = false;   // optional hook over a horizontal lip (ASSUMED dims)
lip_t_z1     = 3.0;     // lip thickness being hooked
hook_drop    = 6.0;

// Table stand
stand_up_p  = 92;       // pivot height above the table
foot_t      = 4;
foot_len    = 95;       // forward of the backrest
foot_back   = 12;       // behind the backrest

// =============================================================================
//  HELPERS
// =============================================================================
module rrect(x0, x1, y0, y1, r) {
    translate([x0 + r, y0 + r]) offset(r = r) square([x1 - x0 - 2*r, y1 - y0 - 2*r]);
}
module body2d(grow = 0)
    rrect(-body_hx - grow, body_hx + grow, -body_hy - grow, body_hy + grow, body_r + max(grow, 0));
module front2d()
    rrect(-x_out_usb, x_out_rj, -body_hy, body_hy, 3);
module box(x0, x1, y0, y1, z0, z1) translate([x0, y0, z0]) cube([x1 - x0, y1 - y0, z1 - z0]);
// truncated teardrop, tip toward +x in 2D (prints without support)
module teardrop2d(r) intersection() {
    hull() { circle(r); translate([r * sqrt(2), 0]) square(0.01, center = true); }
    translate([-2*r, -2*r]) square([3*r, 4*r]);
}

// =============================================================================
//  LIGHT GUIDE
// =============================================================================
module lg_aperture2d() {
    if (lightguide_source == "dxf")
        rotate([0, 0, -90]) difference() {
            hull() import(lightguide_dxf);
            import(lightguide_dxf);
        }
    else
        rrect(lg_ap_x0, lg_ap_x1, lg_ap_y0, lg_ap_y1, 0.5);
}
module lightguide() {
    difference() {
        translate([0, 0, lg_z0]) linear_extrude(lg_t) difference() {
            body2d();
            lg_aperture2d();
            for (p = screw_pts) translate(p) circle(d = post_od + 0.8);
        }
        latch_channels(lg_z0 - 1, lg_z1 + 1, false);
        if (m3_backup) for (p = m3_pts)
            translate([p[0], p[1], lg_z0 - 1]) cylinder(d = m3_clear, h = lg_t + 2);
    }
}

// channel (+ optional catch pocket) cut into the outer wall at each latch
module latch_channels(z0, z1, pockets) {
    for (lx = latch_xs, s = [1, -1]) mirror([0, s < 0 ? 1 : 0, 0]) {
        box(lx - arm_w/2 - 0.3, lx + arm_w/2 + 0.3, body_hy - ch_d, body_hy + 1, z0, z1);
        if (pockets)
            box(lx - arm_w/2 - 0.3, lx + arm_w/2 + 0.3,
                body_hy - ch_d - pocket_d, body_hy - ch_d + eps,
                catch_z, catch_z + hook_h + 0.4);
    }
}

// =============================================================================
//  BEZEL (front frame)
// =============================================================================
module bezel() {
    win_hx = glass_l/2 - lip_overlap;
    win_hy = glass_h/2 - lip_overlap;
    difference() {
        union() {
            translate([0, 0, bezel_rim_z]) linear_extrude(front_z - bezel_rim_z) body2d();
            translate([0, 0, front_z - wing_t]) linear_extrude(wing_t) front2d();
        }
        // stack bore
        translate([0, 0, bezel_rim_z - 1])
            linear_extrude(glass_z0 - bezel_rim_z + 1 + eps) rrect(bore_x0, bore_x1, bore_y0, bore_y1, 0.5);
        // glass pocket
        translate([0, 0, glass_z0])
            linear_extrude(glass_t + glass_clr_z)
                rrect(-glass_l/2 - glass_clr, glass_l/2 + glass_clr,
                      -glass_h/2 - glass_clr, glass_h/2 + glass_clr, 0.5);
        // display window with a 45 deg chamfer toward the front (finger access)
        hull() {
            translate([0, 0, glass_z0]) linear_extrude(eps + glass_t + glass_clr_z)
                rrect(-win_hx, win_hx, -win_hy, win_hy, 1);
            translate([0, 0, front_z + eps]) linear_extrude(eps)
                rrect(-win_hx - lip_t, win_hx + lip_t, -win_hy - lip_t, win_hy + lip_t, 1 + lip_t);
        }
        // ws43 USB-C #1 (and optionally #2): U-slot open to the back rim so the
        // stack drops in with the cable already plugged
        for (uy = usb2_open ? [usb1_y, usb2_y] : [usb1_y])
            box(-body_hx - 1, bore_x0 + eps, uy - usb_plug_w/2 - 0.6, uy + usb_plug_w/2 + 0.6,
                bezel_rim_z - 1, usb_axis_z + usb_plug_h/2 + 1.0);
        latch_channels(bezel_rim_z - 1, catch_z + hook_h + pry_len, true);
        if (m3_backup) for (p = m3_pts)
            translate([p[0], p[1], bezel_rim_z - 1]) cylinder(d = m3_pilot, h = 11);
    }
}

// =============================================================================
//  REAR SHELL
// =============================================================================
module bay(len) {   // built for the +X side; mirror for -X
    xo = x_out(len);
    difference() {
        union() {
            box(body_hx - 1, xo, -body_hy, body_hy, back_z, shell_rim_z);
            box(body_hx + bay_gap, xo, -body_hy, body_hy, shell_rim_z - eps, front_z - wing_t);
            // pivot pin, truncated teardrop (tip points to the print bed = -Z)
            translate([xo - eps, pin_y, pin_z]) rotate([0, 90, 0])
                linear_extrude(pin_len + eps) teardrop2d(pin_r);
        }
        // bay void: open at the bottom (cables exit downward)
        box(body_hx, xo - wall, -body_hy - 1, body_hy - wall, back_z + back_wall, front_z);
        box(body_hx - 2, body_hx + bay_gap, -body_hy - 1, body_hy + 1, shell_rim_z, front_z);
        // pin chamfer
        translate([xo + pin_len - 0.6, pin_y, pin_z]) rotate([0, 90, 0])
            difference() { cylinder(r = pin_r + 2, h = 1); cylinder(r1 = pin_r, r2 = pin_r - 1, h = 1); }
    }
    // zip-tie bar spanning the bay, tie passes between bar and back wall
    box(body_hx - 1, xo - wall + 1, tie_y - 1.5, tie_y + 1.5,
        back_z + back_wall + tie_gap, back_z + back_wall + tie_gap + 2.5);
}

module latch_arm() {   // top side, +Y
    y1 = body_hy - 0.1;  y0 = y1 - arm_t;
    tip = catch_z + hook_h;
    box(-arm_w/2, arm_w/2, y0, y1, shell_rim_z - flex_ext, tip);
    hull() {   // hook: flat catch face at catch_z, ramp to the tip
        box(-arm_w/2, arm_w/2, y0 - hook_d, y0 + eps, catch_z, catch_z + 0.3);
        box(-arm_w/2, arm_w/2, y0 - eps, y0 + eps, tip - eps, tip);
    }
}

module shell() {
    difference() {
        union() {
            // body tray
            difference() {
                translate([0, 0, back_z]) linear_extrude(shell_rim_z - back_z) body2d();
                translate([0, 0, back_z + back_wall]) linear_extrude(50) offset(delta = -wall) body2d();
            }
            bay(bay_len_rj);
            mirror([1, 0, 0]) bay(bay_len_usb);
            // press posts on the carrier screw heads
            for (p = screw_pts) translate([p[0], p[1], back_in_z - eps])
                difference() {
                    cylinder(d = post_od, h = carrier_b_z + post_preload - back_in_z + eps);
                    translate([0, 0, -1]) cylinder(d = post_id, h = 50);
                }
            // backup-screw columns
            if (m3_backup) intersection() {
                for (p = m3_pts) translate([p[0], p[1], back_z]) cylinder(d = 8, h = shell_rim_z - back_z);
                translate([0, 0, back_z - 1]) linear_extrude(50) body2d();
            }
            // snap arms
            for (lx = latch_xs, s = [1, -1]) mirror([0, s < 0 ? 1 : 0, 0]) translate([lx, 0, 0]) latch_arm();
        }
        // slits that free the arm roots
        for (lx = latch_xs, s = [1, -1]) mirror([0, s < 0 ? 1 : 0, 0]) for (sx = [-1, 1])
            translate([lx + sx * (arm_w/2 + 0.3), 0, 0])
                box(-0.3, 0.3, body_hy - wall - 0.5, body_hy + 1, shell_rim_z - flex_ext, shell_rim_z + 1);
        // RJ45 cable slot through the +X end wall, open to the rim so the shell
        // goes on with the cable already plugged
        box(body_hx - wall - 1, body_hx + 2, rj45_y - 7, rj45_y + 7,
            carrier_b_z - rear_clear + 1.0, shell_rim_z + 1);
        if (m3_backup) for (p = m3_pts) {
            translate([p[0], p[1], back_z - 1]) cylinder(d = m3_clear, h = 50);
            translate([p[0], p[1], back_z - 1]) cylinder(d = m3_head_d, h = (shell_rim_z - m3_seat) - back_z + 1);
        }
        if (j3_hatch) j3_hatch_cut();
        if (vent_bottom)
            for (vx = [-24 : 12 : 24])
                box(vx - 1.1, vx + 1.1, -body_hy - 1, -body_hy + wall + 1, back_in_z + 2, shell_rim_z - 3);
        if (vent_ends)    // into the hooded bays only
            for (sx = [-1, 1], vy = [31.2, -34.6], vz = [-20, -16, -12])
                translate([sx * (body_hx - wall/2), 0, 0])
                    box(-wall, wall, vy, vy + 3.4, vz - 1, vz + 1);
    }
}

module j3_hatch_cut() box(hatch_x0, hatch_x1, hatch_y0, hatch_y1, back_z - 1, back_in_z + 1);

// press-in service cover for the J3 hatch (prints flat, outside face down)
module j3cover() {
    c = 0.2;
    w = hatch_x1 - hatch_x0 - 2*c;  h = hatch_y1 - hatch_y0 - 2*c;
    difference() {
        union() {
            translate([-w/2, -h/2, 0]) cube([w, h, back_wall]);
            for (sx = [-1, 1]) translate([sx * (w/2 - 0.6), 0, 0]) {
                // spring tongue + catch bump that clicks behind the wall
                translate([-0.6, -4, back_wall - eps]) cube([1.2, 8, 2.4]);
                hull() {
                    translate([sx > 0 ? 0.6 : -0.6 - eps, -4, back_wall + 0.2]) cube([eps, 8, 1.0]);
                    translate([sx > 0 ? 0.6 : -1.2, -4, back_wall + 0.3]) cube([0.6, 8, 0.4]);
                }
            }
        }
        // finger-nail notch
        translate([0, -h/2, 0]) cube([8, 3, 2.0], center = true);
    }
}

// =============================================================================
//  PIVOT CRADLE (Z1 mount and stand share this)
// =============================================================================
// Box-frame point (Y,Z) -> (fwd, up) in the cradle plane, for tilt t.
function dzb() = back_z - pin_z;                         // box back, rel. pivot
function s_top() = body_hy - pin_y;
function f_p(t) = plate_t + back_clr - dzb() * cos(t) + s_top() * sin(t);
function P(s, dz, t, up_p) = [f_p(t) + dz * cos(t) - s * sin(t), up_p + s * cos(t) + dz * sin(t)];

module rest_pad2d(t, up_p) {
    a = P(rest_s - rest_len/2, dzb(), t, up_p);
    b = P(rest_s + rest_len/2, dzb(), t, up_p);
    // 45 deg underside so the stand version prints without support
    polygon([[plate_t - eps, a[1] - (a[0] - plate_t)], a, b, [plate_t - eps, b[1]]]);
}
module cheek2d(t, up_p, stand = false) {
    fp = f_p(t);
    difference() {
        hull() {
            translate([0, up_p - 26]) square([plate_t, 26 + boss_r]);
            translate([fp, up_p]) circle(boss_r);
            if (stand) { square([plate_t, up_p]); square([foot_len * 0.55, foot_t]); }
        }
        hull() { translate([fp, up_p]) circle(slot_r); translate([fp, up_p + 60]) circle(slot_r); }
        if (stand)   // lightening window
            offset(r = 3) offset(delta = -10) hull() {
                square([plate_t, up_p - 20]); square([foot_len * 0.55, foot_t]);
                translate([fp, up_p - 20]) square(0.1);
            }
    }
}
// place 2D (fwd, up) as a plate of thickness h at X = x0..x0+h, machine frame
module in_plane(x0, h) translate([x0, 0, 0]) mirror([0, 1, 0]) rotate([90, 0, 90]) linear_extrude(h) children();

module cradle(t, up_p, stand = false) {
    xl = -x_out_usb - cheek_gap - cheek_t;
    xr =  x_out_rj  + cheek_gap;
    lo = P(rest_s - rest_len/2, dzb(), t, up_p);
    plate_bot = stand ? 0 : lo[1] - (lo[0] - plate_t) - 3;
    plate_top = up_p + boss_r + 2;
    // plate / backrest
    difference() {
        box(xl, xr + cheek_t, -plate_t, 0, plate_bot, plate_top);
        if (!stand) for (sx = [-1, 1])   // VHB locating recesses on the back
            box(sx * 45 - vhb_w/2, sx * 45 + vhb_w/2, -vhb_depth, 1,
                (plate_bot + plate_top)/2 - vhb_h/2, (plate_bot + plate_top)/2 + vhb_h/2);
    }
    in_plane(xl, cheek_t) cheek2d(t, up_p, stand);
    in_plane(xr, cheek_t) cheek2d(t, up_p, stand);
    for (rx = rest_xs) in_plane(rx - rest_w/2, rest_w) rest_pad2d(t, up_p);
    if (stand)
        box(xl, xr + cheek_t, -foot_len, foot_back, 0, foot_t);
    if (mount_hook && !stand)   // hooks back over a horizontal lip at the plate top
        translate([0, 0, plate_top]) {
            box(-40, 40, -plate_t, lip_t_z1 + 2.5, -eps, 2.5);
            box(-40, 40, lip_t_z1, lip_t_z1 + 2.5, -hook_drop, 2.5);
        }
}
function cradle_up_p(t) = let(lo = P(rest_s - rest_len/2, dzb(), t, 0)) -(lo[1] - (lo[0] - plate_t)) + 3;

// box -> machine transform for tilt t
module place_box(t, up_p) {
    c = cos(t); s = sin(t);
    translate([0, -f_p(t), up_p])
        multmatrix([[1, 0, 0, 0], [0, s, -c, 0], [0, c, s, 0], [0, 0, 0, 1]])
            translate([0, -pin_y, -pin_z]) children();
}

module z1mount()  cradle(tilt_deg, cradle_up_p(tilt_deg), false);
module stand()    cradle(stand_tilt_deg, stand_up_p, true);

module box_parts() {
    color("dimgray") bezel();
    color("white", 0.6) lightguide();
    color("gray") shell();
    if (j3_hatch) color("gray") translate([(hatch_x0 + hatch_x1)/2, (hatch_y0 + hatch_y1)/2, back_z]) j3cover();
    // stand-in for the ws43 stack (preview only)
    %translate([0, 0, glass_z0]) linear_extrude(glass_t) square([glass_l, glass_h], center = true);
    %translate([pcb_x0, -30, carrier_b_z]) cube([pcb_x1 - pcb_x0, 60, glass_z0 - carrier_b_z]);
}

// =============================================================================
//  PART SELECTOR (export orientations = print orientations)
// =============================================================================
if (part == "bezel")       translate([0, 0, front_z]) rotate([180, 0, 0]) bezel();     // face down
else if (part == "lightguide") translate([0, 0, -lg_z0]) lightguide();
else if (part == "shell")  translate([0, 0, -back_z]) shell();                          // back down
else if (part == "j3cover") j3cover();                                                  // outside down
else if (part == "z1mount") rotate([-90, 0, 0]) z1mount();                              // back (VHB) face down
else if (part == "stand")  stand();                                                     // foot down
else if (part == "assembly") {
    z1mount();
    place_box(tilt_deg, cradle_up_p(tilt_deg)) box_parts();
}
else if (part == "stand_assembly") {
    stand();
    place_box(stand_tilt_deg, stand_up_p) box_parts();
}
else if (part == "exploded") {
    translate([0, 0, 30]) bezel();
    translate([0, 0, 15]) lightguide();
    shell();
}
