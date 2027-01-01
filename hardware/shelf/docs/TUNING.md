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

### Readers next to each other

- With every reader on, each listen picked up noise 0.23 to 0.39 times a round. With the readers
  taking turns it was 0 to 0.14 (one 11-second run). Turns cost about 66 ms a bay, so with six
  bays or more a tag is noticed too late while it rolls past. Alternating odd and even bays is
  the likely answer. All on is still the default.
- Long-range tags (ISO 15693) are heard by the bays on either side too, and each of those reads
  all 80 blocks again every time it finds one: about a third of the log. The Panel gives a tag
  to the slot that filled as it turned up, so the right slot still gets it, but a spool with no
  tag in the next bay can be given it if the tagged spool is held near the shelf first.
- The match between reader and loop was worked out, never measured, and sits where a few
  picofarads change the field a lot. That goes for every board alike: their parts are the same. The
  load reading says what stands at a reader, not how good its board is: the same board read 43 and
  159 with other spools in it. Measuring one board with a network analyzer comes before anything else
  here. NXP's antenna guide also says this kind of filter needs the chip's own power control
  switched off; the firmware only logs whether it is on.

```sh
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "readers", "as": "turns"}'
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "readers", "as": "all"}'
curl http://<panel>/api/v1/log | grep 'power control'
```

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
photos show. The two boxes should read the same and don't, so **each sensor needs its own zero**
(`gauge`).

### The amount left

From bay firmware 39 the bay works this out itself and sends the middle one of 15 readings, every
few seconds while a spool stands still. The Panel turns it into a percentage the same way for every
spool and slot:

```
mm from rim to filament = (reading - the slot's zero) / 18.6
percent                 = area of the filament's ring / that of a new one
```

The ring runs from the core to the filament, and a new one's from the core to where the catalog says
a new spool of that product ends, or else as deep as its weight needs.

The only number a slot needs is its zero. Put in any spool, measure from its rim to its filament
with a tape, and take 18.6 for each millimeter off the reading:

```sh
curl -X POST http://<panel>/api/v1/shelf -d '{"do": "gauge", "slot": 1, "as": "-100"}'
```

A straight line is what the geometry says: the rack holds every spool's middle at the same place, and
the sensor is level with it to about 3 mm. On 22 readings of 7 spools measured with a tape or by their
own gauge, in 8 slots, it is off by 3.2 to 3.5 mm (rms), 8 at most. The three-point curve used before
was off by 5.1 to 5.4, 12.5 at most. The line was fitted to those readings; full dark spools left out
of the fit came within 2.6 to 3.3 mm.

What it does not get right: a spool that is both dark and low reads 8 to 11 mm too near, so too full.
We have one such spool, and no rule for it: a correction made for one spool would be a guess for the rest.

What we found getting it to work on real boards:

- The 40 results take about 12 ms to read and the next reading started after 30. Up to firmware
  39 they were never all read. The next reading now waits for them.
- The chip marks the reading right after them as a poor one, every time, with too little light in
  it. It counted as the spool moving and the set of 15 was thrown away, so nothing was ever sent.
  From firmware 45 that reading is taken in full and then not believed. Leaving it out without
  collecting its results only makes the one after it poor instead.
- Up to firmware 45 the tallest result decided which seven were averaged. Most pulses have a flat
  top: the two tallest results are within 1% of each other, so which one is taller changes from
  reading to reading. Each change moved the window by a whole result and the answer by 0.1 to 0.23
  of a step. One nearly full spool, left alone, read 0.32 in 15 looks and 0.56 in 32 of the same
  two minutes, and showed 90% and 40% in turn.
- From firmware 46 the window is centered on the answer itself and fades over one result at each
  end, so nothing jumps: a recorded pulse moved a thousandth of a result at a time never changes
  the answer by more than 3 thousandths, where it was 100 to 234 before. The middle one of 15
  readings varies by 0.009 of a step on our recordings, from 0.012. That same spool reads 0.35
  every time, and 90%.
- The window ends 2 to 3 results behind the center. Light that comes back later than that is not
  from the filament's surface: that spool's pulse had a tail a third as tall as its top, three
  results behind it, and with the tail counted it read 0.47.
- It reads each spool a little differently from before: a boxed spool from 0.06 nearer to 0.03
  farther, a low one 0.04 to 0.12 nearer, dark ones up to 0.12 farther. Zeros measured with older
  firmware don't fit it, so the Panel starts without them.
- An empty slot returns a pulse of its own, about 3,000 counts in the tallest result. That is a
  tenth of what a white spool returns and a third of a black one's, so dark spools read nearer
  than they are when they are low. Taking the slot's own empty reading off first corrected it in one
  slot of three, so it is not done.
- Whether a spool is there is decided by light: the near results minus the far ones. Empty slots
  read 2,700 on average and 4,160 at most (56 readings); the darkest spool we have reads 8,700 to
  9,500. The limits are 6,000 to stay full and 7,500 to become full.

The record on nuvoxel.com follows the shelf when the shelf is the best there is. A percent shown
from the distance, for one of the owner's spools, is sent with the slots (`left`) once it has been
shown for a minute without changing, and again when it becomes another. It moves a step at a time
(5 below 30, 10 above) and holds against a few points of noise, so that is once per step and never
per reading. What is shown from the record is not sent. nuvoxel.com decides: it writes nothing for a
spool in a bag, and nothing closer than 5 points to what it has. What it writes is a guess there, so
the shelf goes on showing its own reading.

An AMS's reading or a scale's is better than the distance, so it stays, on the shelf and in the
record, while the distance says about the same or more. But filament only goes down. When the
distance says less by more than 15 points (`LEFT_USED_MARGIN` here, `SHELF_USED_MARGIN` on
nuvoxel.com, which checks for itself), the spool was used since: the shelf shows the distance and
sends it, and nuvoxel.com writes it as the shelf's. From then on it is a guess like any other, and
the shelf's reading wins until an AMS or a scale reads the spool again. The 15 is how far off the
sensor can be in a slot that was measured; make it smaller when the sensor is better. A slot that was
not measured (`gauge`) goes by the average zero; slots differ by up to 9 mm, so it
never says a spool was used. Nor does a spool in a bag.

It is never written as 0, so a shelf uses no spool up.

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

1. Measure the antenna match on one board, and settle the chip's power control.
2. Use the longer color reading, with its own empty-slot measurement.
3. Build and measure a 150 mm loop.
