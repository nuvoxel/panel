#!/bin/sh
# Export every printable part of filla-panel-enclosure.scad to stl/.
# Usage: ./build.sh [part ...]     (default: all parts)
# OPENSCAD=/path/to/openscad ./build.sh   to override the binary.
set -eu
cd "$(dirname "$0")"
OPENSCAD="${OPENSCAD:-$(command -v openscad || echo /opt/homebrew/bin/openscad)}"
PARTS="${*:-bezel lightguide shell j3cover z1mount stand}"
mkdir -p stl
for p in $PARTS; do
    echo "== $p"
    "$OPENSCAD" -q --hardwarnings -D "part=\"$p\"" -o "stl/filla-panel-$p.stl" filla-panel-enclosure.scad
done
echo "done: stl/"
