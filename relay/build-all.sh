#!/usr/bin/env bash
# Build the relay for every chip it supports, into relay/dist/: for each, the app
# (<image>.bin) and the whole board in one file (<image>-factory.bin), as nv-release
# takes them. Source ESP-IDF's export.sh first. Name chips to build only those.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p dist
for chip in "${@:-esp32 esp32s3 esp32c3 esp32c6}"; do for c in $chip; do
    image="nuvoxel-relay-${c#esp32}"; [ "$c" = esp32 ] && image=nuvoxel-relay-esp32
    idf.py -B "build.$c" -D IDF_TARGET="$c" -D SDKCONFIG="build.$c/sdkconfig" build
    cp "build.$c/nuvoxel_relay.bin" "dist/$image.bin"
    (cd "build.$c" && esptool.py --chip "$c" merge_bin -o "../dist/$image-factory.bin" @flash_args)
done; done
ls -l dist
