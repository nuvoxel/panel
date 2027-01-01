# Shelf boards

KiCad 10 projects with the files to order each board. One of each has
been built and works on the bench, and four bay boards work in one chain. A full
chain of 12 has **not been tried yet**, so treat them as prototypes.

| Board | Size | What it is |
|---|---|---|
| [Bay board r1.0](bay/) | 98 × 32 × 1.6 mm | STM32F103 with a PN5180 NFC reader, two distance and two color sensors, CAN in and out, and a Qwiic socket. The files call it "bay card" |
| [NFC loop board v1.5](nfc-loop/) | 167 × 114 × 1.6 mm | A bare board: the 13.56 MHz antenna. Plugs into the slot on the bay board |
| [J7 breakout r1.0](j7-breakout/) | 70 × 29.5 mm | Plugs onto J7 on the backbox. 5 V in, two chains of up to 12 bay boards, LED data out |

| Bay board | NFC loop board | J7 breakout |
|---|---|---|
| ![Bay board](bay/render.jpg) | ![NFC loop board](nfc-loop/render.jpg) | ![J7 breakout](j7-breakout/render.jpg) |

The loop board's edge connector has the shape of a PCI Express card's.
**Never plug it into a computer.**

## Order them yourself

The files in each `order/` folder are in JLCPCB's format. All three boards are
two layers.

| Board | Gerbers | Parts list | Placement |
|---|---|---|---|
| Bay board | [zip](bay/order/bay-card-r1.0-gerbers.zip) | [csv](bay/order/bay-card-r1.0-jlc-parts.csv) | [csv](bay/order/bay-card-r1.0-jlc-placement.csv) |
| NFC loop board | [zip](nfc-loop/order/shelf-loop-v1.5-gerbers.zip) | None: no parts | None |
| J7 breakout | [zip](j7-breakout/order/j7-breakout-r1.0-gerbers.zip) | [csv](j7-breakout/order/j7-breakout-r1.0-jlc-parts.csv) | [csv](j7-breakout/order/j7-breakout-r1.0-jlc-placement.csv) |

Schematics as PDFs: [bay board](bay/bay-card.pdf),
[loop board](nfc-loop/loop-board.pdf), [J7 breakout](j7-breakout/j7-breakout.pdf).

Checked on 2026-12-27 with KiCad 10.0.9: the design-rule and electrical checks
report no errors, each board matches its schematic, and the gerbers match the
board files. That does not show that the circuits work. On the bay board, values
marked `*` in the schematic belong to the antenna circuit and may change once a
real loop has been measured.

## The bay cable

Six pins, JST PH, 2 mm pitch, wired straight (pin 1 to pin 1):

| 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|
| GND | +5 V | CANH | CANL | DIO | CLK |

DIO and CLK are for programming a blank board through the cable.

**The cables do not come with the boards.** They are in each board's BOM as `CABLE1`
and `CABLE2`, but not in the JLCPCB files, so order them separately: one 25 cm cable
from each bay board to the next, one 60 cm cable from the breakout per chain, and the
LED data cable.

The connector and the status lights are due to change: see
[what we want in the next revision](NEXT-REV.md).

## The fourth board

The controller's carrier board has its own repository, because the NuVoxel
Panel and the in-wall keypad use it too:
[nuvoxel/poe-backbox](https://github.com/nuvoxel/poe-backbox). J7 is described
pin by pin in its
[PINOUT.md](https://github.com/nuvoxel/poe-backbox/blob/main/docs/PINOUT.md#j7-gpio-header).
J7 has no key, so check that pin 1 lines up before you apply power.

## Buy them built

See [Get the boards](../README.md#get-the-boards).
