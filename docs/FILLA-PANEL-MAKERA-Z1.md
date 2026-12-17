# FillaPanel — Makera Z1 adapter

The first FillaPanel machine adapter (`firmware/filla-panel/main/adapters/makera_z1/`):
a transparent pass-through bridge between wired Ethernet and a Makera Z1 / Z1 Pro, with
a passive parser feeding the panel. The product itself (panel model, screen, halo,
Filla IQ reporting, enclosure) is in [FILLA-PANEL.md](FILLA-PANEL.md); this page is
everything that is specific to the Z1. "The bridge" below means the panel running this
adapter.

Status, 2026-12-08: the bridge runs on the bench against a Z1 Pro over USB (status, read-only
identity queries, the Z1's own Wi-Fi in use at the same time; §11 "Bench results"). Everything
still marked **HW VERIFY** must be checked on the bench before it is relied on.

Source references are pinned:

| Short name | Repository @ commit |
|---|---|
| **MZF** | [MakeraInc/MakeraZ1Firmware](https://github.com/MakeraInc/MakeraZ1Firmware) @ `a9918d9` (the LPC "motion control part") |
| **CCC** | [Carvera-Community/Carvera_Controller](https://github.com/Carvera-Community/Carvera_Controller) @ `e5623ec` (v2.3.0, Z1 USB support) |
| **bitcue** | [JourneyOnLabs/bitcue](https://github.com/JourneyOnLabs/bitcue) @ `173900e` |
| **z1mon** | [ChanSmith/z1-monitor](https://github.com/ChanSmith/z1-monitor) @ `cd85533` |
| **SV** | Spinnvill, local `~/git/spinnvill-combined` @ `c988339` |

---

## 1. Feasibility

### 1.1 How a Z1 is built (the part that decides everything)

A Z1 has **two** processors, and hosts never talk to the motion controller directly:

```
 host app ──Wi-Fi TCP :2222──┐
                              ├──► internal ESP32 "ctrlboard" ──UART 230400──► LPC1768 motion MCU
 host app ──USB (bulk)───────┘     (Wi-Fi, USB device, SD card,                (Smoothieware fork:
                                    file store, job streaming)                  planner, ATC, status)
```

Evidence:

- The LPC firmware creates exactly **one** console: `new SerialConsole(P2_8, P2_9, 230400)` —
  MZF `src/libs/Kernel.cpp:147`. Its USB-serial, second serial console and Wi-Fi
  provider modules are all commented out — MZF `src/main.cpp:173`, `:177`, `:251-255`.
- That console speaks the framed protocol to its peer, which it calls the **Ctrlboard**:
  `"ALARM: Ctrlboard did not receive a status response from the Mainboard"` —
  MZF `src/modules/communication/SerialConsole.cpp:284`. It accepts frames of at most 513
  payload bytes (`:136`) — so the 8 KiB Wi-Fi upload blocks are **not** handled by the LPC.
- The LPC does not store or receive files. To play a job it is told the file's CRC and
  size (`PTYPE_PLAY_VIEW`, `SerialConsole.cpp:214`), checks the CRC against the requested
  file name (`src/modules/utils/player/Player.cpp:682-684`), then **pulls G-code lines from
  the ctrlboard** by line number (`PTYPE_PLAY_DATA` requests, `Player.cpp:723`; replies parsed
  at `SerialConsole.cpp:225`). Uploads (`0xB0-0xB6`) are not handled by the LPC at all.
- On USB the Z1 enumerates as **VID 0x303A (Espressif) / PID 0x4002**, a *vendor-class*
  device with one bulk IN + bulk OUT pair — "not a FTDI serial port like previous Makera
  machines" — CCC `carveracontroller/USBBulkStream.py:1-9, 31-37`. 0x303A is Espressif's
  vendor ID: the USB device **is** the ctrlboard ESP32, the same chip that serves Wi-Fi and
  owns the file store.

### 1.2 Can a Z1 be fully driven over USB?

**Yes — with high confidence, pending one bench check of uploads.** Because the USB port
terminates on the same ctrlboard that serves Wi-Fi, USB is not a reduced console: it carries
the same framed protocol into the same file store and job player.

| Capability | Over USB? | Evidence |
|---|---|---|
| Status (`?` → `0x81` report) | Yes | Same framed protocol; CCC routes USB-bulk and Wi-Fi through one `Controller` (`Controller.py:1675-1687`); z1mon's browser mode does live telemetry over USB |
| MDI / commands (`0xA2`) | Yes | CCC, z1mon (WebSerial: jog, goto, unlock, overrides) |
| Upload (`0xB0-0xB6`) | Yes, **block size to verify** | CCC `USBBulkStream.upload()` uses the framed transfer in `"xmodem"` mode = **128-byte** blocks (`XMODEM.py:469`). z1mon: "direct .nc upload + start" over USB |
| Play / Run (`play <path>`) | Yes | Same ctrlboard serves the LPC's line requests regardless of where the host is; CCC & z1mon start jobs over USB |
| Tool-change confirm (`M490.2`) | Yes | It is just a command (SV `src/machine/firmware/makera/commands.ts:290-292`); also the Z1's front button in state `Tool` (MZF `src/modules/utils/mainbutton/MainButton.cpp:327-330`) |
| Camera (WebSocket `:82`) | **No** | Network only (SV `adr/0001…:Camera`); a USB-only bridge has no camera |

Is anything Wi-Fi-only? Only the camera. Jobs do **not** need the Z1's Wi-Fi: the files
live on the ctrlboard's SD card whichever way they arrived.

### 1.3 USB vs Wi-Fi TCP: what actually differs

| | Wi-Fi TCP | USB |
|---|---|---|
| Endpoint | `:2222`, one app connection at a time (bitcue `z1screen/hub.py:6-7`; z1mon disagrees, `protocol.py:656` — **HW VERIFY**) | vendor bulk IN/OUT on 303A:4002; no line coding, no DTR (CCC `USBBulkStream.py:253`: `resets_on_open = False`) |
| Framing | `86 68 · len · type · payload · crc16 · 55 AA` | **identical** |
| Discovery | UDP broadcast on `:3333`: `name,ip,port,busy[,extra]` (bitcue `hub.py:224-256`) | USB enumeration |
| Upload block size | 8192 (`xmodem8k`) | 128 (`xmodem`) in CCC, SV |
| Who picks the block size | the **uploader**, in its `FILE_VIEW` reply: `u32 count + u16 size` (CCC `XMODEM.py:808`) — the Z1 then pulls blocks by sequence number | same |
| Download/read-back | the **Z1** picks and sends; the receiver accepts any size | same |
| Baud | n/a | n/a for the Z1's vendor-bulk device (CCC's 115200 + `baud` upgrade is for FTDI Carvera machines) |

So "128-byte blocks" is a *host convention* inherited from Carvera's FTDI→LPC UART path, not
something the Z1 is known to require. Whether the Z1's ctrlboard accepts 8192-byte blocks
over USB is **unknown** (bench step B4). It matters for one reason: Wi-Fi apps (Makera
Studio, Spinnvill on TCP) will announce 8192 when they connect to the bridge's TCP port.
§4.4 covers both outcomes.

### 1.4 Things the docs got wrong (worth fixing upstream)

- **Spinnvill's USB transport cannot see a Z1.** It only lists FTDI ports:
  `.filter((port) => port.vendorId?.toLowerCase() === "0403")` — SV
  `electron/machine/serial-ports.ts:43`; `docs/usb-serial.md` and ADR-0001 assume FTDI @
  115200. The Z1 is 303A:4002 vendor-bulk (CCC), not a serial port, so Node `serialport`
  will not open it at all. Spinnvill USB on a Z1 needs a libusb/WebUSB bulk transport. (Not
  required by this project — see §9 — but it should be filed against Spinnvill.)
- z1mon's browser mode uses WebSerial at 115200 for "Direct USB CNC Control". That only works
  if the device presents a serial/CDC interface. Either some Z1 firmware revisions expose
  CDC-ACM, or that mode was tested on a Carvera. **HW VERIFY** with `system_profiler
  SPUSBDataType` (bench step B1). `link_usb.c` accepts a bulk pair on either a vendor (0xFF)
  or CDC-data (0x0A) interface so both cases are covered.

### 1.5 Alternatives considered

| Southbound (bridge → Z1) | For | Against |
|---|---|---|
| **A. USB host** (ws43 native USB-C #1 → Z1 USB) | Wired end to end. Z1 Wi-Fi can be turned off — removes the flaky link that motivated SV ADR-0001. Short cable, on-machine | Unverified: VBUS, reset-on-open, upload block size, USB+Wi-Fi concurrency. Needs a USB host driver (written: ~250 lines on IDF's built-in USB Host Library). No camera |
| **B. LAN TCP relay** (bridge on Ethernet → router → Z1 on Wi-Fi) | Zero protocol risk: byte-identical to what every app already does; **proven** by bitcue on a real Z1 Pro. Camera port can be forwarded | Still depends on the Z1's Wi-Fi for every byte |
| C. ESP32-C6 co-processor joins the Z1's own hotspot | Works where there is no LAN | Wireless again, plus esp_hosted complexity; only useful in AP mode |

## 2. Recommendation

**Build the bridge as "a Z1 on the wire" with a pluggable southbound link. Ship USB (A) as
the target; keep the LAN relay (B) as a compile-time fallback that works today.**

```
                  ┌───────────────────────── FillaPanel (ESP32-P4) ───────────────────────┐
 Makera Studio ─┐ │  TCP :2222 server ──► bytes forwarded unchanged ──► link (USB | TCP) ─┼─► Z1 ctrlboard
 CCC ───────────┤ │  (one app at a time)◄── bytes forwarded unchanged ◄──                  │
 Spinnvill ─────┼─┤        │ copy                         copy │                          │
 bitcue/z1mon ──┘ │        ▼                                   ▼                          │
   (Ethernet,     │   frame parser (app→Z1)          frame parser (Z1→app)                │
    PoE)          │        └──────────► panel_model (state, job, tools, alarms) ◄─────────┘
                  │                         │                     │                       │
                  │  UDP :3333 announce     ▼                     ▼                       │
                  │  "<name>_panel,…"    LVGL screen          24-LED halo                │
                  └───────────────────────────────────────────────────────────────────────┘
```

Why this shape:

1. **Northbound is the Z1's own protocol on the Z1's own port**, announced the way a Z1
   announces itself. Every existing app connects with no changes — the hard requirement
   ("works without Spinnvill"). This is bitcue's model (Makera Studio connects to
   `<name>_screen`), moved onto wired Ethernet.
2. **Southbound is the only thing that differs between A and B**, behind `adapters/makera_z1/link.h`. The
   screen, halo, parser, discovery and safety rules are identical. B is a `menuconfig`
   switch, so the box is useful on day one even if a USB detail fails on the bench.
3. **USB is the goal** because it makes the whole chain wired and lets the user turn the
   Z1's Wi-Fi off, which is the only way to be sure nothing else is driving the machine.

Not recommended: a Spinnvill-only "serial over network" transport as the base. It would
fail the "works without Spinnvill" rule and duplicate the framed protocol for no gain —
the bridge already *is* serial-over-network, in the format apps already speak.

## 3. Hardware mapping

| Function | Part | Pins / notes |
|---|---|---|
| MCU | ESP32-P4 on the ws43 | 360 MHz, 32 MB PSRAM, 16 MB flash |
| Display | ws43 4.3" 480×800 ST7701, 2-lane MIPI-DSI | LDO ch3 2.5 V for D-PHY; RST 27; backlight 26 (LEDC, **inverted**). Run landscape 800×480 via LVGL sw-rotate |
| Touch | GT911 on I2C0 | SDA 7, SCL 8, RST 23, INT not connected (polled) |
| Ethernet | backbox-poe IP101GA, RMII on the P4 EMAC | IDF P4 defaults (MDC 31, MDIO 52, CLK in 50, TX_EN 49, TXD 34/35, CRS_DV 28, RXD 29/30); PHY reset 51, addr 1. **`ip101_clear_rx2tx_loopback()` is mandatory on rev C** (copied verbatim, `firmware/filla-panel/main/eth.c`) |
| Power | backbox-poe 802.3af PoE → 5 V → ws43 header | one cable to the box |
| Halo | 24× SK6812SIDE on GPIO48 via 74AHCT | GPIO39-48 need LDO ch4 @ 3.3 V acquired first; brightness capped at 50 % |
| **USB host → Z1** | P4 **HS OTG**, wired only to the ws43's **USB-C #1 ("native")** on the module's left edge | IDF USB Host Library, `peripheral_map = BIT0`. **HW VERIFY: does USB-C #1 source VBUS in host mode?** (§10) |
| Console | ws43 USB-C #2 (onboard USB-UART, UART0) | not the carrier's J3 (J3 = FS USB-Serial-JTAG; it cannot host) |
| Unused | ESP32-C6 (Wi-Fi/BLE), ES8311/ES7210 audio, microSD | left off: wired-only device, smaller attack surface |

## 4. Protocol handling

### 4.1 Pass-through

- One TCP server on `:2222`. Bytes from the app are written to the link **as received**;
  bytes from the Z1 are sent to the app as received. No buffering beyond one recv chunk,
  no reordering, no rewriting.
- A *copy* of each direction feeds an incremental frame parser (`main/z1_frame.c`). Parser
  failure never affects forwarding. CRC is checked only so garbage is not acted on.
- One app at a time — the Z1 itself takes one (§1.3). A second app waits until the first
  leaves (TODO: refuse with a reason instead, §10).

### 4.2 What the parser learns, and from which frames

| From | Frame | Used for |
|---|---|---|
| Z1 | `0x81` status `<State\|MPos\|WPos\|F\|S\|T:tool,tlo,target\|L:mode,on,testing,power,scale\|P:line,%,s\|H:code\|C:model>` (MZF `Kernel::get_query_string`) | state, position, feed/spindle, active tool, **tool being waited for**, laser mode and power, job line/percent/time, alarm code |
| Z1 | `0x90` console text (fragments → lines) | alarm/error text |
| Z1 | `0x71` firmware version | shown in the top bar (not seen on the bench: the ctrlboard does not forward it over USB; see §4.6) |
| Z1 | `0x90` `version = …` | the machine's firmware, from the bridge's identity query (§4.6) |
| Z1 | `0xB3` data during a **download** (app read-back) | G-code tool sequence |
| app | `0xA2` `play <path>` | which file is running |
| app | `0xB0` `upload <path>` + `0xB3` data | G-code tool sequence (streamed; nothing stored) |
| app | `0xA1 '?'` | "the app is polling" (so the bridge does not need to) |

The tool sequence (`main/gcode_scan.c`) is learned only from bytes already crossing the
bridge: an upload through the bridge, or an app's verification read-back before Run (Spinnvill
always reads back; bitcue relies on Makera Studio's read-back on *Select*). If neither crossed
the bridge, the Running screen drops its NEXT card for one quiet line ("File sent another way ·
next tool not known") until the Z1 itself reports the target tool at the stop.

**Tool numbers with a meaning** (Makera firmware convention; `z1_tool_kind()` in
`z1_adapter.c`, `Z1_TOOL_*` in `z1_status.h`): **−1** the spindle is empty, **T0** the 3D
probe, **T8888** the laser module (`M6 T8888`; `M321` enters laser mode with a change to
it). The adapter tells the screens the kind (`machine_adapter_t.tool_kind`: none, probe,
laser, bit); the screens never test numbers. With the laser fitted, the Running screen's last
cell is the **laser power** from the status `L:` field's fourth value (`L:1, 1, 0, 20.0,100.0`
→ "LASER 20%"), not `S:` (the spindle's RPM, which reads 0 while lasering; the panel's live
screen showed SPINDLE "-" during a T8888 job, 2026-12-08). The `L:` order (mode, on, testing,
power %, scale %) is the Carvera Community Controller's reading; **a report captured while
lasering is still owed** to confirm that the fourth value is the power in percent.

### 4.3 The only bytes the bridge originates

1. **`?` (status request, read-only)** — every 1 s while **no app** is connected (the bridge
   is then the Z1's only client; without it the screen is dead with the laptop closed —
   the Z1 does not push status unsolicited: its periodic push is commented out, MZF
   `SerialConsole.cpp:529`). With an app connected, only if the app has not polled for 2 s,
   never during a file transfer, and only at a frame boundary of the app's stream.
2. **`!` (feed hold), optional, OFF by default** — §8.4.
3. **`version` (identity, read-only), at most once per link-up** — §4.6.
4. Toward the **app** only: a console line explaining a refusal (Z1 not connected, panel
   restarting).

Nothing on connect (no `\n;\n` flush as CCC does, no DTR, no `progress`), nothing on
disconnect.

### 4.4 Upload block size over USB (decided by bench step B4)

- **If the Z1 accepts 8192-byte blocks over USB** — nothing to do: Wi-Fi apps work
  through the bridge unchanged.
- **If it does not** — add a *re-blocker* in the bridge for USB mode only: when an app's
  `FILE_VIEW` reply announces `(n, 8192)`, forward `(ceil(size/128), 128)` to the Z1, then
  answer the Z1's per-sequence `FILE_DATA` pulls from the app's 8 KiB blocks (ask the app for
  block ⌈k·128/8192⌉, cache one block). The Z1 drives the sequence numbers either way, so this
  is a bounded state machine (~200 lines), and MD5 verification stays end-to-end. It is the
  one place the bridge would rewrite frames, so it is deliberately not written until B4
  proves it is needed. Download direction needs no change (§1.3).
- Throughput, for scale: a vendor-bulk FS/HS link is not the bottleneck; the ctrlboard's
  SD write rate is. **HW VERIFY** timings at B4/B5.

### 4.5 Discovery

The bridge listens on UDP `:3333` to learn the Z1's name and Wi-Fi address, ignoring its own
addresses. What it hears is the list to choose from in Settings > Machine
(`main/machine_choice.c`); it connects over TCP only to the one chosen, where that name was
last announced. A `*_panel` name is a machine on another Panel: chosen, this Panel takes that
Panel's one app connection, and does not announce a bridge of its own.

Otherwise another Panel's announcement says nothing about this one's machine. Only the
machine it is attached or paired to counts (`panel_id_beacon()`): the beacon whose name
matches the attached machine's, or the paired machine's while the attached one is unnamed,
or the only machine heard in the last 60 s.

It broadcasts `"<name>_panel,<panel-ip>,2222,<busy>,<Z1 state>"` once a second on each of
its subnets (Ethernet, and panel Wi-Fi when joined), only while it has a link to the Z1:
exactly the Z1's own five-field form ("Makera_Z1P_000123,192.168.2.22,2222,0,Idle"), so
every Makera app lists it and Spinnvill reads the `_panel` suffix as a second route to the
same machine. `busy` is 1 while an app is connected. Details and the `/info` document:
[FILLA-PANEL.md §11–12](FILLA-PANEL.md#11-network-identity-and-pairing).

**Subnet limitation.** A beacon is a subnet broadcast. On the bench the panel is on the wired
192.168.1.x network and the Z1's Wi-Fi on 192.168.2.x, so the panel never hears the Z1
(and the Z1's Wi-Fi apps never hear the panel). The name and Wi-Fi address then have to be
learned another way: join the panel's Wi-Fi to the Z1's network, relay the beacon, or set
them by hand (`panelctl.py pair <panel> --name Makera_Z1P_000123 --wifi-ip 192.168.2.22`).

### 4.6 Identity (read-only)

What a Z1 says about itself, and what the panel uses. All queries were sent through the
running panel (192.168.1.52:2222 → USB) on an idle Z1 Pro, after checking in MZF that
each is read-only.

| Query (frame type) | Reply | Read-only because | Panel uses it |
|---|---|---|---|
| `?` (0xA1) | `<Idle\|MPos:-1.0000,-1.0000,-1.0000,0.0000,0.0000\|WPos:184.7700,…\|F:0.0,3000.0,100.0\|S:0.0,10000.0,100.0,0,18.6,19.5,0,0,0,0\|T:1,0.007,-1\|L:0, 0, 0, 0.0,100.0\|C:4,1,0,1\|E:0,0,0,116,7675\|OTA:0,0>` | status query | **model** from `C:` first value: 1 Carvera, 2 Carvera Air, 3 Z1, **4 Z1 Pro** (MZF `Kernel.h`) |
| empty 0x71 | no 0x71 reply (status frames only) | — | — (the LPC pushes 0x71 to the ctrlboard every 5 s, MZF `SerialConsole.cpp:540`; the ctrlboard does not pass it on) |
| `model` (0xA2) | 0x90 `model = Z1, 4, 1, 0, Idle` | MZF `SimpleShell::model_command` only prints | not needed (same as `C:`) |
| `ftype` (0xA2) | `ftype = nc` | prints only | — |
| `version` (0xA2) | 0x90 `version = 1.1.4.0.1.13` | MZF's LPC `version_command` is a no-op (body commented out; MZF says 1.1.2), so the closed ctrlboard answers; CCC sends it on every connect | **firmware** |
| `net` (0xA2) | nothing | MZF `net_command` body commented out | — |

`OTA:` is not in the MZF LPC source: the ctrlboard appends it.

**Not available read-only over USB:** the machine's **name** and its **Wi-Fi address**. CCC's
`wlan -e` is ctrlboard-only and cannot be checked in source (it may scan), so it is not sent.
They come from the beacon (§4.5) or are set by hand.

**USB descriptors:** the panel reads the manufacturer, product and serial-number strings at
enumeration (`link_usb.c`) and logs them; the serial is the strongest pairing key. Its
content on a Z1 is **HW VERIFY** (first boot of this firmware).

**When the panel asks:** invariant 7 in `z1_bridge.c`. One `version` per link-up, only with
**no app connected**, the machine **Idle or Asleep**, fresh status, at most 3 tries 10 s
apart; the reply is consumed by the bridge (no app is there to see it). Everything else is
learned passively from frames already crossing the bridge.

## 5. Firmware structure (this adapter)

All under `firmware/filla-panel/main/adapters/makera_z1/`; the generic panel files are
listed in [FILLA-PANEL.md §4](FILLA-PANEL.md#4-firmware).

| File | Role |
|---|---|
| `z1_adapter.c` | the `machine_adapter_t` for the Z1; maps frames onto `panel_model` (state, position, tool, job, alarms, file transfers) |
| `z1_bridge.c` | TCP :2222 server, pass-through, taps, status polling, feed hold |
| `link.h`, `link_usb.c`, `link_tcp.c` | southbound byte stream (exactly one compiled in) |
| `z1_frame.c` | frame build/parse (CRC-16/XMODEM) |
| `z1_status.c` | status report parser, state names, halt-code text |
| `z1_discovery.c` | UDP :3333 listen + announce |

The G-code tool scanner (`main/gcode_scan.c`) is generic and lives in the panel core;
this adapter feeds it the bytes of every file transfer it sees.

`menuconfig` → *FillaPanel → Makera Z1 adapter*: link mode, Z1 address (TCP), listen
port, announce on/off, name/suffix, poll periods, feed-hold button.

## 6. Screen and 7. Halo

Generic; see [FILLA-PANEL.md §5–6](FILLA-PANEL.md#5-screen-landscape-800480). Z1 state
mapping into the panel's states:

| Z1 status word | Panel state | Notes |
|---|---|---|
| `Idle` | Idle | |
| `Run` | Running | |
| `Hold` | Feed hold | |
| `Pause` | Paused | |
| `Tool` | Change | `T:tool,tlo,target`: `target` is the bit to load, `tool` the one coming out |
| `Wait` | Waiting | |
| `Home` | Homing | |
| `Alarm` | Alarm | `H:` halt code text, or the last `ALARM`/`ERROR` console line |
| `Sleep` | Asleep | |

## 8. Safety rules

1. **Single owner.** The app connected through the bridge (Spinnvill, Makera Studio…) owns
   the machine. The bridge is not a second controller: it has no run and no confirm. Its
   only motion is the screen's jog, and only while the app is quiet and the machine at
   rest (rule 8). Other controls go **to the owning app** as requests (§9).
2. **No injected motion behind the app's back.** The bridge originates only `?` (read-only),
   one read-only `version` per link-up with no app connected (§4.6), if enabled `!` (§8.4),
   and the screen's machine controls under rule 8. All are whole frames written at a frame boundary under the same write lock as the
   app's bytes, so they can never split an app's frame or a file transfer.
3. **Disconnects are honest and inert.**
   - App disconnects → nothing is sent to the Z1; a running job keeps running (it would
     over Wi-Fi too). The screen keeps showing it. The bridge resumes read-only polling.
   - Z1 link drops (cable, power) → the bridge closes the app's socket immediately, so the
     app reports *disconnected / outcome unknown* instead of waiting on a silent stream.
     It never reconnects on the app's behalf and never replays anything.
   - Bridge reboots mid-job → the app sees a disconnect; the job continues on the Z1 (it
     streams from the ctrlboard's SD card, not through the bridge).
   - The E-stop stays hardwired; nothing in this box is in the safety chain.
4. **Feed hold from the touch screen: accepted, off by default, long-press only.**
   Justification from the firmware:
   - `!` is the LPC's realtime feed hold: decelerate and hold, no new motion, nothing
     discarded (MZF `SerialConsole.cpp:182`, enabled by `feed_hold_enable`, default on in
     grbl mode, `Kernel.cpp:211`). Sent only while the Z1 reports `Run`.
   - The Z1's own front button **halts** (aborts) a running job on a press
     (`MainButton.cpp:300-305`) — there is no gentle pause at the machine today. A hold on the
     screen fills that gap; **a short press of the Z1 button resumes from Hold**
     (`MainButton.cpp:316-318`), so the operator never needs the bridge to resume.
   - Caveats: the spindle keeps turning during a feed hold (motion only); the owning app sees
     state `Hold` it did not cause — Spinnvill's own Resume is admitted only from `Pause`
     (SV `src/machine/firmware/makera/commands.ts:439-442`), so resuming is the Z1 button's
     job; verify how Makera Studio shows it; the ctrlboard must forward `0xA1 '!'` to the LPC
     (**HW VERIFY**, B11).
   - Rejected: resume, `suspend`, tool-change confirm from the screen — each starts motion
     or changes a job, and belongs to the owning app or the Z1's button. (Stop, `0x18`, is
     now offered under rule 8.)
5. **Identity query.** At most one read-only `version` per link-up, never with an app
   connected, only Idle/Asleep (§4.6).
6. **The panel's own restarts never touch the Z1.** An update, `POST /api/v1/reboot` or the
   console's `reboot` first refuses unless the machine is idle and no file is moving
   (FILLA-PANEL.md §13), then closes the app's socket (shutdown, ≤ 500 ms) and restarts.
   Nothing is sent to the Z1; over USB it sees only its host disappear, which on an idle Z1
   did not reset or move it (§11 bench results). The panel's Wi-Fi settings are the panel's;
   nothing ever changes the Z1's network configuration.
8. **Machine controls on the screen** (the Machine controls button on the Ready screen;
   `CONFIG_FILLA_PANEL_Z1_MANUAL_CONTROLS`). The rules are Chris (didlawowo)'s, from his
   Pi panel relay for OpenSpindle (`tools/pi-panel/policy.py`, MIT), ported to
   `adapters/makera_z1/z1_policy.c` with his test cases in `test/host/test_policy.c`.
   - **Stop** (realtime `0x18`) is sent whenever the Z1 is linked, whatever the app is doing.
   - **Jog** (`$J X1 F0.1`: one axis, 0.01–10 mm, speed scale 0.01–0.25, the limits
     OpenSpindle's Makera adapter uses), **unlock** (`$X`) and **reset** (`reset`, which
     restarts the controller; the screen asks twice) only when all of these hold:
     - no file frame from the app for 5 s (and none open),
     - no command from the app other than `?` and `diagnose` for 2 s,
     - no `P:` (program playing) in the last status report,
     - that report is under 2 s old and shows Idle or Alarm.
   - A jog also needs Idle and millimetres: the C field's unit flag must read 0 (G21). The
     screen's distances are millimetres, and the controller reads them in its own unit mode.
   - The bridge decides again at the moment it sends, under the write lock; the greyed
     buttons are a courtesy. A press sends one command, nothing repeats, and presses closer
     than 0.4 s apart are dropped.
   - Bench result (2026-12-10, Z1 Pro fw 1.1.4.0.1.13 over USB, no app connected):
     `$J X0.1 F0.02` moved X 138.189 → 138.289 and `$J X-0.1` back; a second jog 12 ms
     later was dropped as too soon; a 50 mm jog was refused. Stop on an Idle Z1 put it in
     **Alarm**, which greyed jog ("unlock first"); unlock (`$X`) returned it to Idle.
     Still to check: Stop during a running job, and how an app connected through the panel
     shows motion it did not send.
   - **Gamepad jog** (Machine controls, the Gamepad jog switch): NuVoxel Machines' Step
     mode for a physical Z1, on the panel's own jog and the same rules. Armed only with the
     sticks centered and nothing pressed, never kept across a restart. Hold LB, then the
     left stick or D-pad for one X/Y step, right stick up/down for one Z step; back to
     center before the next, which waits for a status report of Idle sent after this one.
     RB + D-pad left/right picks the step, L3 the speed. B or X sends Stop and disarms; so
     does nothing else. Disarmed when the pad disconnects, the screen closes or a program
     starts. While armed the pad is not forwarded to Spinnvill.
   - Bench testing without the screen: `CONFIG_FILLA_PANEL_HTTP_MACHINE_CONTROL` (off in
     releases) adds `GET/POST /api/v1/machine/control` running the same calls.
   - **Machine diagnostics** (Panel settings → Diagnostics → Machine diagnostics;
     `CONFIG_FILLA_PANEL_Z1_DIAGNOSTICS`): what Makera's own Diagnose page does, with the
     commands MakeraZ1Firmware's `SimpleShell.cpp` takes. While the screen is open the bridge
     sends `diagnose` (read-only) every 0.5 s, as the Carvera Community Controller does, and
     shows the reply (frame `0x82`, parsed by `z1_diag.c`): limit switches, probe, tool
     length setter, E-stop, cover, extend input, spindle and power-supply temperatures.
     - Switch off (`M5`, `M802`, `M812`, `M822`, `M832`, `M852`): unless a program is
       being sent or played.
     - Switch on (`M801`/`M811`/`M851 S1-100` fans and extend output, `M821` light,
       `M831` probe laser): the same rules as jog, unlock and reset above.
     - Spindle (`M3 S1-14000`): those rules, Idle, and never with the wired probe (T0), the 3D probe (T9999) or the
       laser module (T8888) in the spindle.
     - Closing the screen, or a program starting, puts every output it switched back as the
       first reading after opening found it.
     - The 3D probe test switches on the probe laser (`M831`, the receiver) and shows the
       Probe input: pressing the stylus should turn its light from blue to green.
     - Anti-static: `M331.4` / `M332.4` (read off Makera's app; the diagnose reply does
       not report it, so the screen shows what the panel last set).
     - Laser pulse: hold to fire laser test mode (`M323`, released `M324`). The module fires
       at its configured test power, `laser_module_test_power` 0.01 (1% duty) on a Z1 and
       Z1 Pro (MakeraZ1Firmware `Laser.cpp`), only with the laser module in, in laser mode
       (status `L` mode set, entered from an app with `M321`), at Idle. The bridge ends a
       pulse held past 2 s.
     - `CONFIG_FILLA_PANEL_Z1_LOG_APP_COMMANDS` logs each text command an app sends through
       the panel (not `?` or `diagnose`) to `GET /api/v1/log`: how the anti-static commands
       were found.
   - **Camera relay** (`CONFIG_FILLA_PANEL_Z1_CAMERA_RELAY`): Makera's apps open the camera
     as a WebSocket on port 82 of the address they connect to. The panel passes :82 through,
     unchanged, to the Z1's own Wi-Fi address; the camera needs the Z1 on Wi-Fi.
9. **Never two controllers.** In USB mode, either turn the Z1's Wi-Fi off or never connect an
   app to the Z1's own Wi-Fi entry while the bridge is in use: whether the ctrlboard arbitrates
   USB and TCP clients is unknown (**HW VERIFY**, B8 — on an idle machine only).

## 9. Works without Spinnvill / works better with Spinnvill

Spinnvill is an optional layer. Filla IQ reporting (FILLA-PANEL.md §8) is separate
from both and works with any app.

| | Any app (Makera Studio, CCC, bitcue, z1mon) | With Spinnvill |
|---|---|---|
| Connect | pick `<name>_panel` from the machine list, or type the bridge's IP, port 2222 | same — Spinnvill's TCP transport, unchanged |
| Uploads | unchanged (8192-byte blocks; §4.4 if USB needs 128) | unchanged; Spinnvill always reads back, which also teaches the bridge the tool sequence |
| Screen: state, position, alarms, progress, current tool, bit-to-load color | **yes** — all passive | yes |
| Next bit before the stop | if the file was uploaded or read back through the bridge | always (read-back is mandatory in Spinnvill) |
| Bit colors / names | placeholder palette; TODO: from the Filla IQ bit catalog (FILLA-PANEL.md §8) | TODO: Spinnvill publishes its tool library (diameter, name, color) to the bridge |
| Jog / resume / confirm tool from the screen | **no** | TODO: the bridge sends a *request* to Spinnvill's host API; Spinnvill decides and sends the command over its own session (single owner preserved) |
| Job identity, multipart progress, ETA | line/percent/time from the Z1 | TODO: Spinnvill pushes run ID, part k/n, ETA |

What Spinnvill needs to work through the bridge: **nothing** (it already speaks TCP :2222).
Optional later, for the right-hand column: a small authenticated "bridge" endpoint on the
Spinnvill host (it already has an HTTP host with bearer auth, SV `docs/always-on-host.md`)
that the bridge can poll for tool/job metadata and post operator requests to. Separately,
Spinnvill's own USB transport needs a vendor-bulk path to see a Z1 at all (§1.4) — unrelated
to the bridge.

## 10. Open questions

| # | Question | How to answer |
|---|---|---|
| Q1 | Z1 USB descriptors: 303A:4002 vendor-bulk (CCC) or CDC (z1mon WebSerial)? Same on the user's firmware? | B1 |
| Q2 | Does opening the USB interface reset the ctrlboard or disturb a running job? | **Idle: no** (bench, 2026-12-08). Running job: still untested — B6 |
| Q3 | Does ws43 USB-C #1 output VBUS as host? If not, does the Z1 enumerate without it? (Else: a powered USB-C hub/Y-cable, or a carrier rev that feeds VBUS) | meter + B3 |
| Q4 | Does the Z1 accept 8192-byte upload blocks over USB? | B4 |
| Q5 | One TCP client at a time (bitcue) or several (z1mon)? Affects only TCP mode | B12 (idle) |
| Q6 | USB + Wi-Fi client at once: arbitrated, mixed, or refused? | **Idle: both work** (Spinnvill on Wi-Fi + the panel on USB). Under a job: untested |
| Q11 | What is in the Z1's USB serial-number string (pairing key)? | first boot of 0.2.0 (log line `usb: … serial "…"`) |
| Q12 | Does the panel's identity query (`version`) ever disturb anything? It is read-only in every source we have; watch the first sessions | B9 |
| Q7 | Does the ctrlboard forward `!` to the LPC? Does Makera Studio cope with an external Hold? | B11 |
| Q8 | Exact status fields on the user's firmware (E:, OTA:, 10-value S:) | capture in B1-B5 |
| Q9 | Second app: refuse immediately with a reason (needs a second accept task) or queue? | decide; queue for now |
| Q10 | ~~Name~~ — settled: FillaPanel, part of Filla IQ, with the Z1 as its first adapter | done |

## 11. Bench test plan (in order; stop at the first failure)

**Bench results, 2026-12-08** (Z1 Pro `Makera_Z1P_000123`, ctrlboard firmware
1.1.4.0.1.13; panel on PoE at 192.168.1.52; the Z1's Wi-Fi at 192.168.2.22:2222 with
Spinnvill connected over it):

- **Ethernet → panel → USB → Z1 status works**: `?` through the panel's TCP 2222 returns
  live status; the read-only queries in §4.6 answered as listed.
- **Plugging the panel into the Z1's USB on an idle Z1 did not reset or move it.** (A move
  to MPos −1,−1,−1 seen afterwards was the user moving it by hand.)
- **Wi-Fi and USB at the same time on an idle machine work**: Spinnvill's Wi-Fi session
  stayed up, with one ~3 s "status not responding" blip around the moment of plugging in,
  then normal.
- **Not yet tested:** whether opening USB disturbs a **running** job (B6), and two clients
  during a job (Q6).

Prerequisites: physical E-stop within reach, no tool in the spindle or a tool well clear
of the bed, nothing clamped, door closed. Record Z1 firmware version (LPC + ctrlboard),
macOS version, app versions. Every step starts with the machine idle.

**Without any ESP32 — Mac ↔ Z1 over a plain USB cable**

- **B1. Identify.** Plug the Mac into the Z1's USB port, Z1 on. `system_profiler
  SPUSBDataType` → record VID:PID, serial, class/interfaces/endpoints. `ls /dev/cu.*` — is
  there a serial device at all? (Answers Q1 and whether Spinnvill/z1mon WebSerial can work.)
- **B2. Talk, read-only.** With an app that can open it (CCC 2.3.0 if approved for install —
  it is the only known Z1-USB client; or Spinnvill if a vendor-bulk transport is added),
  connect and read status only. Watch the Z1 for any reset on connect/disconnect. Capture
  a protocol trace.
- **B3. Spinnvill over Wi-Fi as the baseline.** Same session plan with Spinnvill on TCP to
  the Z1 directly: connect, status, small air-cut job (spindle off, Z high), pause/resume,
  tool change prompt and confirm. This is the behavior the bridge must reproduce.
- **B4. USB upload block size.** Over USB, upload a small file with 128-byte blocks, read it
  back, compare MD5 (stock firmware may report a placeholder MD5 — compare bytes). Repeat
  with **8192-byte blocks**. (Answers Q4; decides §4.4.)
- **B5. USB job.** Over USB: upload + read back + `play` the air-cut file, watch the line
  counter, pause/resume, one tool change confirmed with the Z1's button, let it finish.
- **B6. USB unplug.** During an air-cut job, pull the USB cable. Expected: job continues;
  reconnect, status shows it still running. (Q2.)

**With the bridge — flash only after B1-B5 pass**

- **B7. Bridge bring-up, no Z1.** PoE on: Ethernet link + IP (check the IP101 loopback log
  line), display, touch, halo boot chase. Meter VBUS on USB-C #1 (Q3).
- **B8. Bridge ↔ Z1 over USB, no app.** Screen shows Idle + position; halo dim white. Jog
  with the Z1's own controls if any, or from an app on the Z1's Wi-Fi *only if Q6 is
  answered*; otherwise just home the machine and watch the state change.
- **B9. App through the bridge.** Spinnvill (TCP) → `<name>_panel`: connect, status, upload,
  read back, air-cut job, tool change, finish. Then the same with Makera Studio, then CCC.
  Check: the screen and halo track every state; next-bit shown; nothing else on the trace
  but the app's bytes and occasional `?`.
- **B10. Failure behavior.** During an air-cut through the bridge: (a) close the app — job
  continues, screen keeps tracking; (b) pull Ethernet — same; (c) pull the bridge's USB —
  app sees a disconnect at once, job continues; (d) reboot the bridge — same.
- **B11. Feed hold (only if enabled).** Air-cut, long-press HOLD → state Hold; short-press
  the Z1 button → resumes. Verify the app's view. (Q7.)
- **B12. TCP relay mode.** Z1 on Wi-Fi, choose it in Settings > Machine (by the name it
  announces): repeat B9 quickly. Then the same through another Panel (`<name>_panel`).

## 12. Enclosure

`hardware/filla-panel/` — see [FILLA-PANEL.md §7](FILLA-PANEL.md#7-enclosure). The
Z1-specific part is the `z1mount` tilt plate for the front of the Z1's base; its
dimensions are assumed and listed in that folder's README for measuring.
