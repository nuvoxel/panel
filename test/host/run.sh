#!/usr/bin/env bash
# FillaPanel host-side checks of the pure code with the system C compiler — no ESP-IDF
# build, no hardware: the Makera Z1 frame codec and status parser, the generic G-code
# tool scanner, the Z1 screen-control policy and diagnose parser, the gamepad's HID report-map parser and the remote gamepad protocol, and the
# Bambu report merger, replaying real printer reports from data/bambu (with what its
# parse costs in memory, and how a report in pieces is put together), the gateway's
# choice of poller by protocol, and the
# Bambu slot setting (nuvoxel.com's command to the printer's, and its answers), a Prusa's
# PrusaLink answers, Elegoo's SDCP messages with the WebSocket framing under them,
# a FlashForge's answers with the bounded HTTP exchange that fetches them, and
# the Relay's e-ink pages (relay/main/eink_ui.c): which shows when, its controls, text and edges.
#   ./test/host/run.sh
# The protocol check uses cJSON's source from ESP-IDF (IDF_PATH, else ~/esp/esp-idf).
# Spinnvill interop (optional): ./test/host/rgp-spinnvill.sh <spinnvill checkout>
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; main="$here/../../main"; out="$(mktemp -d)"
z1="$main/adapters/makera_z1"
cjson="${IDF_PATH:-$HOME/esp/esp-idf}/components/json/cJSON"
cc -std=c11 -Wall -Wextra -I"$here/stub" -I"$main" -I"$z1" "$here/test_protocol.c" \
   "$z1/z1_frame.c" "$z1/z1_status.c" "$main/gcode_scan.c" -o "$out/t"
"$out/t"
cc -std=c11 -Wall -Wextra -I"$here" -I"$main" -I"$cjson" "$here/test_gamepad.c" \
   "$main/gp_hid.c" "$main/rgp.c" "$cjson/cJSON.c" -lm -o "$out/g"
"$out/g"
cc -std=c11 -Wall -Wextra -I"$here/stub" -I"$main" -I"$z1" "$here/test_policy.c" \
   "$z1/z1_policy.c" "$z1/z1_status.c" "$z1/z1_diag.c" -lm -o "$out/p"
"$out/p"
cc -std=c11 -Wall -Wextra -I"$main" "$here/test_zebra.c" "$main/zebra_hs.c" -o "$out/z"
"$out/z"
cc -std=c11 -Wall -Wextra -I"$main" -I"$cjson" "$here/test_bambu.c" "$main/bambu_status.c" "$cjson/cJSON.c" -lm -o "$out/b"
"$out/b" "$here/data/bambu"
cc -std=c11 -Wall -Wextra -D_DEFAULT_SOURCE -I"$main" -I"$cjson" "$here/test_bambu_slot.c" "$main/bambu_slot.c" "$cjson/cJSON.c" -lm -o "$out/s"
"$out/s"
cc -std=c11 -Wall -Wextra -I"$main" "$here/test_ruida.c" "$main/ruida_proto.c" -o "$out/r"
cc -std=c11 -Wall -Wextra -I"$main" "$here/test_spoolman.c" "$main/spoolman_rules.c" -o "$out/sm"
cc -std=c11 -Wall -Wextra -I"$main" "$here/test_improv.c" "$main/improv.c" -o "$out/im"
"$out/im"
"$out/sm"
"$out/r"
cc -std=c11 -Wall -Wextra -I"$main" -I"$cjson" "$here/test_prusa.c" "$main/prusa_status.c" "$cjson/cJSON.c" -lm -o "$out/pl"
"$out/pl"
cc -std=c11 -Wall -Wextra -D_DEFAULT_SOURCE -I"$main" -I"$cjson" "$here/test_sdcp.c" "$main/sdcp_proto.c" "$cjson/cJSON.c" -lm -o "$out/sd"
"$out/sd"
cc -std=c11 -Wall -Wextra -D_DEFAULT_SOURCE -I"$main" -I"$cjson" "$here/test_machine_view.c" "$main/machine_view.c" "$cjson/cJSON.c" -lm -o "$out/mv"
"$out/mv"
cc -std=c11 -Wall -Wextra -D_DEFAULT_SOURCE -I"$main" -I"$cjson" "$here/test_flashforge.c" "$main/flashforge_status.c" "$main/machine_view.c" "$cjson/cJSON.c" -lm -o "$out/ff"
"$out/ff" "$here/data/flashforge"
cc -std=c11 -Wall -Wextra -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -I"$here/stub" -I"$main" "$here/test_http_once.c" "$main/http_once.c" -lpthread -o "$out/ho"
"$out/ho"
cc -std=gnu11 -Wall -Wextra -I"$main" "$here/test_usb_kind.c" "$main/usb_kind.c" -o "$out/uk"
"$out/uk"
cc -std=c11 -Wall -Wextra -I"$main" "$here/test_main_screen.c" -o "$out/ms"
"$out/ms"
cc -std=gnu11 -Wall -Wextra -I"$main" "$here/test_c6.c" -lz -o "$out/c6"
"$out/c6" "$main/c6/network_adapter.z"
cc -std=c11 -Wall -Wextra -I"$main" "$here/test_gw_proto.c" -o "$out/gw"
"$out/gw"
# The Relay's e-ink pages; EINK_PAGES=<dir> keeps a picture of each (PBM).
relay="$here/../../relay/main"
cc -std=c11 -Wall -Wextra -I"$relay" "$here/test_eink.c" "$relay/eink_gfx.c" "$relay/eink_ui.c" \
   "$relay/eink_font.c" "$relay/qrcodegen.c" -o "$out/ei"
"$out/ei" ${EINK_PAGES:-}
