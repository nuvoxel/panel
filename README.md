# NuVoxel Panel

One firmware for the workshop's NuVoxel devices. It finds out what it is running on and what
is plugged in, and shows and reports that:

| With | It is |
|---|---|
| A machine on USB (the Makera Z1 first) | A 4.3" touch screen beside the machine that shows what it is doing, and a bridge that lets Makera's app and NuVoxel Machines reach it |
| Shelf bays | [NuVoxel Shelf](hardware/shelf/README.md): what is on the rack, read from the spools' own tags |
| Printers, lasers and label printers on the network | A bridge between them and nuvoxel.com, and a screen for them |
| A barcode scanner or label printer on USB | A place to scan and to print labels |
| No screen | The same bridge, without one |

NuVoxel Scan is becoming part of this too: see [docs/SCAN.md](docs/SCAN.md).

Target: ESP32-P4, ESP-IDF v5.5.5.

## Hardware

| Part | NuVoxel shop | Design files |
|---|---|---|
| PoE panel board (the backbox): PoE, wired Ethernet and the halo light | [Buy](https://shop.nuvoxel.com/products/nuvoxel-poe-panel-board) | [nuvoxel/poe-backbox](https://github.com/nuvoxel/poe-backbox) |
| Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 (ws43) | [Buy](https://shop.nuvoxel.com/products/waveshare-esp32-p4-wifi6-touch-lcd-4-3) | Made by Waveshare |
| Enclosure, table stand and Z1 mount | Print it | [hardware/](hardware/README.md) |
| NuVoxel Shelf: bay boards, NFC loop, breakout, printed parts and build steps | [2-bay kit](https://shop.nuvoxel.com/products/nuvoxel-shelf-2-bay-kit) | [hardware/shelf/](hardware/shelf/README.md) |

Read the board's
[known issues](https://github.com/nuvoxel/poe-backbox/blob/main/docs/KNOWN-ISSUES.md)
before you power one.

## Documentation

* **docs/FILLA-PANEL.md**: how the panel works, its HTTP API, serial console,
  firmware updates and rollback.
* **docs/FILLA-PANEL-MAKERA-Z1.md**: the Z1 link and protocol notes.
* **docs/SCAN.md**: the NuVoxel Scan station, and what of it is here.
* **hardware/scan/**: the Scan prototype: wiring, printed parts, parts list and pinout.
* **hardware/shelf/**: the Shelf: boards (KiCad and order files), CAD, printed parts, parts list
  and build steps.
* **hardware/**: the printed enclosure (OpenSCAD source and STLs), with a Z1
  mount and a table stand.

## With a filament shelf

[NuVoxel Shelf](hardware/shelf/README.md) is a rack that reads each spool's NFC tag, senses
which slots are full and lights up the one you want. A spool without a tag can have a sticker of
your own: put it on, touch the slot and say which spool it is. It plugs into the same Panel and needs
no other firmware. The bay boards' own firmware is in `bay/`; the Panel carries it and
updates them.

## On a small screen

[NuVoxel Panel for the ESP32-S3 CYD](cyd/README.md) shows the printers, laser and label
printers on your network on a 2.8 inch touch screen, with no machine plugged into it.

## Without a screen

[NuVoxel Relay](relay/README.md) is the same network side on a plain ESP32 board: it
connects nuvoxel.com to a Spoolman, printers and machines on your network. A ready-made
build and the steps to install and set it up are [there](relay/README.md).

## Build

```sh
source ~/esp/esp-idf/export.sh
git clone https://github.com/nuvoxel/nv-update ~/git/nv-update        # or set NV_UPDATE_DIR
idf.py set-target esp32p4 && idf.py build
```

The build is offline: it takes LVGL and the Espressif components from an existing
`managed_components/` folder (see COMPONENTS.md for the versions and
`FILLA_PANEL_COMPONENT_CACHE`). The first install goes over USB with the
bootloader (`idf.py flash`); later ones can go over the network.

## Panel settings

Long-press the status bar. **Display**: brightness, dimming or switching the screen
off when idle (a touch, or anything the machine does, wakes it), upside down, and the
halo light's brightness. **Network**: the panel's own Wi-Fi. **Machine**: what is
attached, pairing, and the gamepad. **Diagnostics**: reconnect to the machine,
restart the panel. **Firmware** and **About**.

## Updates

The panel checks this repo's [Releases](https://github.com/nuvoxel/panel/releases)
once a day and installs when you ask it to: **Check for update** and **Install** in
Panel settings > Firmware (long-press the status bar), which also lists recent
releases so you can go back to one, `update install` on the serial
console, or `POST /api/v1/update/install`. Releases signed with NuVoxel's key are
labelled NuVoxel (others: Community or Unsigned); your own builds still install after a confirmation, and USB
flashing always works. See [nv-update](https://github.com/nuvoxel/nv-update).

## When something goes wrong

`/api/v1/info` shows why the panel last restarted, and a stored crash if there is
one; `GET /api/v1/crash` downloads the core dump for `idf.py coredump-info`. See
docs/FILLA-PANEL.md §13.

## Secret scanning

Every push and pull request runs gitleaks and detect-secrets over the repository, and trivy for known-vulnerable dependencies (`.github/workflows/security.yml`). Run the same secret checks before each commit with `pre-commit install` (see `.pre-commit-config.yaml`). Known false positives, such as the test keys, are listed in `.gitleaksignore` and `.secrets.baseline`.

## License

Apache-2.0. See LICENSE and NOTICE.
