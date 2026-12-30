# Build steps

For a two-bay shelf. For more bays, repeat the per-bay steps; the counts are in
[PARTS.md](PARTS.md). The same steps, with a 3D view, will be on the project's page on nuvoxel.com.

> [!NOTE]
> Nobody has built one of these yet. The boards have not been tested, the display case
> has not been test printed, and there is no firmware, so a build stops at step 11.

## 1. Print and join the rack modules

**Parts:** Rack module, double box (KR_Design); Rack screw, printed (KR_Design) × 4

Print the rack from KR_Design's page, one double box for each bay, and join them with its printed screws. Follow the instructions there.

## 2. Close the open end

**Parts:** Rack end wall (KR_Design); Rack screw, printed (KR_Design) × 4

Screw the end wall onto the open side of the last module.

> **Note:** How the screws split between these two steps is a guess. Go by the rack's own instructions.

## 3. Clip on the bay boards

**Parts:** NuVoxel bay board r1.0, assembled; Snap clip, printed

**Print:** [snap-clip.stl](../printed/snap-clip.stl)

Hold a board against the back of each bay, sensors facing in, with its slots over the two lower arms of the X. Push a snap clip through the slots on each side until it hooks behind the arm.

## 4. Click in the loop stands

**Parts:** Loop stand, printed

**Print:** [loop-stand-tall.stl](../printed/loop-stand-tall.stl), [loop-stand-low.stl](../printed/loop-stand-low.stl)

The foot goes into the gap in the floor of each bay. Put the two rear catches in first, then press the front down until it clicks under the pad.

> **Tip:** Print the low version for every bay if the rack sits on a flat surface.

## 5. Fit the loop boards

**Parts:** NuVoxel NFC loop board v1.5

**Tools:** Side cutters

Lower a loop board into the groove of each stand, then slide it back about 9 mm so its tail plugs into the socket on the bay board. Push a short piece of 1.75 mm filament through the two holes in each stand to keep it from creeping out, and trim the ends.

## 6. Link the bays

**Parts:** Bay-to-bay cable, 6-pin JST PH, 25 cm

Run a bay-to-bay cable from BUS OUT on each bay board to BUS IN on the next one. The last BUS OUT stays empty.

## 7. Put the display in its case

**Parts:** Display case, printed; Touch panel, Waveshare ESP32-P4 4.3 inch; NuVoxel panel board (PoE backbox), assembled; NuVoxel J7 breakout r1.0, assembled; M2.5 spacer washer, 1 mm thick; M2.5 x 6 mm socket head screw

**Tools:** 2 mm hex key

**Print:** [display-case.stl](../printed/display-case.stl)

Lay the case face down and lower the touch panel in, glass first. Put a spacer on each of the four posts, press the panel board on, and fit the four 6 mm screws. Then push the breakout straight onto J7, with its sockets pointing to the bottom of the case.

## 8. Plug in the wires and add the hanger

**Parts:** Display hanger, printed; Panel-to-shelf cable, 6-pin JST PH, 60 cm; LED data cable, 2-pin JST PH, 100 cm; Panel and boards power supply, 5 V 4 A, right-angle plug; M2.5 x 8 mm socket head screw × 4; Cable tie, small × 3

**Tools:** 2 mm hex key, Side cutters

**Print:** [display-hanger.stl](../printed/display-hanger.stl)

Plug the panel-to-shelf cable into CHAIN A, the LED data cable into LED DATA and the right-angle power plug into the breakout. Leave the supply out of the wall. Lead all three wires up beside the screen and into the channel in the hanger, then screw the hanger to the case with four 8 mm screws. Hold the wires in the channel with three cable ties.

## 9. Close it and hang it on the rack

**Parts:** Display back cover, printed; M2.5 x 8 mm socket head screw × 4

**Tools:** 2 mm hex key

**Print:** [display-back-cover.stl](../printed/display-back-cover.stl)

Fit the back cover with two 8 mm screws through the back and two through the top. Check that no wire is pinched. Then lower the unit until its three round hooks sit flush in the pockets on top of the left wall, and plug the panel-to-shelf cable into BUS IN on the first bay board.

## 10. Wire and stick on the LED tape

**Parts:** WS2812B LED tape, 5 V, 60 per meter, 10 mm wide; DC jack to screw terminals, 2.1 mm; Cable tie, small × 3

**Tools:** Soldering iron, Solder, Side cutters

At the input end of the tape, solder the data wire to DIN and its ground wire to GND. Solder two more wires, about 30 cm long, from 5V and GND on the tape to the + and - screw terminals of the jack. Stick the tape along the front edge of the floor, below the spools, with its arrows pointing away from the input end. Stand the jack at the back left corner, run the power wires and the data wire together along the left side of the base, and tie them down.

> **Warning:** Go by the socket labels and a multimeter, not by wire colors. On some ready-made cables the ground wire is red.

## 11. Check for shorts, then power up

**Parts:** LED tape power supply, 5 V 4 A

**Tools:** Multimeter

Measure between 5 V and ground with the multimeter, on the breakout and on the tape. If neither is shorted, plug in both supplies, the one for the panel first.

> **Warning:** Use 5 V supplies only.

> **Note:** The firmware is not written yet, so for now this is where the build stops.

## 12. Teach it the slots

Once there is firmware: store each sensor's reading with the slots empty, then again with a spool in each. Pull the spools out one at a time and check that the right slot reacts and the right tag is read.
