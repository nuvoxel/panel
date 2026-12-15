# NuVoxel Relay

The [NuVoxel Panel](../README.md)'s network side on a plain ESP32-S3 board, with no
screen and no machine wired to it. It connects nuvoxel.com to things on your own
network:

- **Spoolman**: keeps your spools there and on nuvoxel.com in step.
- **Printers and machines**: the same ones a Panel reports for (Bambu, Ruida, Zebra).
  Choose the relay under "Connected through" on the machine.

## What you need

Any ESP32-S3 board with at least 4 MB of flash, and 2.4 GHz Wi-Fi. PSRAM is not needed.

## Build and flash

```sh
source ~/esp/esp-idf/export.sh        # ESP-IDF 5.5.5
cd relay
idf.py build
idf.py -p PORT flash
```

`nv_update` is needed next to this repo, as for the Panel (see ../COMPONENTS.md).

## Set it up

1. Power the board. On your phone, join the Wi-Fi **NuVoxel-Relay-XXXX**. The setup page
   opens by itself; if it doesn't, go to http://192.168.4.1.
2. Choose your Wi-Fi and type its password. The relay's own network is open, so nobody
   else should be on it while you do this.
3. The page shows a code. On nuvoxel.com, go to Hardware, Devices, Pair a device, and type it.
4. For Spoolman, go to Settings, Apps and keys, and enter its address.

The relay's own network closes once it is paired. It opens again when the relay can't
reach your Wi-Fi for two minutes. To move it to another network, hold the board's BOOT
button for five seconds while it runs.

Later, `http://nuvoxel-relay-xxxx.local` shows how it is doing. Nothing can be changed there.

## What it can reach

For Spoolman, only what a sync needs (../main/spoolman_rules.c): a Spoolman's own API at
a private address, reading spools, filaments and vendors, adding them, and changing a
spool. It cannot delete anything, and it refuses every other address and request.

## Updates

It installs signed NuVoxel releases by itself, once a day at most, and goes back to the
previous version if a new one does not come up.
