# Tuning the Shelf's sensors

What we measured on a real rack, what the settings do, and why the firmware uses the ones it
does. Measured on 2026-12-31: four bay boards (r1.0) with loop boards (v1.5) in one chain, and
up to eight spools, tagged and not, two of them still in their boxes.

One rack is a small sample. Where a number is an estimate, it says so.

> [!NOTE]
> The `signal`, `tune`, `tof` and `emptylight` commands below, and reading tags with two settings,
> are newer than release 2026.12.29.002.

## In short

| Part | What we learned |
|---|---|
| NFC | No one receiver setting hears every tag. Two in turn hear both kinds we have, but did not make Bambu's tags at rest any steadier |
| NFC loop | A Bambu tag at rest sits over the edge of the loop. A loop of about 150 mm should fix that |
| Distance | The chip's own millimeters are wrong for dark filament. Its raw data is not, and can give the distance |
| Color | Each slot returns its own light when empty, and that has to be taken off. A longer reading is steadier |
| White light | It makes no difference to the distance sensor |

## NFC (PN5180)

### Where the tag is

The loop's copper is about 108 mm across outside. Spools put their tag off center, so where it
ends up depends on how the spool was put in. On the Bambu spools we photographed, the tag rested
over the edge of the loop, about 55 mm from its middle, where a tag gets almost nothing. Stickers
put nearer the middle have no trouble.

The transmitter is already at full power, so only the receiver is left to tune.

### Receiver settings

| Setting | Register | Range |
|---|---|---|
| Gain | `RF_CONTROL_RX` (0x22), bits 0-1 | 0-3 |
| High-pass filter | `RF_CONTROL_RX` (0x22), bits 2-3 | 0-3 |
| Threshold (`MinLevel`) | `SIGPRO_RM_CONFIG`, bits 12-15 | 0-15 |

Loading a protocol or turning the field on puts the chip's own values back, so they are written
again after each.

Share of calls each kind of tag answered, in a full rack:

| Gain, filter, threshold | Stickers | Bambu refills |
|---|---|---|
| 2, 2, 7 (the one setting used before) | not compared | about 60% |
| 0, 2, 7 | 48 of 48 | 0 of 48 |
| 2, 3, 5 | 39 of 48 | 37 of 48 |

A sticker in a strong field overloads a receiver set for a weak tag, and a weak tag is not
heard by one set for a strong tag. So the board calls with both settings every round, and each
tag is then read with the one it answered to. If a read fails, it tries the other.

`EARS` in `bay/src/tags.cpp` holds the two settings. 

With both in use, 14 rounds of 16 calls to each tag at rest gave:

| Tag | Answered |
|---|---|
| Four stickers (ISO 14443) | 97 to 100% |
| Bambu refill, gray | 68% |
| Bambu refill, gold | 56% |

So the Bambu tags do no better than the 60% they had with one setting. Receiver settings don't make
up for a tag resting over the edge of the loop; its size or place has to.

### One side or both

With eight spools at rest, one tag was heard for each. Bambu puts a tag on each side, and only one of
the two answered on both refills. So one tag is enough to know a spool, and a second can't be counted
on without turning it.

ISO 15693 tags reach much farther: each of the two here was heard by three bays, and read in full by two.

### Trying others

```sh
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "signal"}'                          # 16 calls a tag, and the noise
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tune", "slot": 0, "as": "235f"}'   # gain, filter, threshold, power
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tune", "slot": 0, "as": "ffff"}'   # back to the two settings
```

Each digit is hexadecimal, and `f` leaves that one as it is. Slot 0 is every bay. Nothing is
kept after a restart. The results are in `GET /api/v1/shelf`, under `bays`.

### A tag that only rolls past

A tag can be heard while the spool goes in and not once it rests. So:

- A tag heard up to 5 seconds before a slot fills belongs to that slot, unless another tag
  answers by then. A tag heard while a spool is taken out is never given to the next one.
- If only its ID was caught, the Panel asks nuvoxel.com with the ID alone. That is enough for a
  spool it already knows.
- Once the tag can be read in full, it is.

### Next loop

Calculated, not built: field strength 20 mm from the board.

| Loop, outside | Strong out to |
|---|---|
| 108 mm (now) | about 45 mm from the middle |
| 130 mm | about 55 mm |
| 150 mm | about 65 mm |

150 mm covers where Bambu's tags sit. It costs 15 to 20% of the strength in the middle, and the
antenna circuit has to be matched again.

