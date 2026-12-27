# NuVoxel Panel enclosure

A printed, snap-together box for the **ws43 stack**: the Waveshare
ESP32-P4-WIFI6-Touch-LCD-4.3 on the backbox-poe carrier
([nuvoxel/poe-backbox](https://github.com/nuvoxel/poe-backbox)). It hangs on the front
of a Makera Z1 Pro base, or sits on the table stand. One parametric OpenSCAD
source, `filla-panel-enclosure.scad`. Use `-D 'part="…"'` to pick a part.

```
./build.sh            # or: make        -> stl/filla-panel-<part>.stl
openscad -D 'part="assembly"' filla-panel-enclosure.scad         # preview on the Z1 mount
openscad -D 'part="stand_assembly"' filla-panel-enclosure.scad   # preview on the stand
```

The light-guide aperture is imported from `cad/ws43stack-v21-lightguide.dxf`, a
copy of the Keypad's ws43 light-guide outline, kept here so this repo stands alone. If it is missing, set
`lightguide_source="param"`.

The box and the table stand are machine-independent. The Z1 mount (`z1mount`) is
the mount for the first machine adapter, the Makera Z1; a mount for another
machine is another tilt plate with the same pivot cheeks and rest pads.

## Parts

| STL | Qty | Bounding box (mm, as printed) | Notes |
|---|---|---|---|
| `filla-panel-bezel.stl` | 1 | 168.8 × 77.8 × 15.0 | Front frame. It holds the cover glass behind a 2 mm lip and has the U-slot for ws43 USB-C #1. Its "wings" are the front covers of the two cable bays. |
| `filla-panel-lightguide.stl` | 1 | 125.4 × 77.8 × 3.0 | Halo ring, clamped between the bezel and the shell. |
| `filla-panel-shell.stl` | 1 | 180.8 × 77.8 × 31.0 (incl. pivot pins) | Rear shell. It has 4 snap arms, 4 press posts, the cable bays with zip-tie bars, the pivot pins, the J3 hatch and M3 backup columns. |
| `filla-panel-j3cover.stl` | 1 | 32.8 × 19.6 × 4.8 | Press-in plug for the J3 service hatch. |
| `filla-panel-z1mount.stl` | 1 | 179.8 × 90.2 × 31.7 | Tilt plate for the Z1 front base (VHB), with pivot cheeks and two rest pads. |
| `filla-panel-stand.stl` | 1 | 179.8 × 107 × 104 | Table stand. It has the same cheeks, slots and rest pads as the Z1 mount. |

Assembled box: **168.8 W × 77.8 H × 33.4 D** (front lip to back), plus 6 mm
pivot pins on each end. The 4.3" panel runs landscape.

Hardware: 4 × zip ties (2.5–4.8 mm wide), 2 × VHB pads (about 50 × 20 mm, e.g.
3M 5952). Optional: 4 × M3 × 16 screws (socket or pan head) as backup to the
snaps. The 4 × M2.5 screws that hold the carrier to the ws43 stay where they are.

## Layout and how it works

- **Stack location.** The box frame matches the mmkeypad v21 case and the
  Waveshare STEP, rotated to landscape. X is the long axis, Y is up, Z points
  toward the operator. Z = 0 is the back of the ws43 PCB. The glass is
  sandwiched between the bezel lip and four hollow **press posts** in the shell.
  The posts bear on the carrier's B face around the four M2.5 screw heads, and
  each has 0.2 mm of preload (`post_preload`).
- **Halo.** The carrier's side-emitting SK6812s light the guide's inner edge,
  just as in mmkeypad. The inner edge is the mmkeypad DXF aperture. The outline
  is grown to this box, so the halo shows as a 3 mm glowing band in the seam
  between bezel and shell, along the top and bottom. At the ends the band is
  hidden inside the cable bays. Print the guide in clear or natural PETG.
- **Snap fit.** Four cantilever arms on the shell, two on the top wall and two on
  the bottom, run forward through notches in the guide. They sit flush in channels
  in the bezel wall, and each 1 mm hook clicks into a pocket. To open the box, put
  a small screwdriver into the 2.5 mm pry gap past each hook and lever the arm
  out. Optional M3 backup: screws go in from the back through counterbored
  columns and the guide, into pilot holes in the bezel end walls.
- **Cables, chips and dust.** Both cables leave through **hooded bays** at the
  two ends. Each bay is closed at the top, front, end and back, and open only at
  the bottom, so chips falling from above cannot get in.
  - **−X bay: ws43 USB-C #1** (P4 HS OTG, the host link to the Z1). The bezel
    end wall has a U-slot that is open to the rim. Plug the cable into the stack
    first, then drop the stack into the bezel. The bay is 20 mm long, which suits
    a **90° side-angle USB-C plug** with the cable heading down. Set
    `bay_len_usb≈32` for a straight plug with a short boot. `usb2_open=true` also
    opens USB-C #2 (UART).
  - **+X bay: RJ45 (PoE).** On rev C/D the jack's mouth faces +X in the middle
    of the carrier. The plug and boot lie behind the carrier, and the cable leaves
    through a slot in the shell end wall that is open to the rim. That means the
    shell goes on and comes off with the cable still plugged in. The bay gives the
    cable room to bend down. You reach the latch only with the shell off (that
    was already true on the bench: BRINGUP-LOG-revC).
  - **Strain relief.** Each bay has a zip-tie bar on its back wall, 10 mm above
    the bottom opening.
  - Nothing on the top or front of the box opens, and the bezel/guide/shell
    seam is closed.
- **J3 (carrier console USB-C).** A 32 × 20 mm hatch in the shell back sits over
  the rev-C/D J3, closed by `j3cover`. Rev-C J3 cannot seat any plug
  (BRINGUP-LOG-revC). On rev-E, J3 moves to the +X edge and lands in the RJ45
  bay. Then set `j3_hatch=false`.
- **Ventilation.** Thermal assumption: about 3–4 W typical and about 6 W worst
  case. That covers the ws43 with backlight, the PHY, DP9900 conversion loss and
  a halo held to the firmware cap. On those figures, natural convection off the
  roughly 280 cm² box surface gives about 15–25 K rise over ambient. That is fine
  in PETG or ASA. Openings: 5 small slots in the **bottom** wall, plus slots in
  both end walls that open **into the hooded bays** (intake low, exhaust high).
  No vent faces up or forward. If it runs hot (for example with an uncapped halo
  and no module, see REVE #4), put in a quieter halo profile before adding vents.
- **Mounting (after bitcue).** Each bay's outer wall carries a pivot pin, Ø8
  truncated teardrop, at box (Y 26, Z −17), near the top-back corner. The pins
  drop into upward-open slots in the cheeks of the Z1 mount or the stand. The box
  hangs from the pins. Its center of mass is in front of and below the pivot, so
  gravity swings the bottom back onto two **rest pads** angled to match
  `tilt_deg`. Touching the screen pushes it harder onto the pads, so it does not
  wobble. To change the angle, set `tilt_deg` / `stand_tilt_deg` and reprint the
  mount; the pivot reach and pad geometry are computed from it. Default 25°: the
  screen faces up toward a standing operator.

## Print settings

| Part | Material | Orientation (as exported) | Supports | Notes |
|---|---|---|---|---|
| bezel | PETG or ASA, black | face down | none | 0.2 mm layers, 3 walls. The catch pockets and USB slot top bridge ≤14 mm. |
| lightguide | **clear/natural PETG** | flat | none | 100% infill, or 5+ walls with aligned infill, for even glow. |
| shell | PETG or ASA | back down | none | The pin teardrops point at the bed. The zip-tie bars bridge 18–20 mm. 4 walls around the arms. |
| j3cover | PETG | outside face down | none | |
| z1mount | PETG or ASA | VHB face down | none | The cheek slots bridge about 9 mm at the top. |
| stand | PETG or ASA | foot down | none | The rest pads have 45° undersides. |

Use ASA if the Z1 sits in a warm or sunny spot. Avoid PLA: the box sits a few
degrees above ambient around the clock, and the snap arms creep in PLA.

## Assembly

1. Route the USB-C (#1) cable up through the −X bay bottom and the RJ45 cable up
   through the +X bay bottom. Plug both into the stack.
2. Lay the bezel face down. Drop the stack in, glass first, with the USB plug
   leaving through the U-slot. Lay the light guide on the bezel rim; its notches
   line up with the bezel's arm channels.
3. Lower the shell straight on from behind. The RJ45 cable goes into the
   end-wall slot, and the four arms go down the channels until they click.
   Optionally add the 4 × M3 × 16 screws from the back.
4. Zip-tie each cable to the bar in its bay. Press in `j3cover`.
5. **Z1:** clean the base front with IPA. Stick the mount with VHB, level and
   centerd, with its plate bottom at the height you want. Hook the box's pins
   into the cheek slots and let it settle back onto the rest pads.
   **Desk:** do the same on the stand.

## ASSUMED DIMENSIONS — MEASURE ON THE Z1

| What | Assumed | Where it matters (variable) |
|---|---|---|
| Z1 base front: flat, vertical area for the plate | ≥ 180 × 90 mm flat, no handle recess behind the VHB pads | `z1mount` plate size, `vhb_*` |
| Base front surface finish | smooth plastic that takes VHB | if textured, use thicker foam VHB, or screws if Makera allows |
| Mount height on the base | anywhere. The box hangs 16 mm above the plate bottom and reaches **69 mm** in front of the base face at 25° | `tilt_deg`, `rest_s` |
| Clearance to the door / enclosure lid swing | the lid and door must clear 69 mm forward of the base face over the box's height | move the plate down, or reduce `tilt_deg` |
| Table clearance below the base front | box bottom ≥ 16 mm above plate bottom | none (set plate height) |
| Front lip of the base (only if `mount_hook=true`) | horizontal lip 3.0 mm thick, hook drop 6 mm | `lip_t_z1`, `hook_drop`. **Not measured, off by default.** bitcue uses VHB only. |
| Where the Z1's USB serial port is, and cable run length | below/behind the base front | cable choice only |
| Cable sizes | RJ45 patch cable ≤ 6 mm OD with a ≤ 14 mm boot; 90° side-angle USB-C plug head ≤ 18 mm | `bay_len_rj`, `bay_len_usb`, slot widths |

Stack values that are **assumed**, not measured. Check them in the first print:

| What | Assumed | Variable |
|---|---|---|
| RJ45 (HY931147C) height above carrier B face | 15.0 mm (CAD bbox 18.2 including pins) | `rj45_h`, `rear_clear` |
| RJ45 plug axis above carrier B face | 7.0 mm | `rj45_axis_dz` |
| Sandwich gap | 4.10 mm measured (WS43_MECH also quotes 4.45 boss height) | `gap_b2b` |
| Free carrier B face under the press posts (Ø8 at the 4 screws) | no parts within 4 mm of the screw centers. The nearest halo LEDs clear by about 1.2 mm on the south edge; other edges are not checked. | `post_od`, `screw_pts` |
| Carrier outline | rev-D / trimmed rev-C (Y −30…+32.3). Untrimmed rev-C needs `carrier_y1=34`. | `carrier_y1` |

## Stack source

- The NuVoxel Keypad's backbox-poe carrier notes (WS43_MECH, DESIGN, REVD and
  REVE, plus the rev-C bring-up log; not yet public) for the J2/J3 face planes and bodies.
- `backbox-poe.kicad_pcb` footprint positions (rev C): J2 at (112.27, 80.45),
  J3 at (106.39, 65.25), M1, and the H1–H4 holes.
- Per-body boxes in `Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3.step` (cm). Glass is
  114.4 × 66.8 × 1.0, centerd. PCB/LCD is 102.5 × 60, offset −2.55 in X.
  USB-C #1/#2 sit at the −X edge, Y ∓8.6.
- The Keypad's ws43stack-v21 enclosure models (Z stack, guide plane
  −5.98…−8.98) and `cad/ws43stack-v21-lightguide.dxf` (guide aperture).

## Open items

- **Rev-E carrier** (connector bank moved to the board edge). The RJ45 and J3
  plugs would stick out into the +X bay. The RJ45 plug top (about Z −8.7) is
  0.3 mm proud of the guide back face at the +X end. Notch the guide or lower
  `rj45_axis_dz` once rev-E is placed. J3 then uses the bay instead of the hatch.
- The halo is not visible at the two ends, which sit inside the bays.
- The tilt angle is fixed per print. Add a second rest-pad set if you want two
  angles from one mount.

## Credit

The concept (a front frame snapped onto a shell, a tilt plate taped to the Z1's
front base, and a table stand on the same pivot) follows **JourneyOnLabs/bitcue**'s
housing (github.com/JourneyOnLabs/bitcue, docs/housing). This is an
independent design: none of bitcue's model files were downloaded or copied. They
are sold on Printables and Cults3D; please support the author. The stack
dimensions and the halo light guide come from the NuVoxel Keypad's
ws43stack-v21 case and light guide and the backbox-poe CAD.
