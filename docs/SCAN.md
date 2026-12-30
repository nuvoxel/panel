# NuVoxel Scan

The Scan is a station that reads a spool's tag, weighs it, measures its color and records it on
[nuvoxel.com](https://nuvoxel.com). It ran on an ESP32-S3 with a Raspberry Pi Pico for the tags,
with firmware of its own in [nuvoxel/scan](https://github.com/nuvoxel/scan), which is archived.

**A Scan you already have keeps working.** Its last release, its source and how to build it stay in
that repository, and it still finds updates there. This firmware does not run on it: it needs an
ESP32-P4. Its wiring, printed parts and pinout are in [hardware/scan](../hardware/scan/README.md).

## What of it is here

| Scan | Here |
|---|---|
| Reading tags (Bambu Lab, Creality, Prusa, Anycubic and others) | Yes, on the Shelf's bay boards (`bay/`) |
| Color of a spool | Yes, on the bay boards |
| Looking a spool up on nuvoxel.com, and showing it | Yes |
| Printing a label | Yes |
| Scale | Not yet |
| Temperature and humidity | Not yet |
| Adding a spool nobody knows, on the screen | Not yet |
