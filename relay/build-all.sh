#!/usr/bin/env bash
# Build the relay for every chip it supports, into relay/dist/: for each, the app
# (<image>.bin) and the whole board in one file (<image>-factory.bin), as nv-release
# takes them. Source ESP-IDF's export.sh first. Name chips to build only those.
# esp32s3-eink213 is the S3 one with a shelf label on a CrowPanel 2.13 inch screen.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p dist
for board in "${@:-esp32 esp32s3 esp32c3 esp32c6 esp32s3-eink213}"; do for b in $board; do
    c="${b%%-*}"; variant="${b#"$c"}"; variant="${variant#-}"
    image="nuvoxel-relay-${b#esp32}"; [ "$b" = esp32 ] && image=nuvoxel-relay-esp32
    defaults=sdkconfig.defaults; [ -n "$variant" ] && defaults="$defaults;sdkconfig.defaults.$variant"
    idf.py -B "build.$b" -D IDF_TARGET="$c" -D SDKCONFIG="build.$b/sdkconfig" -D SDKCONFIG_DEFAULTS="$defaults" build
    cp "build.$b/nuvoxel_relay.bin" "dist/$image.bin"
    (cd "build.$b" && esptool.py --chip "$c" merge_bin -o "../dist/$image-factory.bin" @flash_args)
done; done
ls -l dist
