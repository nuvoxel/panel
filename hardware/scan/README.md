# NuVoxel Scan hardware

The design files of the Scan, a station that weighs a spool, reads its tag and measures its
color. They are kept here for reference: the Scan was a hand-wired prototype, and no board of
its own was ever laid out. Its firmware is in [nuvoxel/scan](https://github.com/nuvoxel/scan)
(archived); what this firmware has taken over from it is in [docs/SCAN.md](../../docs/SCAN.md).

| Path | What it is |
|---|---|
| [wiring/](wiring) | The prototype's wiring. Read the [PDF](wiring/scan-station-wiring.pdf): KiCad 10 does not open the schematic file |
| [board-v2/](board-v2) | KiCad schematic of a second version. Unfinished: no board layout |
| [printed/scan-station.3mf](printed/scan-station.3mf) | The printed base, turntable plate and sensor carriage |
| [PARTS.md](PARTS.md), [PINOUT.md](PINOUT.md) | The parts and pins of the first version, with a PN532 reader. The last firmware used a PN5180 on a Raspberry Pi Pico instead |

The symbols and footprints named `jlcpcb-parts` come from the parts supplier's library and remain
under its terms. Its 3D models are not included.
