#!/usr/bin/env python3
"""Reset a CYD running the demo build (CONFIG_NUVOXEL_CYD_DEMO) and save its screens.

  tools/cyd-shots.py /dev/cu.usbmodemXXXX OUTDIR
Needs pyserial and Pillow (ESP-IDF's Python has pyserial).
"""
import base64, os, struct, sys, time
import serial

port, out = sys.argv[1:3]
os.makedirs(out, exist_ok=True)
s = serial.Serial(port, 115200, timeout=5)
s.dtr = False; s.rts = True; time.sleep(0.2); s.rts = False


def bmp(path, w, h, rows):
    body = b"".join(b"".join(struct.pack("BBB", (p & 31) * 255 // 31, (p >> 5 & 63) * 255 // 63, (p >> 11) * 255 // 31)
                             for p in struct.unpack(f"<{w}H", r)) for r in reversed(rows))
    open(path, "wb").write(b"BM" + struct.pack("<IIIIiiHHIIiiII", 54 + len(body), 0, 54, 40, w, h, 1, 24, 0, len(body), 2835, 2835, 0, 0) + body)


name, rows, end = None, [], time.time() + 90
while time.time() < end:
    line = s.readline().decode("latin1").strip()
    if line.startswith("SHOT END"):
        if len(rows) == h:
            bmp(os.path.join(out, name + ".bmp"), w, h, rows)
        print(name, len(rows), "rows")
        name = None
    elif line.startswith("SHOT ") and len(line.split()) == 4:
        _, name, w, h = line.split(); w, h, rows = int(w), int(h), []
    elif name:
        try:
            r = base64.b64decode(line, validate=True)
            if len(r) == w * 2: rows.append(r)
        except ValueError:
            pass
    elif line:
        print(line)
    if line.startswith("DEMO DONE"):
        break
