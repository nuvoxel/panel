# NuVoxel Panel for the ESP32-S3 CYD

The [NuVoxel Panel](../README.md) on a 2.8 inch touch screen: the same software and the same
screens as the 4.3 inch Panel, laid out for 320x240. It also makes the same link between your
machines and nuvoxel.com that a [relay](../relay/README.md) makes, Spoolman included.

What differs is the board. It has Wi-Fi and no Ethernet, no light ring, and no USB port for a
machine: its one USB port is for power and installing. So it reaches a Makera over the network,
either on the Makera's own Wi-Fi or through another NuVoxel Panel the Makera is plugged into.

**It can move a Makera**: Machine controls and a paired gamepad jog it, under the same rules as
on the 4.3 inch Panel ([docs](../docs/FILLA-PANEL-MAKERA-Z1.md)). STOP on the screen goes over
Wi-Fi. It is not an emergency stop: keep the machine's own in reach.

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

## Choose the machine

Touch **Choose a machine** (later: Settings, Machine). The list has:

- a Makera that announces itself on the network. "Through another Panel" (here, "by Panel")
  is one on that Panel's USB port: this Panel then takes the place of its one app connection.
- machines "Connected through" this Panel on nuvoxel.com: printers and lasers. Their progress,
  time left and temperatures are shown; nothing here moves them.

The Panel connects to the chosen machine and to no other, and goes on linking the rest to
nuvoxel.com. It does not change machine while the current one runs a program.

## On the device

Hold the top bar for the settings: display, Wi-Fi, machine and gamepad, label printer (Phomemo
M110, M120, M220, Q244), diagnostics and firmware. Holding BOOT for five seconds forgets the
Wi-Fi.

It installs signed NuVoxel releases by itself only while no Makera is chosen; with one, it
says that an update is ready. It goes back to the previous version if a new one does not come
up.

## Build

```sh
source ~/esp/esp-idf/export.sh        # ESP-IDF 5.5.5
cd cyd
idf.py -B build -D IDF_TARGET=esp32s3 build
idf.py -B build -p PORT flash
```

`CONFIG_NUVOXEL_CYD_DEMO=y` builds a bench version that shows made-up machines and sends
every screen over USB; `../tools/cyd-shots.py` saves them as pictures.
