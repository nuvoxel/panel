# NuVoxel Relay

The [NuVoxel Panel](../README.md)'s network side on a plain ESP32-S3 board, with no
screen and no machine wired to it. It connects nuvoxel.com to things on your own
network:

- **Spoolman**: keeps your spools there and on nuvoxel.com in step.
- **Printers and machines**: the same ones a Panel reports for (Bambu, Ruida, Zebra).
  Choose the relay under "Connected through" on the machine.

## What you need

Any ESP32-S3 board with at least 4 MB of flash, and 2.4 GHz Wi-Fi. PSRAM is not needed.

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
idf.py build
idf.py -p PORT flash
```

To remake the ready-made file after a build:

```sh
cd build
esptool.py --chip esp32s3 merge_bin -o ../firmware/nuvoxel-relay-s3.bin @flash_args
cd ../firmware && shasum -a 256 nuvoxel-relay-s3.bin > nuvoxel-relay-s3.bin.sha256
```

`nv_update` is needed next to this repo, as for the Panel (see ../COMPONENTS.md).

## Set it up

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

## What it can reach

For Spoolman, only what a sync needs (../main/spoolman_rules.c): a Spoolman's own API at
a private address, reading spools, filaments and vendors, adding them, and changing a
spool. It cannot delete anything, and it refuses every other address and request.

## Updates

It looks for signed NuVoxel releases once a day, and goes back to the previous version if
a new one does not come up. No release includes the relay yet: until one does, update by
installing the file above again, then set it up again.
