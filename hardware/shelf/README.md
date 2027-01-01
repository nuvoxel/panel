# NuVoxel Shelf

A filament rack that reads the NFC tag on each spool, senses which slots are
full and lights up the one you want. Each bay holds two spools, and one touch
panel runs up to 12 bays.

![Two bays with the touch panel on the left](docs/shelf.jpg)

> [!WARNING]
> **This is a prototype.** One of each board (bay board r1.0, loop board v1.5 and
> J7 breakout r1.0) has been built and works on the bench: it reads tags and senses
> spools. Four bays in one chain work in a rack; a full chain of 12 has not been
> tried yet, and the display case has not been test printed.

The firmware is the [NuVoxel Panel's](../../README.md), in this repository: a Panel
finds the shelf when the breakout has its 5 V, and programs the bay boards itself.

## How it fits together

- **Each bay** has a **bay board** at the back, with an NFC reader and a
  distance and a color sensor for each of its two slots. A **loop board**
  stands between the two spools and is the antenna for both.
- **Bay boards chain together** with a 6-pin cable that carries 5 V and CAN.
- **The controller** is a Waveshare 4.3 inch ESP32-P4 touch display on the
  **[NuVoxel PoE backbox board](https://github.com/nuvoxel/poe-backbox)**. The
  NuVoxel Panel and the in-wall keypad use the same pair.
- **The J7 breakout** plugs onto J7 on the backbox board. It takes in 5 V and
  has the sockets for the bays and the lights.
- **The rack** is [KR_Design's Vertical Filament Storage Shelf](https://makerworld.com/en/models/1282620).
  Print it from its MakerWorld page; its files are not ours to share.

## Get the boards

| Board | You need | NuVoxel shop | Design files |
|---|---|---|---|
| PoE panel board (the backbox) | 1 per shelf | [Buy](https://shop.nuvoxel.com/products/nuvoxel-poe-panel-board) | [nuvoxel/poe-backbox](https://github.com/nuvoxel/poe-backbox) |
| Waveshare ESP32-P4 4.3 inch display | 1 per shelf | [Buy](https://shop.nuvoxel.com/products/waveshare-esp32-p4-wifi6-touch-lcd-4-3) | Made by Waveshare |
| Bay board r1.0 | 1 per bay | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-bay-board), on backorder | [boards/bay](boards/bay) |
| NFC loop board v1.5 | 1 per bay | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-nfc-loop-board), on backorder | [boards/nfc-loop](boards/nfc-loop) |
| J7 breakout r1.0 | 1 per shelf | [Shop](https://shop.nuvoxel.com/products/nuvoxel-j7-breakout), on backorder | [boards/j7-breakout](boards/j7-breakout) |

Boards on backorder ship once the first ones have arrived and passed testing.
There is no ship date yet.
There is also a [2-bay kit](https://shop.nuvoxel.com/products/nuvoxel-shelf-2-bay-kit) with all the electronics,
and an [add-a-bay kit](https://shop.nuvoxel.com/products/nuvoxel-shelf-add-a-bay-kit), both on backorder.
Cables, power supplies and hardware are in the [parts list](docs/PARTS.md).

## Build it

1. Read the [parts list](docs/PARTS.md) and work out how many bays you want.
2. Print the parts in [printed/](printed/README.md), and the rack from MakerWorld.
3. Follow the [build steps](docs/BUILD.md).

## What is here

| Path | What it is |
|---|---|
| [docs/PARTS.md](docs/PARTS.md), [docs/parts.csv](docs/parts.csv) | Everything to buy or print, with amounts for any number of bays |
| [docs/BUILD.md](docs/BUILD.md) | Build steps |
| [docs/TUNING.md](docs/TUNING.md) | What the NFC, distance and color settings do, and what we measured |
| [printed/](printed/README.md) | STL files and print settings |
| [cad/nuvoxel-shelf.step](cad/nuvoxel-shelf.step) | The two-bay assembly. The rack in it is a simplified stand-in |
| [boards/](boards/README.md) | KiCad projects, schematics and order files for the three Shelf boards |

## Which backbox revision?

The breakout works with Rev C, which the shop sells now, and is meant to work
with Rev E, which has not been made yet. Read the backbox's
[known issues](https://github.com/nuvoxel/poe-backbox/blob/main/docs/KNOWN-ISSUES.md)
before you power a Rev C board. The display case here was drawn around Rev C,
where the breakout hangs below the board. Rev E moves J7, so check the fit
before you print a case for one.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). To report a safety problem, see
[SECURITY.md](SECURITY.md). Everyone taking part follows the
[code of conduct](../../CODE_OF_CONDUCT.md).

## License

Apache-2.0. See [LICENSE](../../LICENSE) and [NOTICE](NOTICE). The rack is
KR_Design's work under its own terms.
