# NuVoxel Panel for the ESP32-S3 CYD

The [NuVoxel Panel](../README.md) on a 2.8 inch touch screen: what your printers, laser and
label printers are doing, and the same link between them and nuvoxel.com that a
[relay](../relay/README.md) makes, Spoolman included.

It shows the machines that are "Connected through" it on nuvoxel.com: a list, and one
machine's progress, time left and temperatures when you touch it. It shows status only;
nothing on it moves a machine. A Makera is not supported on this board: that is the 4.3 inch
Panel, which a Makera plugs into.

## What you need

The lcdwiki 2.8 inch ESP32-S3 display (ILI9341V 320x240 screen, capacitive touch, 16 MB
flash, 8 MB PSRAM), one of the boards sold as the "Cheap Yellow Display", S3 version. The pins
are in [main/board_cyd.h](main/board_cyd.h). Other CYD boards, such as the original with a
plain ESP32 and a resistive screen, are wired differently: this does not run on them. Any
of them with a supported chip can still be a relay, without the screen.

## Install

In Chrome or Edge on a computer, go to nuvoxel.com/settings/bridge, choose the board,
install over USB, and choose your Wi-Fi. Or set the Wi-Fi from a phone: scan the code on
the screen. The screen then shows the code that adds it to your account.

Then open a machine on nuvoxel.com and choose this Panel under "Connected through". A
machine goes through one device at a time. With none linked, the screen shows what the Panel
does as a bridge: its Wi-Fi, nuvoxel.com, Spoolman and label printer.

## On the device

Touch the Wi-Fi sign for that page at any time, and from it:

- **Bluetooth**: add a Phomemo label printer (M110, M120, M220, Q244), as on the 4.3 inch
  Panel. Labels printed to this Panel on nuvoxel.com come out there.
- **Settings**: the light level, turning the screen around, and changing the Wi-Fi.
- **Diagnostics**: signal, memory, last restart, version; check for an update; restart.

Holding BOOT for five seconds also forgets the Wi-Fi.
It installs signed NuVoxel releases by itself, and goes back to the previous version if
a new one does not come up.

## Build

```sh
source ~/esp/esp-idf/export.sh        # ESP-IDF 5.5.5
cd cyd
idf.py -B build -D IDF_TARGET=esp32s3 build
idf.py -B build -p PORT flash
```

`CONFIG_NUVOXEL_CYD_DEMO=y` builds a bench version that shows made-up machines and sends
every screen over USB; `../tools/cyd-shots.py` saves them as pictures.
