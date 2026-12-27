# Shelf boards

> [!IMPORTANT]
> **The design files are not here yet.** This page describes the three boards;
> their KiCad projects, gerbers, parts lists and placement files are still to
> be added.

| Board | Folder, once added | Size | What it is |
|---|---|---|---|
| Bay board r1.0 | `bay/` | 98 × 32 × 1.6 mm | STM32F103 with a PN5180 NFC reader, two distance and two color sensors, CAN in and out on 6-pin JST PH, and a Qwiic socket |
| NFC loop board v1.5 | `nfc-loop/` | 167 × 114 × 1.6 mm | A bare board: the 13.56 MHz antenna. Plugs into the slot on the bay board |
| J7 breakout r1.0 | `j7-breakout/` | 70 × 29.5 mm | Plugs onto J7 on the backbox. 5 V in on a 5.5 × 2.1 mm jack (center positive), CHAIN A and CHAIN B for 12 bays each, LED DATA |

The loop board's edge connector has the shape of a PCI Express card's.
**Never plug it into a computer.**

## The fourth board

The controller's carrier board has its own repository, because the NuVoxel
Panel and the in-wall keypad use it too:
[nuvoxel/poe-backbox](https://github.com/nuvoxel/poe-backbox). J7 is described
pin by pin in its
[PINOUT.md](https://github.com/nuvoxel/poe-backbox/blob/main/docs/PINOUT.md#j7-gpio-header).
J7 has no key, so check that pin 1 lines up before you apply power.

## Buy them built

See [Get the boards](../README.md#get-the-boards).
