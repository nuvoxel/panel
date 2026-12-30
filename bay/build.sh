#!/usr/bin/env bash
# Builds the bay boards' firmware and puts it where the Panel's build takes it from
# (main/shelf/bay.bin). Needs PlatformIO. Commit the result: building a Panel does not need it.
set -euo pipefail
cd "$(dirname "$0")"
pio run
cp .pio/build/bay/firmware.bin ../main/shelf/bay.bin
sed -n 's/^#define SP_BAY_FW *\([0-9]*\).*/\1/p' common/shelf_proto.h > ../main/shelf/bay.version
# What it was built from, so that a test can tell when it is out of date.
cat $(find src lib common -type f | LC_ALL=C sort) platformio.ini | shasum -a 256 | cut -c1-64 > ../main/shelf/bay.sources
