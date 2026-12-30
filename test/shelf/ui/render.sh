#!/usr/bin/env bash
# Draws the controller's screens on this computer. ./render.sh [folder for the pictures]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; root="$here/../../.."; m="$root/main/shelf"; out="${1:-$here/out}"; mkdir -p "$out"
lv="${FILLA_PANEL_COMPONENT_CACHE:-$HOME/git/mmkeypad-oss/firmware-idf/managed_components}/lvgl__lvgl"
o="$here/obj"; mkdir -p "$o"
f="-O1 -w -DLV_CONF_SKIP -DLV_COLOR_DEPTH=24 -DLV_USE_TINY_TTF=1 -DLV_USE_QRCODE=1 -DLV_USE_STDLIB_MALLOC=1 -DLV_USE_STDLIB_STRING=1 -DLV_USE_STDLIB_SPRINTF=1 -DLV_USE_DRAW_SW_ASM=0 -I$lv -I$m -DLV_FONT_MONTSERRAT_24=1 -I$root/main -I$root/bay/common"
if [ ! -f "$o/liblvgl.a" ]; then
    find "$lv/src" -name '*.c' | (cd "$o" && xargs -P 8 -n 24 cc $f -c)
    ar rcs "$o/liblvgl.a" "$o"/*.o
fi
cc $f -g "$here/ui_test.c" "$m/tag_link.c" "$m/tag_item.c" "${IDF_PATH:-$HOME/esp/esp-idf}/components/json/cJSON/cJSON.c" -I"${IDF_PATH:-$HOME/esp/esp-idf}/components/json/cJSON" "$root/main/fonts/mmk_roboto.c" "$o/liblvgl.a" -lm -o "$o/ui"
perl -e "alarm 60; exec @ARGV" "$o/ui" "$out"     # a failed assertion in LVGL loops for ever
