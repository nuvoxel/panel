#!/usr/bin/env bash
# Interop check of the panel's remote gamepad client (main/rgp.c) against Spinnvill's
# own receiver, over UDP on 127.0.0.1. Reads the Spinnvill checkout; writes nothing to it.
#   ./test/host/rgp-spinnvill.sh ~/git/spinnvill-remote-gamepad
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; main="$here/../../main"; out="$(mktemp -d)"
sv="$(cd "${1:?Spinnvill checkout}" && pwd)"
cjson="${IDF_PATH:-$HOME/esp/esp-idf}/components/json/cJSON"
cc -std=c11 -Wall -Wextra -I"$here" -I"$main" -I"$cjson" "$here/rgp_udp.c" "$main/rgp.c" "$cjson/cJSON.c" -lm -o "$out/rgp_udp"
port=47731 key=00112233445566778899aabbccddeeff panel=fillapanel-z1p-000123
node --experimental-strip-types --no-warnings "$here/rgp_spinnvill.mjs" "$sv" $port $key $panel & sv_pid=$!
sleep 0.8
"$out/rgp_udp" $port $key $panel
wait $sv_pid
