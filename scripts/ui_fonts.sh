#!/usr/bin/env bash
# Fonts of the TFT menu: converts the TTF files to src/control/display/fonts/. Only needed to change a size or to add characters or icons.
#   scripts/ui_fonts.sh <folder with BeVietnamPro-Medium.ttf, BeVietnamPro-SemiBold.ttf, BarlowCondensed-SemiBold.ttf, tabler-icons-outline.ttf>
# Be Vietnam Pro and Barlow Condensed: Google Fonts, SIL Open Font License. Icons: npm package @tabler/icons-webfont 3.64.0, MIT.
# Needs node. LV_FONT_CONV="node .../lv_font_conv.js" uses another copy of the converter.
set -eu
from=$(cd "$1" && pwd)
to=$(cd "$(dirname "$0")/../src/control/display/fonts" && pwd)
conv=${LV_FONT_CONV:-npx --yes lv_font_conv@1.5.3}
# Latin with everything Vietnamese needs, quotes, dashes, bullet, ellipsis, minus
text=0x20-0x7E,0xA0-0xFF,0x102-0x103,0x110-0x111,0x128-0x129,0x168-0x169,0x1A0-0x1A1,0x1AF-0x1B0,0x1EA0-0x1EF9,0x2013-0x2014,0x2018-0x2019,0x201C-0x201D,0x2022,0x2026,0x2212

font() {   # <name> <size> <file> <characters>
    (cd "$from" && $conv --bpp 4 --no-compress --format lvgl --lv-include lvgl.h --lv-font-name "$1" -o "$to/$1.c" --size "$2" --font "$3" -r "$4")
    { echo '#if __has_include("lvgl.h")      // not in the builds without a display'; sed 's/ -o .* --size/ --size/' "$to/$1.c"; echo '#endif'; } > "$to/$1.tmp" && mv "$to/$1.tmp" "$to/$1.c"
}
font ui_font_text  16 BeVietnamPro-Medium.ttf   $text &
font ui_font_small 13 BeVietnamPro-Medium.ttf   $text &
font ui_font_title 18 BeVietnamPro-SemiBold.ttf $text &
font ui_font_num   26 BarlowCondensed-SemiBold.ttf 0x20-0x7E,0xB0,0xD7,0x2212 &
font ui_font_big   78 BarlowCondensed-SemiBold.ttf 0x20,0x2B-0x2E,0x30-0x39,0x2212 &
font ui_font_icons 22 tabler-icons-outline.ttf \
    0xEA37,0xECEA,0xECEB,0xEBD9,0xEB51,0xEB4F,0xEB52,0xEB20,0xEC38,0xEA3A,0xEB62,0xEB30,0xF402,0xEB0B,0xEAF2,0xEA60,0xEA61,0xF3AE,0xED46,0xEA03,0xEA8B,0xF6D7,0xEBCE,0xEA70,0xEDAF,0xEA31,0xEAC5,0xEC42,0xEE94,0xED56,0xFADD,0xECD4 &
font ui_font_icons_big 40 tabler-icons-outline.ttf 0xEB4F,0xEB51,0xED46,0xF402,0xF1C3 &
wait
ls -l "$to"
