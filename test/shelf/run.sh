#!/usr/bin/env bash
# The shared code, built and run on this computer. No board, no ESP-IDF.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; c="$here/../../bay/common"; out="$(mktemp -d)"; trap 'rm -rf "$out"' EXIT
# The image the Panel carries is the one these sources make.
cd "$c/.."; now="$(cat $(find src lib common -type f | LC_ALL=C sort) platformio.ini | shasum -a 256 | cut -c1-64)"
[ "$now" = "$(cat ../main/shelf/bay.sources)" ] || { echo "main/shelf/bay.bin is out of date: raise SP_BAY_FW and run bay/build.sh" >&2; exit 1; }
p=()                                        # by number: a job that has ended is gone from "jobs -p"
f="-std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined"
cc $f "$here/test_common.c" "$c/shelf_proto.c" "$c/anticoll.c" "$c/slot_sense.c" "$c/slot_map.c" -o "$out/common" & p+=($!)
cc $f -I"$here/../../main/shelf" "$here/test_rack.c" -o "$out/rack" & p+=($!)
cc $f -I"$here/../../main/shelf" "$here/test_logo.c" -o "$out/logo" & p+=($!)
cc $f "$here/test_swd.c" "$c/swd.c" -o "$out/swd" & p+=($!)
cc $f -Wno-unused-function -I"$here/stub" -I"$here/../../main/shelf" -I"$c" "$here/test_core.c" "$c/shelf_proto.c" "$c/slot_map.c" "$c/slot_sense.c" -o "$out/core" & p+=($!)
bad=0
for j in "${p[@]}"; do wait "$j" || bad=1; done
[ $bad = 0 ] || { echo "did not build" >&2; exit 1; }
p=()
for t in common swd core rack logo; do "$out/$t" & p+=($!); done
for j in "${p[@]}"; do wait "$j" || bad=1; done
exit $bad