## Distance (Sharp GP2AP03VT00F)

### What limits it

- The chip's fine range ends at 80 mm. Black and dark brown read 80 however full the spool is,
  in every bay we tried.
- The datasheet allows ±6 mm on white (88% reflective) and ±15 mm on black (5%), both at 100 mm.
- Holding the white lights on changes nothing: the sensor uses its own 940 nm laser.
- The chip's short-range setting was worse, with readings dropping out. We stay with long range.

It is a Class 1 laser, and Sharp says its output must never be raised. The firmware accepts only
a fixed list of register values from
[Sharp's own demo code](https://github.com/sharpsensoruser/sharp-sensor-demos), none of which
raises it. Keep it that way.

### The raw data

The chip keeps a histogram of the light that came back. Write an index to register 0x38 and read
three bytes from there: the last two are the value, low byte first.

| Index | What it is |
|---|---|
| 0-39 | What came back from the spool |
| 128-167 | The same for the light inside the sensor: the zero point |
| 100 | Coarse distance (the tallest bin) |
| 110 | Fine distance, 8 bits |
| 106 | Strength of the peak |

Histogram values are packed: with `e = v >> 10` and `m = v & 1023`, a bin is
`(1024 + m) * 2^(e - 1)`, or just `m` when `e` is 0.

To get a distance: take off the background, find the center of each peak, and subtract the
center of the inside one from the center of the returned one. Eight readings of each slot:

| Spool | Chip says | Peak difference, bins | One reading varies by | From photos |
|---|---|---|---|---|
| Gray, in its box | 15-16 mm | -0.15 | 0.02 | |
| Gold, in its box | 0-25 mm | 0.14 | 0.02 | |
| Black | 80 mm | 0.20 | 0.02 | 27 mm |
| Brown | 80 mm | 0.22 | 0.03 | 27 mm |
| Beige | 29-30 mm | 0.45 | 0.05 | 25 mm |
| Purple | 30 mm | 0.46 | 0.01 | 48 mm |
| Orange | 67-70 mm | 0.81 | 0.01 | 43 mm |
| Yellow | 62-65 mm | 0.81 | 0.02 | 58 mm |

Black and brown, which the chip gives up on, come out close to each other and near what the
photos show. The two boxes should read the same and don't, so **each sensor needs its own
correction**: put the same spool in every slot and record the difference. That is not done yet,
and the amount left still uses the chip's own millimeters.

```sh
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tof", "slot": 1, "as": "look"}'    # registers and data, in GET as "tof"
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tof", "slot": 1, "as": "04=07"}'   # one register, from the list
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tof", "slot": 1, "as": "reset"}'
```

## Color (Lite-On LTR-381RGB-01)

### The empty slot

Much of the light comes back from the slot itself, and each differs: the eight slots returned
399 to 789 counts of red, 913 to 1958 of green and 749 to 2063 of blue with nothing in them. The
Panel takes this off before it works out a color. It measures it by itself when a slot has been
empty for two minutes; `emptylight` sets it by hand:

```sh
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "emptylight", "slot": 1, "as": "433,1116,932"}'
```

### Longer readings

| Setting | Resolution | Time | Gain | Varies by |
|---|---|---|---|---|
| Used now | 18 bit | 100 ms | 3 | about 1% |
| Most the chip has | 20 bit | 400 ms | 18 | about 0.3% |

The longer one needs its own empty-slot measurement, so it is not in use yet.

### It also sees the distance laser

The color sensor's infrared channel picks up the distance sensor's laser, with almost no
background. That is a second measure of how much light a spool returns:

| Spool | Counts |
|---|---|
| Gray, in its box | 84 |
| Beige | 22 |
| Gold, in its box | 20 |
| Orange | 11.5 |
| Yellow | 10.7 |
| Purple | 10.3 |
| Brown | 3.7 |
| Black | 1.6 |

It could tell the firmware when a surface is too dark for the chip's own distance. Not in use yet.

```sh
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tof", "slot": 1, "as": "light21/00"}'   # the setting used now, white light
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "tof", "slot": 1, "as": "light04/01"}'   # the longest, laser
```

The first two digits are the resolution and gain codes. The answer is in `GET /api/v1/log`.

## Still to do

1. Correct each distance sensor with one spool moved through every slot.
2. Work out the amount left from the raw data, so dark spools have one too.
3. Use the longer color reading, with its own empty-slot measurement.
4. Build and measure a 150 mm loop.
