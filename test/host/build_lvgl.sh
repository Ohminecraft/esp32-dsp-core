#!/usr/bin/env bash
# build_lvgl.sh <lvgl dir> <dir with lv_conf.h> <out dir>: LVGL as a static library for this computer
set -u
L="$1"; C="$2"; O="$3"; mkdir -p "$O/obj"; rm -f "$O/failed" "$O"/obj/*.o
N=$(( $(nproc) > 3 ? $(nproc) - 2 : 1 ))
cd "$O/obj" || exit 1
# Only what lv_conf.h switches on: most of the 480 files are empty otherwise, but each costs a start of the compiler
find "$L/src" -name '*.c' | grep -vE '/src/(drivers|debugging|others)/|/src/libs/(FT800|barcode|bmp|ffmpeg|freetype|frogfs|gif|gltf|gstreamer|lib|lodepng|lz4|nanovg|rle|rlottie|svg|thorvg|tiny_ttf|tjpgd|vg_lite)|/src/draw/(convert/.*/|dma2d|espressif|eve|nanovg|nema_gfx|nxp|opengles|renesas|sdl|sifli|vg_lite)|/src/font/.*(montserrat|dejavu|source_han|unscii|simsun)|/src/widgets/(3dtexture|animimage|arc|arclabel|bar|barcode|button|buttonmatrix|calendar|chart|checkbox|dropdown|ffmpeg|gif|gstreamer|imagebutton|ime|keyboard|led|line|list|lottie|menu|msgbox|objx|roller|scale|slider|span|spinbox|spinner|switch|table|tabview|textarea|tileview|win)/' > ../files.txt
wc -l < ../files.txt
split -n l/$N ../files.txt ../part.
for p in ../part.*; do gcc -std=gnu11 -O2 -w -DLV_CONF_INCLUDE_SIMPLE -I"$C" -I"$L" -c $(cat "$p") || touch ../failed & done
wait; rm -f ../part.*
[ -f ../failed ] && { echo FAILED; exit 1; }
rm -f ../liblvgl.a; ar rcs ../liblvgl.a *.o; ls -la ../liblvgl.a
