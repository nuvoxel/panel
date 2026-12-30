#!/usr/bin/env bash
# Builds the firmware of the ESP32-C6 beside the P4 (esp_hosted's slave, from the same component
# the Panel is built with) and puts it where the Panel's build takes it from (main/c6/).
# Run it when esp_hosted changes; the Panel does not build until the two versions agree.
# Needs ESP-IDF's environment (export.sh). Commit the result.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
src="${1:-$root/build/fp_components/esp_hosted}"
[ -d "$src/slave" ] || { echo "usage: $0 <folder of the esp_hosted component>" >&2; exit 1; }
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
cp -RL "$src" "$tmp/esp_hosted"
cd "$tmp/esp_hosted/slave"
rm -rf build sdkconfig
idf.py set-target esp32c6
idf.py build
python3 - "$root/main/c6" build/network_adapter.bin <<'P'
import re, sys, zlib
out, image = sys.argv[1], open(sys.argv[2], "rb").read()
h = open("main/esp_hosted_coprocessor_fw_ver.h").read()
v = [re.search(r"define PROJECT_VERSION_%s_1\s+(\d+)" % k, h).group(1) for k in ("MAJOR", "MINOR", "PATCH")]
open(out + "/network_adapter.z", "wb").write(zlib.compress(image, 9))
open(out + "/c6_image.h", "w").write("""// Made by tools/build-c6.sh: what network_adapter.z is.
#pragma once
#define C6_IMAGE_MAJOR %s
#define C6_IMAGE_MINOR %s
#define C6_IMAGE_PATCH %s
#define C6_IMAGE_SIZE  %d
""" % (*v, len(image)))
print("C6 firmware %s, %d bytes" % (".".join(v), len(image)))
P
