# NuVoxel Relay

The [NuVoxel Panel](../README.md)'s network side on a plain ESP32 board, with no
screen and no machine wired to it. It connects nuvoxel.com to things on your own
network:

- **Spoolman**: keeps your spools there and on nuvoxel.com in step.
- **Printers and machines**: Bambu Lab, Prusa, Elegoo resin printers, FlashForge, Ruida and Zebra.
  Choose the relay under "Connected through" on the machine.
- **FlashForge printers**: Adventurer 5M, 5M Pro, AD5X, Creator 5 and Creator 5 Pro, status
  only. They need the serial number and check code from the printer's screen, and most
  firmware answers only with LAN-only mode on, which turns off FlashForge's cloud.
  **This has not been tried on a real printer yet.**
- **Bambu Lab printers**, one per relay. The relay holds a second TLS connection, to
  the printer, next to the one to nuvoxel.com, so it needs more memory than anything
  else here. Expected to fit: ESP32-C6, ESP32 (with or without PSRAM), and the CrowPanel
  e-ink board. Tight: a plain ESP32-S3 without PSRAM. Tightest, and may not fit:
  ESP32-C3. **None of this has been checked on a board yet.** If a relay runs out, the
  machine says so on nuvoxel.com ("Not enough memory on this Relay for a Bambu printer",
  or "for the printer's full report"), and the relay keeps trying. It never
  falls back to another kind of printer.

## What you need

An ESP32-S3, ESP32, ESP32-C3 or ESP32-C6 board with at least 4 MB of flash, and 2.4 GHz
Wi-Fi. PSRAM is not needed. The ESP32 build uses it when the board has some (a WROVER
module), and so does the CrowPanel e-ink build; the plain S3 build doesn't, because
ESP-IDF can't tell an S3's two kinds of PSRAM apart. It has run on real ESP32, ESP32-S3 and ESP32-C6 boards, and on
the ESP32-S3 version of the Cheap Yellow Display (CYD). The ESP32-C3 version builds, but
nobody has tried it on a board yet.

The Relay needs no NuVoxel board. If you want a screen, wired Ethernet and power over
one cable, build the [Panel](../README.md#hardware) instead. It runs on the
[NuVoxel PoE backbox board](https://github.com/nuvoxel/poe-backbox), sold assembled in the
[shop](https://shop.nuvoxel.com/products/nuvoxel-poe-panel-board).

## Install from the browser

In Chrome or Edge on a computer, go to nuvoxel.com, Settings, ESP32 bridge
(nuvoxel.com/settings/bridge). Choose the board, install over USB, choose your Wi-Fi, and
press Pair. It offers the boards that are in the newest signed release.

## Install the ready-made build

[firmware/nuvoxel-relay-s3.bin](firmware/nuvoxel-relay-s3.bin) is the whole relay in one
file, for any ESP32-S3 with 4 MB of flash or more.

1. Install Python, then `pip install esptool`.
2. Plug the board in by USB. If what is on it now matters, save it first:

   ```sh
   esptool.py -p PORT read_flash 0 ALL before-relay.bin
   ```
3. Write the relay. This replaces everything on the board, its settings included:

   ```sh
   esptool.py -p PORT erase_flash
   esptool.py -p PORT write_flash 0x0 firmware/nuvoxel-relay-s3.bin
   ```

PORT looks like `/dev/cu.usbmodem101` on a Mac, `/dev/ttyACM0` on Linux and `COM5` on
Windows. If the board isn't found, hold BOOT, tap RESET, let go of BOOT, and try again.

The file's checksum is in `firmware/nuvoxel-relay-s3.bin.sha256`.

## Build it yourself

```sh
source ~/esp/esp-idf/export.sh        # ESP-IDF 5.5.5
cd relay
./build-all.sh esp32s3                # or esp32, esp32c3, esp32c6; none builds all four
esptool.py -p PORT write_flash 0x0 dist/nuvoxel-relay-s3-factory.bin
```

For a release, give `nv-release` both files of each chip from `dist/`.

`nv_update` is needed next to this repo, as for the Panel (see ../COMPONENTS.md).

## Set it up

Over USB, any installer that speaks [Improv](https://www.improv-wifi.com/serial/) can give
it your Wi-Fi: nuvoxel.com's does. Without one, use a phone:

1. Power the board. On your phone, join the Wi-Fi **NuVoxel-Relay-XXXX**. The setup page
   opens by itself; if it doesn't, go to http://192.168.4.1.
2. Choose your Wi-Fi and type its password. The relay's own network is open, so nobody
   else should be on it while you do this.
3. The page shows a code. On nuvoxel.com, go to The Workshop, Machines, Devices
   (nuvoxel.com/hardware/devices), choose Pair a device, and type it.
4. For Spoolman, go to Settings, Apps and keys, choose the relay, and enter Spoolman's
   address, such as `http://192.168.1.20:7912`.

The relay's own network closes once it is paired. It opens again when the relay can't
reach your Wi-Fi for two minutes. To move it to another network, hold the board's BOOT
button for five seconds while it runs.

Later, `http://nuvoxel-relay-xxxx.local` shows how it is doing. Nothing can be changed there.

## Shelf label on an e-ink screen

On an Elecrow CrowPanel ESP32 2.13 inch E-paper board, the relay also shows what is in one
of your shelves: each spool's name, brand and how much is left, with an arrow for left or
right. It is an image of its own, `nuvoxel-relay-s3-eink213`:

```sh
./build-all.sh esp32s3-eink213
```

Until it is set up the screen says what to do: the setup network to join (with a QR code
that joins it) and 192.168.4.1, then whether it is joining or could not join your Wi-Fi,
then its pairing code with a QR code that opens nuvoxel.com/devices with the code filled in,
and after pairing, to choose a shelf. On nuvoxel.com, go to Devices and choose the shelf
under "Shelf on its screen". What the label says is a template, under Settings, Label
templates, and which spool is on the left is set on the shelf's own page, or on the board.

The dial on the right edge and the buttons above and below it:

| Control | On the label | Elsewhere |
|---|---|---|
| Dial up or down | the shelf's list | choose an item, a position or a menu line |
| Press the dial | the shelf's list | pick an item up; on a position, drop it there (a confirm page follows); press again for yes |
| Hold the dial | the menu: Device, Refresh shelf, Help, Screen test | the same |
| Top button | the top spool's details | back to the label |
| Bottom button | the bottom spool's details | back one page (Exit) |
| Hold a button | | back to the label |

A minute without a touch goes back to the label. Moving a spool to another position saves
it on nuvoxel.com at once (whatever stood there takes its old place) and every shelf screen
is updated. The screen is redrawn only when what it shows changes: pages you turn through
with a quick partial refresh, the label and the setup pages with a full one. It keeps its
picture with the power off.

The board is sold with one of two screen controllers. This works with the SSD1680. With the
JD79661, on some newer boards, the relay runs and the screen stays as it is.

## What it can reach

For Spoolman, only what a sync needs (../main/spoolman_rules.c): a Spoolman's own API at
a private address, reading spools, filaments and vendors, adding them, and changing a
spool. It cannot delete anything, and it refuses every other address and request.

## Updates

It looks for signed NuVoxel releases once a day, and goes back to the previous version if
a new one does not come up.
