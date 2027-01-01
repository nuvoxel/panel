# FillaPanel — machine-side panel

**SKU:** `filla-panel`

A touch screen with an LED ring that lives **on** a machine: a CNC, a printer, a laser.
It does three things:

1. **Shows the job.** Machine state, big enough to read from across the shop (idle,
   running, hold, change, alarm and why), position, the job's file, line and progress,
   and what is loaded now and what to load next.
2. **Bridges the machine onto wired Ethernet.** PoE in, one cable. Apps on the network
   connect to the panel exactly as they would to the machine; the panel passes every byte
   through unchanged.
3. **Reports to Filla IQ** (optional). Live status over the same MQTT stack FillaScan
   uses, so the dashboard's machine view and the bit / filament inventory can follow the
   job.

At a change — a bit on a CNC, a filament on a printer — the screen and the ring turn the
color of what to load next, and the other half of the ring shows what comes out.

It never starts, stops, moves or confirms anything on its own. E-stops stay hardwired.

Each kind of machine is a **machine adapter**. The first is the **Makera Z1 / Z1 Pro**:
see [FILLA-PANEL-MAKERA-Z1.md](FILLA-PANEL-MAKERA-Z1.md) for its feasibility study,
protocol, safety rules and bench plan.

## 1. Status

**Firmware 0.2.0-dev. Bench: Ethernet → panel → USB → Z1 status works on a Z1 Pro, and
the Z1's own Wi-Fi link (Spinnvill) and the panel's USB link work at the same time on an
idle machine** ([Z1 §11](FILLA-PANEL-MAKERA-Z1.md#11-bench-test-plan-in-order-stop-at-the-first-failure)).

| Part | State |
|---|---|
| Panel core (model, screen, halo, Ethernet, display, touch) | Builds offline for esp32p4. Board support is from the Media Keypad, where it is verified. Boots on the ws43 + backbox-poe (display, touch, halo, Ethernet bring-up). |
| Machine-adapter interface | Written (`main/machine_adapter.h`); one adapter |
| Identity and pairing | Learns the attached Z1's model, firmware and USB serial read-only; name and Wi-Fi address from its beacon or by hand; persisted, mismatch flagged (§11) |
| HTTP API, updates, panel Wi-Fi | API v1 (Spinnvill's contract, §12), push and pull updates with rollback (§13), panel Wi-Fi over the C6 (§11). Builds clean; **not yet flashed** (first install is over USB) |
| Makera Z1 adapter | Pass-through bridge + passive parser written; USB link **needs bench verification**; TCP relay link mirrors bitcue's proven arrangement. Protocol code has host tests. |
| Filla IQ MQTT reporting | Written, off by default (`menuconfig`); registers like FillaScan (pairing code on screen), pulls updates once registered. Server side partly missing (§8). |
| Bluetooth gamepad | BLE HID central on the P4 through the C6 (NimBLE over esp_hosted VHCI), pairing, bonds, standard-gamepad mapping, Spinnvill remote gamepad protocol v1 (§15). Protocol client tested against Spinnvill's own receiver; **Bluetooth untested on hardware**, and the ws43's factory C6 slave may not carry Bluetooth (§15) |
| Screen | Six screens on the Media Keypad's fonts and theme (§5); boots on the ws43. A demo mode cycles them without a machine. Not yet seen against a live Z1 |
| Enclosure | Parametric OpenSCAD; Z1 mount dimensions assumed, **measure before printing** |

## 2. Hardware

The same ws43 + backbox-poe stack as the Media Keypad, in a new printed housing.

| Component | Part | Interface |
|-----------|------|-----------|
| MCU | ESP32-P4 on the ws43 (Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3), 360 MHz, 32 MB PSRAM, 16 MB flash | — |
| Display | 4.3" 480×800 ST7701, run landscape 800×480 | 2-lane MIPI-DSI |
| Touch | GT911 capacitive | I2C |
| Ethernet | IP101GA on the backbox-poe carrier | RMII (P4 EMAC) |
| Power | 802.3af PoE on the backbox-poe carrier → 5 V | RJ45 |
| Status light | 24-LED halo ring (SK6812SIDE) behind a printed light guide | GPIO48 via 74AHCT |
| Machine link | USB host on the ws43's native USB-C #1 (P4 HS OTG) | USB 2.0 HS |
| Console | ws43 USB-C #2 (USB-UART) | UART0 |
| Wi-Fi (optional) | ESP32-C6 on the ws43 via esp_hosted | SDIO, 4-bit, reset GPIO54 |
| Bluetooth LE (gamepad) | the same C6, its controller reached over esp_hosted's VHCI (§15) | same SDIO link |
| Unused | audio codecs, microSD | — |

Pin map: `firmware/filla-panel/main/board.h`. Hardware details and open questions about
VBUS on USB-C #1: [FILLA-PANEL-MAKERA-Z1.md §3](FILLA-PANEL-MAKERA-Z1.md#3-hardware-mapping).

**Connectivity:** wired Ethernet (DHCP) is the panel's link. The panel's own Wi-Fi (through
the C6) is optional and off until configured; Ethernet stays preferred (§11).

**Firmware:** ESP-IDF 5.5.5 + LVGL 9 (FillaScan and FillaShelf use PlatformIO/Arduino; the
P4's MIPI-DSI, EMAC and USB host need IDF directly).

## 3. Architecture

```
                 ┌──────────────────────── FillaPanel (ESP32-P4) ─────────────────────────┐
 apps on the ──► │  machine adapter (exactly one compiled in)                             │ ──► machine
 network         │    e.g. Makera Z1: TCP :2222 ⇄ pass-through ⇄ USB | TCP link           │
 (Ethernet, PoE) │        │ observes (passive)                                            │
                 │        ▼                                                               │
                 │  panel_model — state, position, current / to-load / next, job, alarm   │
                 │        │                     │                       │                 │
                 │        ▼                     ▼                       ▼                 │
                 │   LVGL screen           24-LED halo         Filla IQ reporter (MQTT)   │
                 └────────────────────────────────────────────────────────────────────────┘
```

- **`machine_adapter_t`** (`main/machine_adapter.h`) — what an adapter provides: an id, a
  display name, the Filla IQ protocol it reports as, what gets swapped at a change (tool
  or filament), `start()`, and optional operator actions (today only `feed_hold`, which
  must refuse unless it is safe right now; NULL hides the button).
- **`panel_model`** (`main/panel_model.h`) — the machine-independent picture. The adapter
  writes it under a lock; the screen, halo and reporter read snapshots and never know
  which machine is behind it. States: idle, running, hold, paused, change, waiting,
  homing, alarm, asleep.
- **`gcode_scan`** — a generic streaming scanner that learns a job's change sequence
  (M6 / T*n*) from file bytes an adapter sees, so the panel can show the *next* bit before
  the machine stops for it.

**Single owner.** The app connected through the panel owns the machine. The panel
observes; the only bytes it may originate are the adapter's documented status polls and,
if enabled, a feed hold. The Z1 adapter's rules are in
[FILLA-PANEL-MAKERA-Z1.md §8](FILLA-PANEL-MAKERA-Z1.md#8-safety-rules).

## 4. Firmware

`firmware/filla-panel/` — ESP-IDF project, target esp32p4.

| File | Role |
|---|---|
| `main/main.c` | bring-up: NVS/netif → model → settings → mDNS → identity → update guard → halo/display/UI → adapter → Ethernet → panel Wi-Fi → HTTP API → Filla IQ → console |
| `main/panel_id.c` | which machine is attached, pairing, mismatch, hostname (§11) |
| `main/netcfg.c` | the panel's settings in NVS: Wi-Fi, hostname, admin token, gamepad target |
| `main/panel_wifi.c` | the panel's Wi-Fi station over esp_hosted (§11) |
| `main/mdns_lite.c` | minimal mDNS responder: `<hostname>.local` |
| `main/webapi.c` | the HTTP API (§12) |
| `main/ota.c` | idle gate and screen glue over nv_update (writer, restart, rollback) (§13) |
| `main/update.c` | release checks and installs from GitHub (§13) |
| `main/release_key.h` | public key that marks official releases (§13) |
| `main/console.c` | serial console (§14) |
| `main/memstat.c`, `main/psram_task.c` | `GET /api/v1/mem`; task stacks in PSRAM (§4, Memory) |
| `main/gamepad.c` | the pad as it is now, the pairing window, the link task that sends it to Spinnvill (§15) |
| `main/gp_ble.c` | the Bluetooth LE transport: NimBLE central, bonding, HID-over-GATT, battery, signal (§15) |
| `main/gp_hid.c` | HID Report Map parser and standard-gamepad mapping (pure C, host-tested) |
| `main/rgp.c` | Spinnvill's remote gamepad protocol v1 (pure C, host-tested; `test/host/rgp-spinnvill.sh` runs it against Spinnvill's receiver) |
| `tools/panelctl.py`, `tools/ota-push.sh` | push updates, reboot, Wi-Fi, pairing from a computer (§13) |
| `main/machine_adapter.h` | the adapter interface |
| `main/panel_model.c` | the model; derives the halo pattern; consumable colors |
| `main/gcode_scan.c` | streaming change-sequence scanner |
| `main/ui.c` | LVGL screens (§5) |
| `main/nuvoxel_logo.c`, `tools/gen-logo.py` | the boot splash's NuVoxel logo, generated from nuvoxel.com's SVG (§5) |
| `main/ui_demo.c` | UI demo mode: made-up machine data, off by default (§5) |
| `main/fonts/` | Roboto + Lucide TTFs, embedded; from the Media Keypad |
| `main/fp_icons.c`, `tools/gen-icons.py` | Lucide icons the keypad's font subset lacks (zap, now unused, and gamepad-2 for the pad), as A8 images generated from Lucide's SVGs |
| `main/fiq_report.c` | Filla IQ registration, MQTT reporter, update pull (§8, §13) |
| `main/bsp_ws43.c`, `eth.c`, `halo.c`, `board.h` | board support, from the Media Keypad (Apache-2.0) |
| `main/adapters/makera_z1/` | the Makera Z1 adapter ([details](FILLA-PANEL-MAKERA-Z1.md#5-firmware-structure-this-adapter)) |
| `test/host/` | host-compiled checks of the protocol code |
| `COMPONENTS.md` | third-party components and where the offline build finds them |

```sh
source ~/esp/esp-idf/export.sh
cd firmware/filla-panel
idf.py set-target esp32p4 && idf.py build     # Makera Z1 adapter, USB link (default)
idf.py menuconfig                             # FillaPanel → Machine, Filla IQ reporting, Z1 adapter options
./test/host/run.sh                            # protocol checks, no IDF needed
```

The build is offline: the IDF Component Manager is disabled, and the display/LED
components come from an existing local cache (`COMPONENTS.md`,
`FILLA_PANEL_COMPONENT_CACHE`). MQTT, cJSON and TLS are IDF's built-in components.

**Adding an adapter:** a folder under `main/adapters/<name>/` with a `g_machine_adapter`
definition, a choice entry under *FillaPanel → Machine* in `Kconfig.projbuild`, and an
`elseif()` in `main/CMakeLists.txt`.

**Updates, network, API:** §11–§14.

### Memory: internal RAM is the limit

The P4 has ~550 KB of internal RAM and 32 MB of PSRAM. Internal RAM is what runs
out: DMA descriptors, the Ethernet DMA ring, FreeRTOS TCBs and queues, IRAM code and
ISR state must live there, and when it ran out all TLS stopped (§13). So everything
that can live in PSRAM does:

* `malloc()` goes to PSRAM first at any size (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0`):
  LVGL's objects, styles and glyph cache, cJSON, MQTT and HTTP buffers, NVS. Code that
  needs internal or DMA memory asks for it with `heap_caps_malloc`.
* Task stacks are in PSRAM (`main/psram_task.h`): the panel's own tasks through
  `psram_task()`, ESP-IDF's (MQTT, NimBLE, lwIP, Ethernet RX, esp_hosted, the event
  loop, the console) by name through a link-time wrap of `xTaskCreatePinnedToCore`.
  Mapping flash turns the cache off on the P4 and needs an internal stack, so the HTTP
  server (OTA uploads), the update installer (a short-lived task per install),
  nv_update's restart and health tasks, esp_timer, the timer service, IPC and idle
  stay internal. A new task that calls `esp_ota_*` or `esp_partition_mmap` must too.
* Large static buffers carry `EXT_RAM_BSS_ATTR`.

`GET /api/v1/mem` shows where it goes (below); a bench build with
`sdkconfig.defaults.memtrace` adds every live allocation with its callers, which
`tools/memtrace.py HOST` groups by holder.

## 5. Screens (landscape 800×480)

Readable from 1–2 m across a shop: nothing smaller than 18 px, readouts 32–48 px,
headlines 56–96 px, the bit to load 200 px. Roboto's figures are tabular, so numbers
do not jitter as they count. The small Panel (`cyd/`, 320x240) runs these same screens:
`X()`, `Y()` and `L()` in `ui.c` give each its size there. The look is the Media Keypad's (§10): its indigo-to-blue
ground, glass cards, palette and fonts, laid out for landscape.

The screen is chosen from `panel_model` alone — no machine commands — by an `lv_timer`
on the LVGL task that reads a snapshot every 200 ms (`refresh()` in `main/ui.c`).

**Boot splash:** at power-on the NuVoxel logo, "FillaPanel" and "Firmware *version* ·
*machine*" cover the screen on the usual ground, while the halo does one sweep round the
ring in the logo's blue with a white head, then returns to its state (§6). The splash
stays at least 2 s and until the machine's first status, but never more than 4 s, then
fades (0.4 s) to whichever screen is already live underneath. It is UI only: the
network, the bridge and the adapter start beside it, and the screens refresh under it.
`build_splash()` in `main/ui.c`. The logo is `main/nuvoxel_logo.c` (520×63 ARGB8888,
~128 KiB of flash), generated by `tools/gen-logo.py` from nuvoxel.com's
`apps/web/public/nuvoxel-logo.svg` with the navy "NU" recolored white for the dark
ground (needs `rsvg-convert` and Pillow; rerun it if the logo changes).

**Status bar (every screen):** a state dot and word, the machine name; on the right
the gamepad once one is paired (§15: its icon and battery, green while it drives a
Spinnvill, "Away" when it is not connected, "Pairing… 42 s" while pairing, and an amber
**ARMED** chip while Spinnvill's last ack said armed), whether an app is connected through
the panel (its address), the link to the machine (USB / Wi-Fi) and the panel's Ethernet address.

| Screen | When | Shows |
|---|---|---|
| **Not connected** | no link, connecting, or linked with no status for 5 s | "Looking for / Connecting to / Waiting for the *machine*", the link detail, the panel's Ethernet address |
| **Ready** | idle, homing, asleep | "Ready" (or Homing / Asleep), firmware, the tool in the spindle with its color and description ("No tool" when nothing is loaded, the probe and the laser named, their number small under the name: "Probe · T9999", "Laser · T8888" in an amber frame, no caption, with the module's drawing), work or machine position X/Y/Z, and with no app connected the address to connect to (a connected app shows only in the header, as its icon and address) |
| **Running** | running, feed hold, paused, waiting | the bit cutting now on a card in its color ("Held with" / "Paused with" when stopped; the laser module as "LASER IN USE · Laser", its number small, the module's drawing on an amber card), the next change and its line (or "no more changes"), job name, percent and bar (amber while held), elapsed, time left (estimated from elapsed and percent; the row is hidden until it can be estimated), line, then X/Y/Z, feed and spindle RPM, or **LASER** power % with the laser fitted. When the job's file did not cross the panel the NEXT card is dropped, the tool card takes its room, and one quiet line says "File sent another way · next tool not known" ("Started another way" when even the file name is unknown) |
| **Tool change** | change | the whole screen in the color of the bit to load: "Tool change *k* of *n*", LOAD, the bit number at 200 px and its description, a chip in the color of the bit coming out, "Load T*n*, then confirm on the machine", and what comes after. A change to the laser module: amber screen, "Laser" with T8888 small beside it, the module's drawing, "Fit the laser module, then confirm on the machine". The halo matches (§6) |
| **Machine stopped** | alarm | red frame, the alarm text large, the code and what to do, position and tool |

For a filament adapter the same screens say "Filament change", "Printing with", F*n*.

Over every screen: the **status bar** (state, "Panel for *machine*" / "Wi-Fi *its address* ·
this panel *address*", "App *address*" while an app is connected, and the link; hold anywhere on the bar 0.6 s to open **Panel settings**: identity,
version, partition, addresses, the panel's Wi-Fi with an on-screen keyboard, and "Pair with
this machine" when a different machine is attached), and the **update overlay** (progress
bar while an update is written; "Restarting…" under the splash's NuVoxel logo before a
restart). §11, §13.

The touch **Hold** button (long-press 1 s) appears on the Running screen only while
running, and only when the adapter offers a feed hold
(`FILLA_PANEL_Z1_FEED_HOLD_BUTTON`, off by default).

**Orientation:** menuconfig → *FillaPanel → Screen → Screen orientation*: landscape
(default) or landscape flipped 180°. The screens are laid out for landscape only.

**Demo mode:** menuconfig → *FillaPanel → Screen → UI demo* (`FILLA_PANEL_UI_DEMO`,
off by default). The machine adapter and the Filla IQ reporter are **not started**;
a task writes sample states into the model every 6 s (configurable) — not connected,
connecting, no status, ready with no tool, ready with T1, running, feed hold, three
tool changes (T2, the probe, T3), running the last bit, paused, alarm, a change to the laser
module (T8888), lasering, a job whose file the panel never saw, a laser job started over
Wi-Fi, homing — with a sample bit catalog and a synthetic job fed
to `gcode_scan`, so the real screen and halo code render them. The status bar says
DEMO. Turn it off for real use (`idf.py menuconfig`, or set
`# CONFIG_FILLA_PANEL_UI_DEMO is not set` in `sdkconfig`, then build and flash).

## 6. Halo states

| Condition | Pattern | Color |
|---|---|---|
| Boot splash (once, 1.6 s, over whatever is underneath) | sweep: wipe round with a white head, then fade | NuVoxel blue |
| Booting / no link to the machine | chase | blue |
| Linked, no fresh status (>5 s) | chase | gray |
| Idle | solid, dim | white |
| Running | solid | green |
| Hold / paused / waiting | breathe | amber |
| **Change** | split ring: half **to load**, half coming out (breathe in the load color if nothing is in) | consumable colors (§8) |
| Homing | chase | cyan |
| Alarm | blink 2 Hz | red |
| Asleep | off | — |

A Panel with a shelf and no machine shows the shelf instead (`main/shelf/shelf_halo.h`):

| Condition | Pattern | Color |
|---|---|---|
| Programming a bay board | chase | blue |
| No 5 V, or a board does not answer | breathe | amber |
| Somebody is looking for a slot | breathe | white |
| It asks something (putting a tag on a spool) | breathe | amber |
| A spool was put in, its tag being read | chase, 10 s at most | gray |
| That spool is known | one sweep, 1.2 s | the spool's own |
| At rest | solid, dim | white |

Source of truth: `update_halo()` in `main/panel_model.c` (the boot sweep: `halo_sweep()`
in `main/halo.c`, started by the splash); keep this table in step with it.

## 7. Enclosure

`hardware/filla-panel/` — parametric OpenSCAD, our own design after the concept of
JourneyOnLabs/bitcue's housing (no files copied): a snap-together box that hangs on a
tilt mount, or sits on a table stand. It keeps the Media Keypad's ws43 + backbox stack
dimensions and the halo light guide, and adds the RJ45 (PoE) and ws43 USB-C #1 openings
with strain relief, facing down and away from chips and dust.

The box and the stand are machine-independent. The first mount is for the front of the
Makera Z1's base (`z1mount`); its dimensions are assumed and listed in that folder's
README for measuring. `./build.sh` writes `stl/filla-panel-*.stl`.

## 8. Filla IQ reporting

Optional (`menuconfig` → *FillaPanel → Filla IQ reporting*, off by default). The panel
works fully without it.

Same broker, auth and topic scheme as FillaScan (`firmware/scan-station/src/fiq_mqtt.cpp`):
MQTT over TLS to `mqtts://mqtt.fillaiq.com:8883`, username = device token, hardware id =
the eFuse MAC in lowercase hex.

| Topic | QoS / retain | Payload |
|---|---|---|
| `fiq/d/<hw>/status` | 1 / retained (also the last will) | `{"online":true\|false}` |
| `fiq/d/<hw>/telemetry` | 0, every 30 s | `{version, sku:"filla-panel", uptime, freeHeap, ipAddress, adapter}` |
| `fiq/d/<hw>/machine/<machineId>` | 0, on change (≥ 2 s apart) and every 30 s | the panel model, below |

```json
{
  "protocol": "makera", "adapter": "makera-z1", "machineName": "Z1-Workshop",
  "firmware": "…", "linked": true, "fresh": true,
  "state": "change", "stateWord": "Tool",
  "position": {"x": 112.5, "y": 40.25, "z": 3.0, "work": true},
  "feedRate": 0, "spindleRpm": 0,
  "consumable": "tool", "current": 1, "toLoad": 3,
  "job": {"active": true, "file": "gcodes/front-panel.nc", "line": 15433, "percent": 37,
          "elapsedS": 6120, "next": 5, "nextLine": 18820, "changesTotal": 4, "changesDone": 1},
  "alarm": {"code": 0, "message": ""}
}
```

`machine/<machineId>` is the channel FillaScan already uses to relay Bambu status; the
server's `handleMachineStatus()` stores it in `machines.liveStatus` after
`normalizeStatus(machines.protocol, payload)`.

For a Bambu printer each of `amsUnits` may carry `reads`, what the AMS says about reading
each slot's tag (`print.ams.tray_*_bits`), and the relay `readsOnInsert` and
`readsOnStartup`, the AMS's own settings:

```json
{"tray": 0, "loaded": true, "reading": false, "done": true, "bambu": true, "sinceFilled": true, "tagUid": "0102030405060708"}
```

A flag the printer has not sent is left out. On every report recorded so far `done` and
`bambu` are true for each loaded slot, tag or not, so neither shows that a tag was found.
`sinceFilled` is the panel's own: whether it saw a read finish after the slot was last
filled, left out until it has seen the slot change. `tagUid` is the printer's `tag_uid` as
sent, also for a tag it doesn't recognize; it may be left over from an earlier spool, so it
says what is in the slot only when `sinceFilled` is true.

`fiq/s/<hw>/machine/<id>/slot` also takes `{"requestId","command":"ams_get_rfid","amsId","slotId"}`:
read that slot's tag again. The panel announces it as `read_tag` in `capabilities.panel.commands`,
and sends it only while the printer is idle, the slot is loaded and no filament from that
unit is in the toolhead, since reading turns the spool.

The retained `fiq/d/<hw>/capabilities` lists, as `reads`, the protocols of the other
machines this firmware's gateway can read, from the one table in `main/gw_proto.h`:

```json
{"reads": ["zebra", "bambu", "ruida", "prusalink", "sdcp", "flashforge"]}
```

Firmware older than the list has no `reads`.

**FlashForge** (`flashforge`): not tried on a real printer.

It is written from the community's documentation of the
printers' local API and checked only against published example answers (`test/host`).

- Config: `{"protocol":"flashforge","ip":"…","serialNumber":"…","checkCode":"…"}`. The
  address must be a private one. The check code is never logged or sent on.
- The panel sends one request, `POST /detail` on port 8898, and no commands: every 5 s, or
  every 30 s while the printer refuses or does not answer. The whole exchange has 3 s and
  6 KB; a longer, deeper or cut-off answer is not read.
- What goes up is `{"flashforge":{"code":0,"message":"…","detail":{…}}}`, where `detail`
  holds only the fields in `main/flashforge_status.c`. The cloud registration codes, the
  addresses, the camera's URL and the printer's name and location stay on the panel. A
  refusal goes up as its `code` and `message`; no answer, or one that cannot be read, as
  `{"state":"offline","message":"…"}`.

**Server side — TODO, not built:**

- a `makera` value in `machine_protocol` and a plugin in `web/src/lib/machines/plugins/`
  that maps the payload above onto `NormalizedMachineStatus` (state words, `position`,
  `spindleRpm`, `feedRate`, `error`);
- registering a panel as a device: the panel now registers exactly as FillaScan does
  (`POST /api/v1/devices/pair` with `{hardwareId, sku:"filla-panel", firmwareVersion,
  firmwareChannel, capabilities}` → `{deviceToken, paired, pairingCode,
  expiresInSeconds}`; the code is shown on the idle screen and in settings; pair status on
  `fiq/s/<hw>/pair/status`, machine id on `fiq/s/<hw>/config`). Token, machine id and
  paired flag persist in NVS (`fp_fiq`); the Kconfig token and machine id remain overrides.
  But telemetry from a hardware id that is not a scan station is still ignored
  server-side (`resolveStation()`);
- Firmware does **not** come from the platform (no `/firmware/check`, no image URL to
  download): it comes from GitHub Releases, §13. nuvoxel.com may only *ask* for an
  official release to be installed (`fiq/s/<hw>/update/install`, §13 "Updates asked for
  by nuvoxel.com").
- Unlike FillaScan the panel burns **no** eFuse HMAC key: its identity is the eFuse MAC
  and the device token in NVS.

Telemetry and the machine payload now also carry the identity: `machineModel`,
`machineSerial`, `machineWifiIp`, `pairing`, `hostname`, `ethernetIp`, `wifiIp`.

### Colors

Placeholder palette today: T1 red, T2 orange, T3 yellow, T4 green, T5 blue, T6 violet,
T7 pink, T8 teal (repeating); the probe white; no tool gray; the laser module warning amber
(#FFB800) — which numbers are the probe, the laser and "none" is the adapter's to say
(`machine_adapter_t.tool_kind`; the Z1's T0, T8888 and −1). The panel model has a
small catalog (`panel_model_set_consumable_info()`: description and color per number,
T0–T15) that overrides the palette and gives the screens a description ("60° V-bit,
0.1 mm tip"). Spinnvill fills the descriptions and the bits' drawings through
`PUT /job` (§12); colors still come only from the demo. The intent is that Filla IQ
supplies colors too:

- **Bits:** the CNC bit catalog (`cnc/bits.yaml`, heading for the inventory tables)
  already records each bit's `ring_color`; the job's tool table maps T*n* to a bit key.
  The panel would receive T*n* → {color, name, bin} for the running job on its config
  topic, and could report the bits a job used so inventory sees wear.
- **Filaments:** the spool's `color_hex` from Filla IQ inventory, or the AMS slot color a
  Bambu adapter reports.

## 9. Future adapters (notes only — nothing built)

Filla IQ already talks to these machines from the server or from FillaScan; a panel
adapter would observe the same data from beside the machine.

- **Bambu** (local MQTT `device/<serial>/report`, as FillaScan's `bambu_mqtt.cpp` relays
  today): state, layer progress, AMS tray in use and next tray → filament colors at a
  change. Not a bridge — the printer has its own network; the panel would be a client.
- **Klipper** (Moonraker websocket): print state, `print_stats`, toolchanger / MMU
  status. Client, not bridge.
- **GRBL / other serial CNCs:** the Z1 pattern again — a TCP-to-serial pass-through with a
  passive parser, over the same USB host port.

An adapter that is a client rather than a bridge simply does not open a northbound port.

## 10. Credits

- The screens' foundation: the Media Keypad's UI ([nuvoxel/MMKeypad](https://github.com/nuvoxel/MMKeypad)
  `firmware-idf/main/ui.c`, Apache-2.0) — its design tokens (ground gradient, glass
  surfaces, palette, button and dot styles), type roles extended for distance, and
  its fonts copied unchanged into `main/fonts/`: the embedded Roboto Regular/Medium
  TTFs (`mmk_roboto.c`; Roboto is Apache-2.0) and the Lucide icon subset
  (`mmk_lucide.c`; Lucide is ISC/MIT), rendered with LVGL's Tiny TTF engine as the
  keypad does on large panels.
- The boot splash: the Media Keypad's NuVoxel splash (`ui_splash()` in
  [nuvoxel/MMKeypad](https://github.com/nuvoxel/MMKeypad) `firmware-idf/main/ui.c`,
  Apache-2.0) — a centered logo on a full-screen layer over the already-built UI,
  removed by an LVGL timer. The keypad's `splash.png` bakes the logo onto a white field
  and its `logo.png` has the navy "NU", which vanishes on this dark ground, so the panel
  takes the same artwork from its vector source instead, the NuVoxel logo on nuvoxel.com
  (`apps/web/public/nuvoxel-logo.svg`), with "NU" in white.
- Board support (`bsp_ws43.c`, `eth.c` with the IP101 rev-C loopback fix, the halo LED
  plumbing, pin map) and the light-guide outline: the Media Keypad,
  [nuvoxel/MMKeypad](https://github.com/nuvoxel/MMKeypad) (Apache-2.0).
- The idea of a relay with a screen that Makera Studio connects through, the bit-color
  tool change, the screen set (cutting now / next, load in the bit's color with what
  comes out, machine stopped with the reason) and the housing concept:
  JourneyOnLabs/bitcue (GPL-3.0; no code, assets or 3D files copied — ours is written
  from its README, screenshots and photos).
- Makera protocol facts: MakeraInc/MakeraZ1Firmware, Carvera-Community/Carvera_Controller,
  ChanSmith/z1-monitor, and Spinnvill's `src/machine/firmware/makera/`.

## 11. Network, identity and pairing

**Links.** Ethernet (DHCP) is the panel's link. Panel Wi-Fi runs **beside** it when
configured, never instead: the Wi-Fi interface has route priority 10 against Ethernet's
50, so the default route stays on Ethernet while it is up. The bridge (TCP 2222), the
HTTP API (80), mDNS and the discovery beacon listen on every interface; the beacon goes to
each interface's subnet. Nothing is forwarded between the two networks. Panel Wi-Fi is
the **panel's** network; nothing here ever changes the Z1's own Wi-Fi.

**Panel Wi-Fi** (`CONFIG_FILLA_PANEL_WIFI`, default on): the ws43's ESP32-C6 through
esp_hosted 2.13.1 + esp_wifi_remote over SDIO (the Media Keypad's setup: 4-bit, 40 MHz,
reset GPIO54 active-high). The hosted link to the C6 is brought up only when an SSID is
configured (lazily, at the first `esp_wifi_init`); with no SSID the panel never starts Wi-Fi.
The C6 runs the esp_hosted slave firmware the ws43 ships with, as on the Media Keypad;
the same link carries the gamepad's Bluetooth (§15), and whichever starts first brings it up. Settings live
in NVS (`fp_net`: `ssid`, `pass`); the password is never logged or returned. Changes apply
at once, no restart, and are refused unless the machine is idle (the gate in §13). Set it
by `POST /api/v1/wifi`, the settings screen (long-press the status bar; on-screen keyboard),
or the console (`wifi set`). No static IP yet: DHCP only.

**Hostname and mDNS.** `fillapanel-<machine slug>` (`Makera_Z1P_000123` →
`fillapanel-z1p-000123`), or `fillapanel-<last 3 MAC bytes>` until a machine is known, or an
override (`POST /api/v1/hostname`, console `hostname`). Used for DHCP (from the next lease)
and answered by a small built-in mDNS responder as `<hostname>.local` (A records only).
It is also the panel's **ID** in the API and for the remote gamepad.

**Identity of the attached machine** (Z1 details: [Z1 §4.6](FILLA-PANEL-MAKERA-Z1.md#46-identity-read-only)).
The adapter learns, read-only: model (status `C:`), firmware (`version`), and the USB
serial string at enumeration. A Z1's **name** and **Wi-Fi address** come only from its UDP
3333 beacon, which reaches the panel only when the panel shares the Z1's subnet (e.g.
panel Wi-Fi on the Z1's network); otherwise set them by hand (`POST
/api/v1/machine/pair {"name", "wifiIp"}`, console `pair name|wifi-ip`, or
`CONFIG_FILLA_PANEL_Z1_MACHINE_NAME`).

**Pairing.** NVS `fp_pair` keeps the machine the panel belongs to (name, model, firmware,
Wi-Fi address, USB serial). The first identified machine is adopted (`new`, then `ok`).
A different one (USB serial differs, else name differs) is `mismatch`: the status bar
says "Different machine: … (paired: …)", `/info` says `"pair":"mismatch"`, and the pairing
is **not** overwritten until someone accepts it (settings screen button, `POST
/api/v1/machine/pair {"action":"accept"}`, console `pair accept`).

**Discovery beacon** (UDP 3333, every second, each interface, only while the machine link
is up), exactly the Z1's five-field form:

```
<Z1 name>_panel,<panel ip>,<bridge port>,<busy>,<Z1 state>
Makera_Z1P_000123_panel,192.168.1.52,2222,0,Idle
```

`busy` is 1 while an app holds the bridge; the state is the Z1's state word, `Unknown`
when stale. Until the name is known the hostname stands in
(`fillapanel-a1b2c3_panel`). Spinnvill reads the `_panel` suffix as a route to the machine
named before it, and its parser takes four or five fields only, so everything else is in
`GET /api/v1/info`.

**Status bar.** "Panel for Makera_Z1P_000123" over "Wi-Fi 192.168.2.22 · this panel
192.168.1.52", the app and link icons on the right. Long-press the bar for settings.

## 12. HTTP API (version 1)

**One source of truth.** The contract is Spinnvill's *Panel API, version 1*
(`docs/fillapanel.md` in Spinnvill, branch `spinnvill/feat/remote-gamepad`), which this
firmware implements. This section mirrors it as built and adds the panel's
**extensions**, which Spinnvill ignores. If the two disagree, change both.

Plain HTTP on port 80 (`CONFIG_FILLA_PANEL_HTTP_PORT`), paths under `/api/v1`, JSON
answers, `Cache-Control: no-store`, CORS `*`. Calls that change anything need
`Authorization: Bearer <admin token>`: 16–64 printable ASCII characters without spaces,
set by the console (`token set`) or `CONFIG_FILLA_PANEL_ADMIN_TOKEN` (NVS wins). It is
compared in constant time (SHA-256 digests) and never logged; a wrong token costs 500 ms.
The token is **optional**. The Z1 itself asks nothing of anyone on its network, so an
open panel does the same: with no token configured, every call is accepted without one,
and `/info` reports `adminConfigured: false`. Setting a token locks the changing calls.

**Refusals:** any non-2xx with

```json
{ "error": "busy", "reason": "The machine is running a job.", "detail": "machine_running" }
```

| `error` | HTTP | `detail` (stable, extension) |
|---|---|---|
| `unauthorized` | 401 | `unauthorized` (missing or wrong token) |
| `busy` | 409 | idle gate: `file_transfer`, `machine_state_unknown`, `machine_running`, `machine_hold`, `machine_paused`, `machine_tool_change`, `machine_alarm`, `machine_waiting`, `machine_homing`, `job_active`; panel: `update_in_progress`, `restart_pending`, `no_machine` |
| `invalid` | 400 / 411 | `bad_request`, `bad_size`, `bad_image`, `incomplete` |
| `unsupported` | 404 / 405 / 501 | `not_found`, `method_not_allowed`, `gamepad_unsupported`, `wifi_unavailable` |
| `failed` | 500 | `write_failed`, `no_ota_slot`, `no_memory`, `no_session`, `save_failed` |

`reason` is a sentence to show as written (≤ 200 characters). **Success** is 2xx with
`{"message": "…"}` (≤ 300 characters) plus any fields listed below.

### `GET /log` — never needs the token

The panel's recent log (64 KiB by default, `CONFIG_FILLA_PANEL_LOGBUF_KB`) as plain text,
colors stripped — the same lines the serial console prints. `?since=N` returns only text
after byte offset N; the reply's `X-Log-Next` header is the N for the next call, and
`X-Log-First` the oldest offset still held (a gap means older text was overwritten).
`panelctl.py log HOST [-f]` prints it, and follows it with `-f`.

### `GET /mem` — never needs the token

Where the RAM goes: `heap` (internal, dma, psram: total, free, largest block, least
ever free, used), `internalRegions`, `tasks` (each task's stack size, least-ever free
bytes, and whether the stack is `internal` or `psram`), `stacksInternal`/`stacksPsram`,
`marks` (free memory at named points of boot and when the nuvoxel.com and Bambu links
first came up) and `display` (LVGL redraws since boot: count, average and worst ms
from render start to the end of the flush). `GET /mem/trace` answers 404 unless the
firmware was built with `sdkconfig.defaults.memtrace`.

### `GET /screen` — never needs the token

What the display shows now, as a 24-bit BMP (800×480 landscape, about 1.15 MB), rendered
again by LVGL (`lv_snapshot`) in the orientation a person facing the panel sees, with the
top layer (settings page, keyboard) blended over the screen. `X-Screen-Seq` counts captures.
It takes the LVGL lock for the render (tens of ms); poll it no faster than every second or two.

### Halo over the API

`/info` carries `"halo": {"pattern", "color", "color2", "brightness", "leds": 24}` — what
the ring is showing now, so a client can draw a matching animation. The patterns, as
`halo.c` renders them on a 25 ms tick:

| pattern | what it does |
|---|---|
| `off` | dark |
| `solid` | every LED `color` |
| `breathe` | whole ring `color`, level 0.15 → 1 → 0.15 on a cosine, 2.5 s period |
| `chase` | a comet in `color`: head moves one LED per 50 ms (1.2 s a lap), 6-LED linear fading tail |
| `blink` | whole ring `color`, 250 ms on / 250 ms off |
| `split` | LEDs 0–11 `color` (bit to load), 12–23 `color2` (bit coming out) |

LED 0's physical position on the ring is not confirmed yet (see `halo.c`).

### `GET /info` — no token

```json
{
  "product": "FillaPanel", "api": 1, "id": "fillapanel-z1p-000123",
  "version": "0.2.0-dev", "uptimeS": 5321,
  "machine": {
    "adapter": "makera-z1", "attached": true, "name": "Makera_Z1P_000123",
    "model": "Z1 Pro", "wifiIp": "192.168.2.22", "link": "usb",
    "pair": "ok", "pairedName": "Makera_Z1P_000123",
    "firmware": "1.1.4.0.1.13", "serial": null, "usbSerial": null, "linkState": "up",
    "linkDetail": "USB 303a:4002", "fresh": true, "state": "idle",
    "stateWord": "Idle", "jobActive": false
  },
  "network": {
    "ethernet": { "up": true, "ip": "192.168.1.52" },
    "wifi": { "configured": true, "up": false, "ssid": "Shop", "ip": null, "rssi": null,
              "passwordSet": true, "available": true },
    "httpPort": 80
  },
  "system": { "state": "normal", "progress": -1, "message": "" },
  "idle": { "ok": true, "reason": null, "detail": null },
  "adminConfigured": true,
  "gamepad": { "supported": true, "checked": true, "pairing": false,
               "paired": { "name": "Xbox Wireless Controller", "address": "a4:c1:38:00:00:01" },
               "connected": true, "battery": 80, "rssi": -61,
               "spinnvill": { "host": "192.168.1.10", "port": 7731, "linked": true, "armed": false },
               "detail": "Gamepad connected", "pairingLeftS": 0 },
  "panel": { "announcedAs": "Makera_Z1P_000123_panel", "hostname": "fillapanel-z1p-000123",
             "sku": "filla-panel", "hardwareId": "30eda0a1b2c3", "project": "filla_panel",
             "built": "Dec  8 2026 14:48:00", "idf": "v5.5.5", "partition": "ota_0",
             "imageState": "valid" },
  "bridge": { "port": 2222, "appConnected": true, "appIp": "192.168.1.10",
              "transferActive": false },
  "fillaiq": { "enabled": false, "registered": false, "pairingCode": null }
}
```

Contract fields as Spinnvill specifies them: `machine.name` and `pairedName` are `""`
when unknown; `machine.link` is how the panel is built to reach the machine (`usb` or
`tcp`; `machine.attached` and the extension `linkState` say whether it is up); every IP is
a private, link-local or loopback IPv4 or `null`; `system.state` is `normal`, `updating`,
`update-pending` or `restarting`, `progress` 0–100 while updating else −1; `idle` is the gate
in §13 plus the panel's own update/restart. `gamepad` is §15: `supported` is false when the
firmware or the C6 has no working Bluetooth (the extension `detail` says why); the
extension `checked` is false until Bluetooth has really been tried — the C6 is only woken
when a pad is paired or bonded, so before that `supported: true` means "not ruled out", `connected`
only while reports flow on a live link, `battery` and `rssi` `null` when unknown;
`spinnvill` is the stored target with `linked` (a session is open: acked within the last
second) and `armed` (that ack said armed), or `null`, never the key. Extensions: everything
under `panel`, `bridge`, `fillaiq`, `network.httpPort`, `wifi.passwordSet`/`available`,
`idle.detail`, `gamepad.detail`/`pairingLeftS`, and `machine.firmware`…`jobActive`.

### Calls with the token

| Call | Body | Success | Notes |
|---|---|---|---|
| `GET /auth` | — | 200 | checks the token |
| `POST /wifi` | `{"ssid": "Shop", "password": "…"}` | 200 | idle gate; `ssid` ≤ 32, `""` forgets; `password` 8–63, or `""` = open network, or keep the stored password when the SSID is the stored one. Extension: `{"clear": true}` forgets |
| `POST /reboot` | none (any body is ignored) | **202** | idle gate; the app's socket is closed first, screen shows "Restarting…"; the machine is never touched |
| `POST /ota` | image, `application/octet-stream`, `Content-Length` required | 200 `{message, restart: "now"\|"deferred", waitingFor}` | §13 |
| `GET /update` | — | 200 `{running, image, source, checked, checkedSecondsAgo, latest: {version, tag, official, signer, label, newer, size, minDriverProto} \| null, error, errorCode, installing, restartPending}` | §13 |
| `POST /update/check` | — | 202 `{message}` | §13 |
| `POST /update/install` | `{allowUnofficial?}` | 202 `{message}`; 409 `confirm`/`unofficial`, 409 `busy` | §13 |
| `GET /crash` | — | 200 the stored core dump (ELF, `application/octet-stream`); 404 `no_crash` | §13 |
| `DELETE /crash` | — | 200 `{message}`; 501 `no_coredump_partition` | §13 |
| `POST /gamepad/pair` | — | 200 `{message}` | opens a 60 s pairing window (§15); a newly paired pad replaces the old one. 501 `unsupported` (`gamepad_unsupported`) when Bluetooth is not available, with the reason |
| `DELETE /gamepad` | — | 200 `{message}` | forgets the pad (its bond too) and disconnects it; 501 as above when there is no Bluetooth and no pad |
| `PUT /gamepad/spinnvill` | `{"host": "192.168.1.10", "port": 7731, "key": "<32 hex>"}` | 200 | stored in NVS (`fp_net`: `gp_host`, `gp_port`, `gp_key`); key never returned or logged. The panel says bye to the old destination, if any, and starts a session at once |
| `DELETE /gamepad/spinnvill` | — | 200 | says bye, stops sending and forgets it |
| `GET /wifi` (ext.) | — | 200, the `network.wifi` object | |
| `POST /machine/pair` (ext.) | `{"action": "accept"\|"forget"}` or `{"name": "…", "wifiIp": "…"}` | 200 | `no_machine` (409) when accepting with nothing identified |
| `GET /machines` (ext., no token) | — | 200 `{chosen: {kind, id, name}, machines: [{kind, id, name, ip?}]}` | what this Panel is for and what it can be for; `kind` is `none`, `usb`, `network` or `linked` |
| `PUT /machines` (ext.) | `{"kind", "id"}` of one in the list, or `{"kind": "none"}` | 200 `{message}`; 409 while the current machine runs a program, a file is being sent, or an app is connected | §11 |
| `POST /hostname` (ext.) | `{"hostname": "shop-z1"}` or `{"hostname": null}` | 200 `{message, hostname}` | 1–32 of `a-z0-9-`; null derives it again |
| `PUT /job` (ext.) | `{"title": "…", "tools": [{"number", "name", "kind", "diameter", …}]}` | 200 | any machine state; see below |
| `DELETE /job` (ext.) | — | 200 | forgets the job's tools and title |

### `PUT /job` — what the app calls the job and its tools

The Z1 only says which tool **number** is in the spindle. The app that sends a job knows
what each number is, so it tells the panel, and the screens name the bit and draw it:
"T4 · Corn bit Ø0.6 × 3 mm" beside a side view of a 1/8" shank tapering to a 0.6 mm cutter.
The Ready screen's tool card, the run screen's tool card and its NEXT card, and the tool
change screen (the bit to load, drawn large) all show them.
Spinnvill sends it as each run starts, when it reaches the machine through the panel or
finds the panel on the network.

```json
{ "title": "monitor-v1-board · Plate 1", "file": "spinnvill-….nc",
  "tools": [ { "number": 4, "name": "Corn bit Ø0.6 × 3 mm", "kind": "flat end mill",
               "diameter": 0.6, "fluteLength": 3, "shankDiameter": 3.175 },
             { "number": 1, "name": "Triangular engraving bit 30° × 0.1 mm tip", "kind": "engraving",
               "diameter": 0.1, "shankDiameter": 3.175, "tipAngle": 30, "tipDiameter": 0.1 } ] }
```

- **`tools`** (required, body ≤ 8 KB) replaces what the panel knew; numbers it leaves out
  are forgotten. Numbers 0–15 are kept (`PM_CATALOG_MAX`); others (the Z1's T8888 laser,
  T9999 probe rod) are skipped, as the screens already name them. `name` is shown as
  given (≤ 63 bytes). Sizes are millimeters: `diameter` the cutting diameter (for a V-bit
  its tip), `fluteLength`, `shankDiameter` (3.175 when absent), `tipAngle` the included
  angle of a V-bit's or drill's point in degrees, `tipDiameter` the flat at a V-bit's point.
- **`kind`** picks the drawing: *ball* → ball end; *drill* → 118° point (or `tipAngle`);
  *engrav*, *chamfer*, *v-bit*, *dovetail*, *tapered* → a cone to the tip; *laser* and
  *probe* → none; anything else → a flat end. No `diameter`, no drawing.
- **`flutes`** (1–12) sets the helix: one wide spiral for an O-flute, more and narrower
  grooves for more flutes (a 45° helix, drawn as it wraps the cylinder). A **corn** bit
  (its name says so) is knurled instead. **`coating`** colors the cutting part: TiN gold,
  blue ("Nano blue"), DLC near black, AlTiN/TiAlN violet-gray, else bare carbide; without
  one, "TiN" in the name counts.
- **Probes.** A tool whose `kind` says *probe* sets which probe the machine's probe number
  (T9999 on the Z1) is, from its name: *rod* → the conductive probe rod, *wired probe*
  (not 3D) → the wired Z probe, else the 3D touch probe. Each is drawn whole, after the
  real parts: the 3D probe's steel body with its green LED ring, USB-C port and set screw, and
  the ruby stylus; the wired probe's shank pin and flange, glossy black clamp block with its
  slot window and screwed hump where the coiled cable leaves, steel nose and gold spring pin; the rod's plain 1/8" pin through a
  black molded T-block whose cable leaves its side. With no job described
  the probe is named but not drawn. Its name (without "Makera") is the small line.
- **Names.** A bit goes by its number ("T4", big) with its name under it. The laser and the
  probe go by what they are ("Laser", "Probe") with the number small ("T8888"): for them
  the number is the machine's bookkeeping, not something to read across the room.
- **Drawing.** Round parts are shaded as lit metal cylinders (dark rims, a highlight left of
  center), the shank's top is chamfered, cones and balls are shaded row by row. LVGL here
  has two-stop gradients (`CONFIG_LV_GRADIENT_MAX_STOPS=2`), so a cylinder is four
  gradient strips along a lighting curve. The laser module (the adapter's laser number,
  T8888 on the Z1) is drawn whole without any data: black body, yellow warning label,
  nozzle and air fitting.
- **`title`** replaces the uploaded file's name on the run screen. With `file` (a base
  name) it applies only to that file; it is forgotten when the job ends.
- The catalog lives in RAM: a restart forgets it until the next run sends it again.

**Differences from Spinnvill's proposal, on purpose:**

1. `POST /ota` is also refused (409 `busy`) while the machine is **not idle**, not only while
   another update runs: writing flash stalls the panel's relay for milliseconds at a time,
   and an app streaming a file through the bridge must not see that. Spinnvill shows the
   reason; it does not need to change. The gate is checked again every 64 KiB.
2. An image larger than the panel's OTA slot (**4 MB**, not 8 MB) is 400 `invalid`
   (`bad_size`).
3. Refusals carry an extra `detail` code; successes may carry extra fields.

## 13. Firmware updates

The writer, the idle-gated restart, the rollback guard and the release check are the
shared **nv_update** component (github.com/nuvoxel/nv-update, Apache-2.0), the same on
every NuVoxel device. `main/ota.c` is the Panel's glue (what idle means, what the screen
shows); `main/update.c` pulls releases.

**Partitions:** `ota_0` and `ota_1`, 4 MB each (an image is ~1.8 MB). The bootloader is
built with **app rollback** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`), so the **first
install of this firmware must be over USB, bootloader included** (`idf.py flash`); after
that every update can go over the network.

**Idle gate** (`ota_gate()`): an update, a restart or a Wi-Fi change proceeds only when no
app is moving a file through the bridge and the machine, if attached, has reported fresh
status (≤ 5 s) and is Idle or Asleep with no job active. A machine that is not attached
does not block. Refusals name the reason (codes in §12).

**Push** (`POST /api/v1/ota`): the image's header is buffered and checked before anything
is erased (ESP image magic, chip = ESP32-P4, app descriptor magic, project name
`filla_panel`, size ≤ the slot), then streamed into the spare slot with
`esp_ota_write`; `esp_ota_end` verifies the image's checksum/hash. The screen shows a
progress bar. When the image is good the boot partition switches and the panel restarts
at once if idle, otherwise it shows "Update ready · Restarts when idle: …" and restarts as
soon as the gate passes.

```sh
export FILLA_PANEL_TOKEN=…            # or ~/.config/fillapanel/token
tools/ota-push.sh 192.168.1.52      # build, then push and wait for the new version
tools/ota-push.sh 192.168.1.52 --reboot
tools/panelctl.py info|auth|push|reboot|wifi|pair|hostname 192.168.1.52 …
```

**Pull** (GitHub Releases): the panel reads
`CONFIG_FILLA_PANEL_RELEASE_BASE/latest/download/manifest.json` (default
`https://github.com/nuvoxel/panel/releases`) two minutes after the network comes up and
then every `CONFIG_FILLA_PANEL_UPDATE_CHECK_H` (24) hours, and picks the build whose
`image` is `CONFIG_FILLA_PANEL_IMAGE_ID` (`nuvoxel-panel-ws43`). No NuVoxel server is
involved. The manifest format and release steps are in nv_update's `docs/`.

* **Labels:** every release is labelled **NuVoxel** (its `manifest.json.sig` verifies
  against NuVoxel's release key, `main/release_key.h`, ECDSA P-256), **Community, signed
  by owner/repo**, or **Unsigned** (nv-update's docs/COMMUNITY.md). The log, the console
  and `GET /update` (`signer`, `label`) say which. Anything but NuVoxel (a fork, an
  owner's own build) installs only with an explicit confirmation; a label never blocks. Nothing is locked: USB
  flashing always works.
* **Checks:** the download must match the manifest's sha256 and size, on top of the
  header checks and the idle gate every 64 KiB.
* **Installing** is a request, not automatic: `POST /api/v1/update/install`
  (`{"allowUnofficial": true}` for unsigned builds; otherwise 409 `confirm` /
  `unofficial`), console `update install [unofficial]`. `GET /api/v1/update` shows the last
  check; `POST /api/v1/update/check` checks now. With `CONFIG_FILLA_PANEL_AUTO_UPDATE` (off
  by default) the panel installs newer **official** releases by itself, only when idle.

**Updates asked for by nuvoxel.com** (the **Update now** button on /devices): the
capabilities list `firmware_update` in `panel.commands`, and nuvoxel.com sends
`fiq/s/<hw>/update/install`:

```json
{"requestId":"…","tag":"v2026.12.18.001","version":"2026.12.18.001",
 "sha256":"…","size":1712345,"url":"https://github.com/…/nuvoxel-relay-s3.bin"}
```

Only `tag` and `sha256` are used. The panel reads that tag's manifest from GitHub
itself and installs it exactly as **Install** on the screen does, but only when the
manifest is signed with NuVoxel's key (never an unofficial release, whatever the
request says) and its build for this image has the sha256 asked for. The idle gate
applies as always. Progress goes out on `fiq/d/<hw>/update/status`:

```json
{"requestId":"…","version":"2026.12.18.001","state":"downloading","pct":45,"code":"","message":"…"}
```

`state` is `accepted`, `checking`, `downloading` (every 5 %), `installing` (verifying,
switching the boot slot), `installed` (waiting for the gate before restarting),
`restarting`, `rolling_back`, or `failed` with a stable `code` (`machine_running`,
`update_in_progress`, `restart_pending`, `unofficial`, `sha256_mismatch`,
`already_installed`, `no_memory`, nv_update's own codes…). Status messages are
enqueued for the MQTT task to send, so the download task never makes a second TLS
write on its own stack. An update started on the device reports the same, with an
empty `requestId`. nuvoxel.com learns the result from the version in the next
telemetry; a rolled-back image comes back on the old version.

**Restart** (update, `POST /reboot`, console `reboot`): screen "Restarting…", the beacon
stops, Filla IQ gets `online:false`, the bridge refuses new apps and **closes the app's
socket** (shutdown, up to 500 ms), then `esp_restart()`. A panel restart sends nothing to
the machine; over USB the Z1 sees only its host go away.

**Rollback:** a new image boots `pending-verify`. It marks itself valid only once the
screen is up, the HTTP API is listening and a network link has an address. If that has not
happened within `CONFIG_FILLA_PANEL_OTA_VALIDATE_S` (180 s), or the image crashes first, the
bootloader goes back to the previous one. `/info` shows `panel.partition` and
`panel.imageState`.

**Crashes:** `/info` `system.lastRestart` says why the panel last restarted
(`power_on`, `software`, `panic`, `task_wdt`, `brownout`, …) and, after a panic or
watchdog, summarizes the stored crash (task, `pc`, `ra`, `mcause`, `mtval`, panic
reason, the crashing app's ELF sha256). The whole core dump stays in the `coredump`
partition until it is cleared: `GET /api/v1/crash` (admin token: it holds RAM)
downloads it, and `idf.py coredump-info -c panel-coredump.elf` decodes it against
the matching `build/filla_panel.elf`; `DELETE /api/v1/crash` or console `crash clear`
clears it. The `coredump` partition (256 KB at 0x920000) is in the partition table,
which only a USB flash writes: a panel first flashed before it reports the restart
reason only (`crashDumpSupported: false`).

## 14. Serial console

UART0 (the ws43's USB-C #2, 115200), prompt `panel>` (`CONFIG_FILLA_PANEL_CONSOLE`).
Physical access is the authority: no token.

| Command | |
|---|---|
| `info` | the `/info` document |
| `wifi`, `wifi set <ssid> [password]`, `wifi clear` | the panel's Wi-Fi (gated) |
| `token set <token>`, `token clear` | the admin token |
| `hostname <name>\|auto` | hostname override |
| `pair`, `pair accept\|forget`, `pair name <name>`, `pair wifi-ip <ip>` | machine pairing |
| `gamepad`, `gamepad pair`, `gamepad forget` | the Bluetooth pad and its Spinnvill link (§15) |
| `update`, `update check`, `update install [unofficial]` | releases on GitHub (§13) |
| `crash`, `crash clear` | why the panel last restarted; the stored crash (§13) |
| `reboot [force]` | restart (gated unless `force`; the machine is never touched) |

## 15. Bluetooth gamepad

The panel pairs one Bluetooth LE game controller and forwards it to the Spinnvill it was
linked to (`PUT /gamepad/spinnvill`), using Spinnvill's remote gamepad protocol v1
(`docs/remote-gamepad.md` in Spinnvill). **The panel never moves the machine with the pad:**
Spinnvill's gamepad rules decide (arming in its Jog card, LB held for every move, B halts).

```
pad ──BLE HID──▶ C6 controller ──VHCI/SDIO──▶ NimBLE (P4) ── gp_hid ──▶ gamepad.c ── rgp ──UDP──▶ Spinnvill
```

**Bluetooth.** NimBLE runs on the P4 as a central and observer only; the controller is the
ws43's ESP32-C6, reached through esp_hosted's VHCI over the SDIO link the panel's Wi-Fi uses
(`CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE`, `CONFIG_ESP_HOSTED_NIMBLE_HCI_VHCI`; the P4 has no
radio of its own, so `CONFIG_BT_CONTROLLER_DISABLED`). Bluetooth starts only once a pad is
bonded or someone asks to pair one: a wired panel nobody pairs a pad with never wakes the C6.

- **Pairing** (`POST /gamepad/pair`, console `gamepad pair`): for 60 s the panel scans for a
  connectable advertiser with the gamepad or joystick appearance (0x03C4/0x03C3), or the
  HID service (0x1812) and no appearance, connects, and bonds: Just Works, LE Secure
  Connections when the pad offers them, encryption and identity keys kept by NimBLE in NVS
  (`CONFIG_BT_NIMBLE_NVS_PERSIST`, up to 3 bonds). The pad's name and address are in NVS
  `fp_gp`. A new pad replaces the old one and its bond. Xbox Wireless Controller: hold the
  pair button until the logo flashes fast. 8BitDo: start it in its BLE/Android mode.
- **Reconnection**: a direct connect to the bonded address, re-armed every 10 s, so the pad
  comes back when it wakes. Encryption with the stored keys comes first; a pad that lost
  its pairing must be paired again.
- **Setup**: services → HID characteristics → Battery Service → Report Map (long read, up
  to 1 KiB) → each notifying Report's Report Reference and CCCD → notifications on every
  input report. Battery Level is read at connect and every 30 s; RSSI every 200 ms.
- **Link**: 7.5–15 ms interval, no slave latency, **500 ms supervision timeout**. A pad's
  request for other parameters is accepted with the interval capped at 50 ms, latency 0
  and the timeout held at 500 ms.
- **Mapping** (`gp_hid.c`): the Report Map is parsed (report IDs, arrays, push/pop,
  extended usages) and mapped to the W3C standard gamepad, 4 axes and buttons 0–16:
  sticks on X/Y and Z/Rz (or Rx/Ry when there is no Z/Rz); the Brake and Accelerator
  triggers as buttons 6/7 above half travel (a pad whose triggers are only HID buttons 9/10
  gets them as buttons); the hat as 12–15; Android's button numbering (Xbox and 8BitDo in
  BLE mode: 1 A, 2 B, 4 X, 5 Y, 7 LB, 8 RB, 11 View, 12 Menu, 13 Home, 14 L3, 15 R3) or
  plain 1-based order otherwise; Home (Consumer AC Home or GD
  System Main Menu) 16, AC Back 8. `test/host/test_gamepad.c` checks it on an Xbox map.

**Fail-safe.** The pad counts as connected only while the link is up, its input reports
are subscribed, and its RSSI was read within 750 ms. Otherwise everything reads
`connected: false` with centered sticks and no buttons, and that goes to Spinnvill at
once, not at the next period. Held sticks or buttons never carry across a reconnect.

**Remote gamepad protocol** (`rgp.c`, driven by `gamepad.c`'s link task every ≤5 ms):
`hello` every 500 ms until a `welcome` for this boot (a random 16-hex nonce per session);
then a `state` every `periodMs` (10–20, from the welcome) and ≥10 ms after the last on any
change, `connected:false` at once on pad loss; `hello` again after 1 s without an ack or on
`rehello`; `bye` on `DELETE`/`PUT /gamepad/spinnvill`. Every datagram is
HMAC-SHA256(key, body) in 64 lowercase hex then the JSON body; replies are accepted only
from the configured address and port, with a valid tag (constant-time compare). `seq`
rises by one per state or bye, `t` never decreases. `pad.rssi` is the pad's signal,
`wifiRssi` the panel's own Wi-Fi when it is up. `test/host/rgp-spinnvill.sh <spinnvill
checkout>` runs the client against Spinnvill's own receiver
(`electron/main/remote-gamepad/receiver.ts`, Node ≥ 22.6) over UDP on 127.0.0.1: one
session, nothing rejected, LB held seen, release on pad loss, bye.

**The C6's firmware: the open question.** NimBLE on the P4 needs the C6's esp_hosted slave
to carry a Bluetooth controller and pass HCI over SDIO. What is known, none of it measured
on a FillaPanel yet:

- On the Media Keypad (same ws43), the factory C6 slave reported capabilities `0xd`
  (WLAN + BT over SDIO + BLE only), yet `esp_hosted_bt_controller_init()` timed out on
  `Req_FeatureControl` (0x183), and its version could not always be read; the keypad
  moved its C6 to a 2.12.x slave by host-driven OTA (`firmware-idf/main/c6_ota.c`,
  `ble_spike.c`, `board.h` in MMKeypad).
- esp_hosted added `FeatureControl`, `esp_hosted_bt_controller_init/enable` in **2.5.2**;
  before it the slave's BT controller ran from boot (esp_hosted `CHANGELOG.md` 2.5.2,
  `docs/bluetooth_design.md` §3.1).

So `gp_ble.c` reads the slave's version: 2.5.2 or later, it enables the controller by RPC;
older or unreadable, it tries and tolerates the timeout. Then NimBLE starts and waits 8 s
to sync with the controller. **`supported` is true from boot on a firmware built with
Bluetooth, and turns false with the reason in `detail`** (and `/log`) if the C6 does not
answer SDIO, refuses to start its controller, or never answers HCI. If that happens on a
FillaPanel, the fix is the keypad's: update the C6 to an esp_hosted 2.12.x slave with
Bluetooth (ESP32-C6 `network_adapter.bin`, SDIO, BT over SDIO, NimBLE HCI) — over USB to
the C6, or host-driven as `c6_ota.c` does. That is a separate, deliberate step:
`POST /api/v1/c6` with the image as the body (`main/c6_update.c`), refused unless the machine
is idle; `GET /api/v1/c6` says what the C6 runs. The Panel's firmware carries the matching C6 firmware
(`main/c6/`, made by `tools/build-c6.sh`) and brings an older C6 up to it by itself, about a
minute after a start and only while the machine is idle.

**Untested:** all of it on hardware — the factory C6's Bluetooth, pairing and bonding with a
real Xbox Series or 8BitDo pad, their actual Report Maps and advertising (a pad that puts
its name only in the scan response is stored as "Bluetooth gamepad"), the reconnect timing,
and NimBLE's memory alongside Wi-Fi.

## A Panel with a shelf

How the tag reader and the sensors are set, and why: [Tuning](../hardware/shelf/docs/TUNING.md).

**Main screen** (Settings > Display, shown when there is a shelf): *Automatic* is the shelf, and
the machine while it runs a job; *Shelf* and *Machine* stay as they are. A tool change or an alarm
always shows the machine. A button on each screen leads to the other one, until nobody has touched
the screen for a minute. The rule is `main/main_screen.h`.

**Slots** are named as nuvoxel.com names bins: a letter for the row from the top, a number across
(A1, A2 … B1). The wiring does not say where a row ends, so the owner does (Settings > Shelf,
"slots across"; 4 until then). The first board of chain A holds A1 and A2, and the boards go on
left to right, row by row. The API's `slot` still counts from 1; `at` is what it is called.

**Cards** stand as the slots do and never get too small to read or touch (`main/shelf/rack_layout.h`):
up to 12 across and 4 rows show at once as mini cards, and a rack still too big scrolls, beside a map of all of it in its colors. A spool that comes
or goes brings its card into view.

**Brand logos.** The opened card, and the two large cards of a shelf with one bay board, show the brand's
logo on a white chip. nuvoxel.com sends it ready to draw (`GET /api/v1/brands/logo`, 148 x 40 RGB565);
`shelf_logo.c` gets it on a low-priority task of its own, only for a card on the screen, and keeps 12 in
PSRAM until a restart (`main/shelf/logo_cache.h`: a logo for a day, "it has none" for an hour, no answer
for a minute). Until there is one, and under a name too long to leave it room, a card shows the words alone.

**Speed:** `perf` on the console measures drawing. In a build with `sdkconfig.defaults.perf`,
`perf ui idle|run|change|alarm|off` makes a machine up on the screen alone, to try all this.

**Which board is which.** Each bay board has a permanent id. In Settings > Shelf, touch Flash beside a
board and its two white lights blink for 15 seconds (touch again to stop). The same over HTTP:
`{"do": "identify", "board": "<id>", "seconds": 15}`. Finding a slot blinks that slot's light alone.

**The lights along the front** are off, until somebody looks for a spool or puts one away
(`main/shelf/front_light.h`, run by `test/shelf/test_front.c`):

| Light | Means |
|---|---|
| blinking white | a spool somebody is looking for; any number at once |
| steady white | the spool being put away goes here |
| red | that spool was put here instead; for 20 seconds, and then it lives here |
| green, for 2.5 seconds | it is in its slot |

The more slots are lit, the dimmer each is, so that a 5 V 4 A supply is enough: 60% for one or two, 21% for 8,
12% for 14, 3% for 48. Nothing is ever red unless somebody is putting a spool away.

**Putting a spool away** starts from the spool's page on nuvoxel.com, or with "Put away" after its barcode is
scanned at the Panel. It goes in the slot it is recorded in, or when that is full or unknown, in an empty one.
The top of the screen says which, with Stop. A spool is known by its tag; one without a tag by its slot being
filled, and one whose tag isn't heard within 10 seconds too. If another spool is put in the lit slot, the next empty one
is lit. It ends when the spool is there, when it has stayed in another slot, with Stop, or after 3 minutes.

- `fiq/s/<hw>/shelf/locate` `{"slots": [{"board": "<id>", "side": 0}], "seconds": 60}`: these blink and all others
  stop; `[]` turns all off. `{"board": "<id>", "seconds": 15}` still shows which board is which.
- `fiq/s/<hw>/shelf/put-away` `{"v": 1, "item": "<spool id>", "name": "PLA Basic", "uids": ["<ID in hex>"], "board":
  "<id>", "side": 0, "seconds": 180}`, or `{"stop": true}`. Without a board the Panel picks an empty slot. At most
  8 IDs and 600 seconds. `POST /api/v1/shelf/put-away {"itemId"}` on nuvoxel.com answers the same under `putAway`.
- `fiq/d/<hw>/shelf/put-away` `{"v": 1, "item", "board", "side"}`: it is in its slot. Sent after the slot was
  reported full.
- `capabilities.shelf.lights` is 1 in firmware that takes these; older firmware ignores them.

Over HTTP: `{"do": "locate", "slots": [1, 5], "seconds": 30}` (`"slot": 1` for one, as before), and
`{"do": "put-away", "item": "<spool id>", "name": "PLA Basic", "uids": [], "slot": 3}` or `{"do": "put-away", "stop": true}`.
`GET /api/v1/shelf` has `located` on slots that are, and `putAway` while a spool is: `step` ("waiting",
"wrong_slot", "done" or "no_room"), `slot`, and `in` where it is instead.

**What is in it.** A few seconds after a spool comes or goes, and on each connection, the Panel tells
nuvoxel.com which tag is in which slot on `fiq/d/<hw>/shelf/slots` (`shelf_slots_json`), so a spool
can be recorded where it stands. With it goes how much is left on a spool of the owner's, when the
shelf shows that from its distance sensor and it has stood still for a minute, so the spool's record
can follow the shelf where nothing better is known (hardware/shelf/docs/TUNING.md, "The amount left").

**The rack it is in.** nuvoxel.com can say which bay of a rack each board serves, on
`fiq/s/<hw>/shelf/layout` (retained; see `shelf_message` in `main/shelf/shelf_api.c`). The slots are then
shown where they stand and named as they are there; it is kept across restarts. Boards nobody placed
are shown underneath as "New 1", "New 2". Without a rack, slots are named in the order the boards are
wired, by "slots across".

**How much is left.** An AMS's reading that nuvoxel.com has comes first, and so does what it has
on record of a spool in a plastic bag, which the sensor can't see through. Both are kept when the spool moves or
the Panel restarts. Filament only goes down, though: when the distance says clearly less than an AMS's
reading or a scale's (`measured` in what nuvoxel.com says of the spool), by more than 15 points
(`LEFT_USED_MARGIN`) in a slot that was measured, the spool was used since, and the distance is shown and
sent. About the same or more, and the reading stays. Otherwise a card shows about how much is left from the distance ("About 40% left", "~40%" on
the small cards): a spool's filament stands farther from the sensor as it is used up
(`main/shelf/slot_light.h`). It is one straight line for every spool and slot. It is best for a slot whose
zero was measured (`gauge`) and a spool whose core is known; anything else is taken for the average slot, core and
1 kg. Makers wind 1 kg to different depths: until nuvoxel.com says how far across a new one of that product is
(`fullMm`, from a tape measure or `distance.across`), one that sits deep between its rims reads low. A spool in a
plastic bag can read anything, and 250 g or 3 kg spools are off. Until the distance is read, a few seconds after a
spool is put in, an amount on record shows, and without that nothing. A spool in its cardboard box reads as 100 %;
"in its box" is said only when the tag's color can't look like cardboard.

**Color.** Much of the light a color sensor sees comes back from the slot itself, and each slot differs. Once a
slot has been empty for two minutes the Panel measures that (three short flashes, 10 seconds apart; again a day
later, or 6 hours after a restart) and keeps it per board and slot, saving it only when it changed. It is taken
off both the spool's reading and that of the white paper before a color is made or sent, so white taught before
still counts. Less than 45 counts above it is no color. Until it is known, readings are used as they are.

Over HTTP, each slot has `light` as it was read, `emptyLight` when known, and `left`: `{"percent": 64,
"from": "recorded" | "distance"}`.

**Tags of one's own.** A spool with no factory tag can have any NFC sticker the shelf reads. It is linked
to the spool on nuvoxel.com by its ID. A slot with such a tag says "New tag": touch it and pick the spool.
One tag is enough. "Add another tag" is there for who wants one on the other side too, and when a second new
tag is read that can only be on the same spool (the slot beside it is empty, no other bay hears it, nothing
else was moved just then), the Panel asks whether it is on this spool. It never adds one by itself then. A tag
that is on another spool is moved only after asking, and one whose ID changes with every read is refused. A
linked spool's card has "Add another tag" and "Take this tag off".

**Writing on one's own tag.** Once it is linked, the spool's details can also be written on the tag, for
printers and apps that read them. Only what fits the chip that is really there is offered:

| Tag | What it can be written for |
|---|---|
| ICODE SLIX2 and other ISO 15693 | Prusa printers and others that read OpenPrintTag |
| NTAG215, NTAG216 | Snapmaker U1 with the Extended Firmware (OpenSpool), Anycubic ACE, Elegoo Canvas |
| NTAG213 | Anycubic ACE, Elegoo Canvas: it is too small for OpenSpool |
| MIFARE Classic | nothing: it is linked by its ID, and no writing is offered |

nuvoxel.com makes the bytes (`POST /api/v1/shelf/tags/contents`), from what is known of the spool: what is not
known is left out or said, never made up, and nothing of its owner is on the tag. The bay board
(`bay/common/tag_write.c`, firmware 37) looks at the tag again itself, writes only while that ID answers, reads
each part back, and writes the start of the message last, so a tag taken away halfway reads as empty. A tag
with something on it is changed only after the person agrees, one that describes a spool as its maker's never,
except OpenSpool and what NuVoxel wrote as OpenPrintTag. Nothing is ever locked, and no password, lock bit or
settings page is written. If writing fails, the link by ID stands and the screen says so. With an older board,
Panel or website, tags are linked as before and no writing is offered.

**Which tags to buy.** Best: ICODE SLIX2 stickers. They read well from either side of a spool, and
hold all of OpenPrintTag. For a Snapmaker U1, Anycubic ACE or Elegoo Canvas: NTAG215, which those read and ISO 15693
they don't. The older ICODE SLIX (112 bytes) has room only for the most needed details. MIFARE Classic works for
finding the spool, nothing more.

**Test tool: what does a printer do to a tag?** Over HTTP only; it is on no screen. Use a sticker you can spare: it
is full of the pattern afterwards.

1. `POST /api/v1/shelf` `{"do": "tagtest", "slot": 1, "uid": "<the tag's ID>", "as": "write"}` puts a pattern on all
   of a blank tag in that slot (NTAG21x, ISO 15693 or MIFARE Classic 1K). It is refused for any other ID, and when
   there is anything on the tag. Of a MIFARE Classic only data blocks are written, never block 0 or a sector's keys,
   and only if all its sectors open with the factory key.
2. `GET /api/v1/shelf/tag-test` says when it is done.
3. Put the tag in the printer, then back in a slot, and post the same with `"as": "check"`. The GET then has
   `same`, `cleared` and `changed` counts, `differs` (each block with what was expected and found; `settings` for lock
   bits and sector settings), `closedSectors` (they no longer open with the factory key) and all the data.

Nothing is stored in between, so restarts don't matter.

**Which spool is this?** shows all the owner's spools, best first: the one recorded in that slot, those the
tag describes, those in no slot (nearest to the measured color first), those in one, and those with a tag on
each side. They come 24 at a time (`GET /api/v1/shelf/tag-choices` with `from`, `brand` and `color`), with
Previous and Next at the end of the list. Brand and Color narrow it to what nuvoxel.com finds among all the spools, not
only those on the screen. Only one page is in memory, in PSRAM, and an answer is at most 32 KB; the last spool
that can be reached is about the 32,000th, and the Brand list has the 48 most used brands. A website without pages answers with 24 spools, and
the list is then as it was: no filters.

Nothing is offered while tags of two spools are read in one slot, or one tag in two. The steps are
`main/shelf/tag_link.c`, the requests `shelf_tags.c`, and `test/shelf` runs both. Until nuvoxel.com says
what a tag is on (`tagUse` in its answer to a scan), nothing of this shows.

Over HTTP: `GET /api/v1/shelf` has `tagUse` ("free", "linked" or "changing_id") and `itemId` for each slot,
`tagProblem` ("two_spools" or "in_two_slots") when nothing can be offered, and `link` while a tag is being
put on a spool. `POST {"do": "link", "slot": 1, "item": "<spool id>"}` does what the screen does, with
`"move": true` to take the tag from another spool. When `link.state` is "write_for", `{"do": "write", "as": "<for>"}`
takes one of `link.choices`; when it is "replace", `"as"` is "yes" or "no"; `{"do": "unlink", "slot": 1}` takes it off.

When a link changes elsewhere, nuvoxel.com says so on `fiq/s/<hw>/shelf/tags`
(`{"v": 1, "uids": ["<ID in hex>"]}`, at most 48): the Panel forgets what it knew of these tags, also what it
kept for a restart, and looks them up again.
