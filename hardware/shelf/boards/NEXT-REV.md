# For the next revision

What bench work with the r1.0 boards has shown. Nothing here is designed yet.

## Bay board, and the chain sockets on the breakout

**Replace the PH 2.0 bus connector** (J1 and J2 on the bay board, J3 and J4 on the
breakout). It is hard to plug and unplug, and hard to tell whether it is fully in.
The new one should:

- latch, and click when it is in
- come out without pulling on the wires
- be keyed, and be sold as ready-made straight cables, pin 1 to pin 1
- carry the current of a full chain of 12 boards
- make BUS IN and BUS OUT impossible to mix up, or at least easy to tell apart

**Option: RJ45**, with standard straight patch cables. It clicks, it is easy to see and
feel that it is in, cables of any length are cheap, and there is room for it behind the
spools. IN goes on the left edge of the bay board and OUT on the right edge, facing
sideways, so a short patch cable runs from bay to bay. Sockets cost about $0.25 to $0.30
each instead of $0.04; cables cost about the same as now.

Proposed pins, not checked on a real board yet:

| Pins (one twisted pair each) | Carries |
|---|---|
| 1, 2 | Supply on both (5 V now, 24 V proposed) |
| 3, 6 | DIO, CLK |
| 4, 5 | CANH, CANL |
| 7, 8 | GND on both |

An Ethernet port ties the two wires of a pair together, so each pair here holds either
one supply or two signals, never the supply and GND. That keeps a mix-up from shorting the
supply. It does not protect against passive PoE, which puts 24 V or 48 V on the wires.

To check before drawing it:

- the jack has no transformer in it, and its rating covers half of a chain's 2 A per pin
- the voltage left at the 12th board at the voltage chosen, through real patch cables (thin ones lose more)
- programming still works with DIO and CLK sharing a pair, at the longest cable
- what a real Ethernet or PoE port does to a board, and the other way round
- another color than the backbox's Ethernet jack, marked "NOT ETHERNET"
- where the jacks go, clear of the snap clips, the sensors and the loop board

Other options:

| Connector | Pitch | Amps per pin | Locks | Ready-made 6-pin cable |
|---|---|---|---|---|
| **Molex CLIK-Mate 2.0** | 2.0 mm | 3 | Check on the 2.0 mm part | Yes: 150, 300 and 600 mm |
| Molex Micro-Lock Plus 2.0 | 2.0 mm | about 3.4 | Yes, with a click | Not confirmed for 6 pins |
| JST PA | 2.0 mm | 3 with 22 AWG wire | Yes | Not found; needs crimping |
| Molex Micro-Fit 3.0 | 3.0 mm, two rows | 5 or more | Yes | Yes, 300 mm. Much bigger on the board |

Ratings are from distributors and Molex. Less suitable: USB-C (somebody will plug in a
charger), RJ12 (phone cables are often reversed), flex cables, board-to-board bridges and
card edges (weak latches, or they need exact spacing).

The cables belong in each board's BOM, and should be ordered with the boards.

**Option: send a higher voltage down the chain, and make 5 V on each board.** Not
decided. The r1.0 boards are 5 V only: never feed them more.

At 5 V a full chain can draw its fuse's 2 A (10 W), and every plug and wire on the way takes
some of the voltage. The same 10 W, with a converter that is 90% efficient:

| Supply | Amps in the cable | Voltage lost, as a share of the supply |
|---|---|---|
| 5 V | 2.0 | the reference |
| 12 V | 0.93 | about 1/5 |
| 24 V | 0.46 | about 1/20 |

One way: a 24 V supply, and boards that take 9 to 36 V, so 12 V works too.

- A small step-down converter to 5 V on each bay board. The 3.3 V regulator and the NFC
  reader stay on that 5 V.
- Keep the converter and its coil away from the loop connector, and check that it does not
  shorten the NFC reading distance.
- A step-down converter on the breakout as well: it feeds the panel, which needs 5 V.
- Input protection, fuses and capacitors rated for the new voltage, on every board.
- A fault in a converter must not put the supply voltage on the 5 V parts.
- DIO, CLK, CANH and CANL must survive touching the supply in a bad cable.
- The LED tape: keep it on its own 5 V supply, or use a 24 V type with one LED per pixel at
  60 per meter (WS2815, 24 V), on its own fused wires from the same supply.
- Old and new boards must not fit on one chain. A different connector sees to that.
- Measure what a bay board really draws, idle and reading a tag, before choosing parts.

**Show what state a board is in.** Now there is one red light, and the board's own
firmware drives it. So a blank board, a board with no power and a board being
programmed all look the same: dark.

| State | What should show it |
|---|---|
| Has 5 V, has 3.3 V | A power light on the 3.3 V rail that needs no firmware. Perhaps one on 5 V too, to tell a bad cable from a bad regulator |
| Not programmed | A light that is on by default and that the firmware turns off, so a blank chip shows it by itself |
| Being programmed | Activity on the programming wires, or the board before it blinking its light |
| Running, not connected to the shelf | The status light, as now: one short flash a second |
| Connected, all well | The status light, as now: steady |
| Something on it does not work | The status light, as now: fast flicker |

Use different colors, and print what each light means on the board.

**Add test points** for DIO and CLK, in and out, beside the ones for 5 V, 3.3 V, CANH and CANL.
A board that cannot be programmed is hard to diagnose without them.

## Breakout

**Protect CANH and CANL** against surges, as the bay board does. The breakout has
nothing there now, and cables do get plugged in with the power on.
