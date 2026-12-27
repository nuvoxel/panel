# Parts

Amounts are for one shelf of 1 to 12 bays. Each bay holds two spools.

**Shop links:** the panel board and the display are in stock. The other three boards
are on backorder until the first ones have been tested. Pages marked "not yet" are not open
and show "not found", so buy those parts elsewhere from the description for now.

The same list for two bays is in [parts.csv](parts.csv).

## Boards

| Part | You need | Two bays | Get it | Notes |
|---|---|---|---|---|
| NuVoxel PoE panel board (backbox) | 1 | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-poe-panel-board) | Design: https://github.com/nuvoxel/poe-backbox. Rev C is what the shop has now |
| Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 | 1 | 1 | [Shop](https://shop.nuvoxel.com/products/waveshare-esp32-p4-wifi6-touch-lcd-4-3) | The standard version, without a camera |
| NuVoxel J7 breakout r1.0 | 1 | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-j7-breakout) (backorder) | Plugs onto J7 on the panel board |
| NuVoxel bay board r1.0 | 1 per bay | 2 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-bay-board) (backorder) | NFC reader, two distance and two color sensors |
| NuVoxel NFC loop board v1.5 | 1 per bay | 2 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-nfc-loop-board) (backorder) | Bare board, nothing to solder |

## Cables and power

| Part | You need | Two bays | Get it | Notes |
|---|---|---|---|---|
| Bay-to-bay cable, 6-pin JST PH, 25 cm | bays − 1 | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-bay-to-bay-cable) (not yet) | Must be wired straight, pin 1 to pin 1 |
| Panel cable, 6-pin JST PH, 60 cm | 1 | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-panel-cable) (not yet) | Must be wired straight, pin 1 to pin 1 |
| LED data cable, 2-pin JST PH, 100 cm | 1 | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-led-data-cable) (not yet) | Plug on one end only |
| Power supply for panel and boards, 5 V 4 A, right-angle plug | 1 | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-power-supply) (not yet) | 5.5 x 2.1 mm, center positive. A straight plug does not fit in the case |
| Power supply for the LED tape, 5 V 4 A | 1 per 7 bays | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-power-supply) (not yet) | Only for the lights |

## Lights

| Part | You need | Two bays | Get it | Notes |
|---|---|---|---|---|
| WS2812B LED tape, 5 V, 60 per meter, 10 mm wide | 158 mm per bay | 0.316 m | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-led-pack-2-bays) (not yet) | The shop's 2-bay LED pack is this tape plus the jack adapter and power wires; there is an add-a-bay pack too |
| DC jack to screw terminals, 5.5 x 2.1 mm | 1 per LED supply | 1 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-led-pack-2-bays) (not yet) | In the 2-bay LED pack |
| Wire, about 30 cm | 2 | 2 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-led-pack-2-bays) (not yet) | 5 V and ground from the jack to the tape. In the 2-bay LED pack |

## Hardware

| Part | You need | Two bays | Get it | Notes |
|---|---|---|---|---|
| M2.5 x 8 mm socket head screw | 8 | 8 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-hardware-pack) (not yet) | Hanger and back cover. In the hardware pack |
| M2.5 x 6 mm socket head screw | 4 | 4 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-hardware-pack) (not yet) | Panel board to display. Do not use the 8 mm ones here: they can press on the display's circuit board |
| M2.5 spacer washer, 1 mm thick | 4 | 4 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-hardware-pack) (not yet) | Between the display's posts and a Rev C panel board. The Rev E plan calls for 1.5 mm |
| Cable tie, small | 6 | 6 | [Shop](https://shop.nuvoxel.com/products/nuvoxel-shelf-hardware-pack) (not yet) | In the hardware pack |

## Printed

| Part | You need | Two bays | Get it | Notes |
|---|---|---|---|---|
| Loop stand | 1 per bay | 2 | Print it | [loop-stand-low.stl](../printed/loop-stand-low.stl), or the tall one |
| Snap clip | 2 per bay | 4 | Print it | [snap-clip.stl](../printed/snap-clip.stl) |
| Display case | 1 | 1 | Print it | [display-case.stl](../printed/display-case.stl) |
| Display back cover | 1 | 1 | Print it | [display-back-cover.stl](../printed/display-back-cover.stl) |
| Display hanger | 1 | 1 | Print it | [display-hanger.stl](../printed/display-hanger.stl) |
| PETG filament | 60 g per bay + 160 g | 280 g | Any | For the parts above. The rack needs its own on top |
| Rack module, double box (KR_Design) | 1 per bay | 2 | [MakerWorld](https://makerworld.com/en/models/1282620) | Modul_Box_doppel |
| Rack end wall (KR_Design) | 1 | 1 | [MakerWorld](https://makerworld.com/en/models/1282620) | Modul_Regal_v1_Wand |
| Rack screw (KR_Design) | about 4 per bay | 8 | [MakerWorld](https://makerworld.com/en/models/1282620) | Schraube. The count is a guess; go by the rack's instructions |

## Tools

- Soldering iron with a fine tip, and rosin-core solder
- Multimeter, to check for shorts before power
- Side cutters
- 2 mm hex key
