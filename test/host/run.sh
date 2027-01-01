#!/usr/bin/env bash
# Host tests of the firmware: filters, compander, bass enhancer, DC blocker, loudness, leveler, stereo width, level of the ISF, how levels are measured,
# effect graph (compiler, blocks, switching), test signals, A/B comparison, presets, commands, CLI, Schematic tab and its files,
# pipeline, mute logic, I2S clock setup, output fades, the TFT menu and its pages, and the WebSocket connection of the app. Needs g++ with
# C++20, node for the CLI, the tab and the connection, the packages of the app (npm install) for the last one, and python with pyserial for
# the script that runs before an upload; run from anywhere.
#   test/host/run.sh [seeds]
#   REF=<commit>            compare with this version instead of firmware v20
#   ONLY="swap control"     only these tests
# pipeline: every output sample equal to REF, bit by bit. protocol: every answer to the commands of the app equal to REF.
# slots: presets saved by REF come back as they do in REF.
# screens: needs LVGL, which a build with a display (pio run -e esp32s3_full) downloads, or LVGL=<directory>. Pictures: build/pages
set -u
REF="${REF:-a91c573}"
SEEDS="${1:-40}"
ONLY="${ONLY:-}"
cd "$(dirname "$0")" || exit 2
ROOT=../..
B=build
FLAGS="-std=gnu++20 -O2 -ffp-contract=off -w -Istub -DDSP_DUAL_CORE=1 -DDSP_SPLIT_HOST -DAQ_HOST -DCONFIG_IDF_TARGET_ESP32S3 -DCONFIG_SPIRAM"
MAX=$(( $(nproc) > 3 ? $(nproc) - 2 : 1 ))
LIBS=$([ "${OS:-}" = Windows_NT ] && echo -lwinmm)
mkdir -p "$B"

wanted() { [ -z "$ONLY" ] || [[ " $ONLY " == *" $1 "* ]]; }
job()    { while [ "$(jobs -rp | wc -l)" -ge "$MAX" ]; do wait -n; done; "$@" & }

if [ "$(cat "$B/ref.id" 2>/dev/null)" != "$REF" ]; then
    rm -rf "$B/ref" "$B"/ref_* && mkdir -p "$B/ref"
    git -C "$ROOT" archive "$REF" include src | tar -x -C "$B/ref" || exit 2
    echo "$REF" > "$B/ref.id"
fi

# ── Firmware as objects: effects and commands, for <ref|new>_<sub|nosub>. nosub = config.h without USING_SUB_OUT ──
# Encoder and potentiometers in config.h are what the board has; the tests that need them say so with -D
tree() { if [ "${1%%_*}" = ref ]; then echo "$B/ref"; else echo "$ROOT"; fi; }
compile() {   # <dir> <source> [more flags]
    local d="$1" src="$2"; shift 2
    # shellcheck disable=SC2086
    g++ $FLAGS "$@" -I"$B/$d/inc" -I"$(tree "$d")/src" -c -o "$B/$d/$(basename "$src" .cpp).o" "$src" || touch "$B/failed"
}
objects() {   # <dir>
    local d="$1" t f; t=$(tree "$d")
    if [ -f "$B/$d/stamp" ] && [ -z "$(find "$t/include" "$t/src" stub -newer "$B/$d/stamp" ! -name embedded_ui.h ! -path '*/control/display/[!b]*' -type f 2>/dev/null | head -1)" ]; then return; fi
    rm -rf "${B:?}/$d" && mkdir -p "$B/$d/inc" && cp -r "$t"/include/*.h "$t/include/assets" "$B/$d/inc/"
    sed -i -E 's/^#define USING_(ENCODER|TONE_POTS)\b/\/\/&/' "$B/$d/inc/config.h"
    if [ "${d#*_}" = nosub ]; then sed -i -E 's/^#define USING_SUB_OUT\b/\/\/&/' "$B/$d/inc/config.h"; fi
    for f in "$t"/src/effects/*.cpp "$t"/src/effects/helper/*.cpp "$t"/src/control/param/p*.cpp "$t"/src/control/graph_control.cpp "$t"/src/control/bt_link.cpp "$t"/src/utils/crash_record.cpp "$t"/src/utils/firmware_info.cpp "$t"/src/audio/test_signal.cpp "$t"/src/audio/compare.cpp; do
        [ -f "$f" ] && job compile "$d" "$f"
    done
    stamps+=("$B/$d/stamp")
}
rm -f "$B/failed"
stamps=()
for v in sub nosub; do
    objects new_$v
    if wanted pipeline || wanted protocol || wanted slots || wanted preset; then objects ref_$v; fi
done
wait
[ -f "$B/failed" ] && { echo "FAIL  build"; exit 1; }
for s in "${stamps[@]}"; do touch "$s"; done

# ── Tests ──
link() {      # <dir> <exe> <sources, objects and flags>
    local d="$1" exe="$2"; shift 2
    # shellcheck disable=SC2086
    g++ $FLAGS -I"$B/$d/inc" -I"$(tree "$d")/src" -o "$B/$exe.exe" "$@" $LIBS || touch "$B/failed"
}
effects() { ls "$B/$1"/*.o | grep -v -e param_controller -e preset_ -e graph_control -e bt_link -e crash_record -e firmware_info -e test_signal -e compare; }
control() { ls "$B/$1"/*.o | grep -e param_controller -e preset_ -e graph_control -e bt_link -e crash_record -e firmware_info -e test_signal -e compare; }
fw="$ROOT/src"
fake="-DHOST_FAKE_TIME"
wanted graph    && job link new_sub graph test_graph.cpp "$fw/effects/dsp_graph.cpp"
wanted filter   && job link new_sub filter test_filter.cpp "$fw/effects/helper/biquad.cpp"
wanted compander && job link new_sub compander test_compander.cpp "$fw/effects/compander.cpp"
wanted detector && job link new_sub detector test_detector.cpp $(effects new_sub)
wanted bassenh  && job link new_sub bassenh test_bassenh.cpp "$fw/effects/bass_enhancer.cpp" "$fw/effects/helper/biquad.cpp"
wanted isf      && job link new_sub isf test_isf.cpp $(effects new_sub)
wanted dcblock  && job link new_sub dcblock test_dcblock.cpp "$fw/effects/dc_blocker.cpp"
wanted limiter  && job link new_sub limiter test_limiter.cpp "$fw/effects/limiter.cpp"
wanted delay    && job link new_sub delay test_delay.cpp "$fw/effects/delay.cpp"
wanted xover    && job link new_sub xover test_xover.cpp $(effects new_sub)
wanted eq       && job link new_sub eq test_eq.cpp $(effects new_sub)
wanted exciter  && job link new_sub exciter test_exciter.cpp "$fw/effects/exciter.cpp" "$fw/effects/helper/biquad.cpp"
wanted loudness && job link new_sub loudness test_loudness.cpp "$fw/effects/loudness.cpp" "$fw/effects/helper/biquad.cpp"
wanted leveler  && job link new_sub leveler test_leveler.cpp "$fw/effects/leveler.cpp" "$fw/effects/volume.cpp" "$fw/effects/helper/biquad.cpp"
wanted width    && job link new_sub width test_width.cpp "$fw/effects/stereo_width.cpp" "$fw/effects/helper/biquad.cpp"
wanted audio_io && job link new_sub audio_io $fake test_audio_io.cpp "$fw/audio/audio_io.cpp"
wanted audio_io && job link new_sub audio_io_mono -DSUB_OUT_CHANNELS=1 $fake test_audio_io.cpp "$fw/audio/audio_io.cpp"
wanted audio_io && job link new_nosub audio_io_nosub $fake test_audio_io.cpp "$fw/audio/audio_io.cpp"
wanted swap     && job link new_sub swap_mono -DSUB_OUT_CHANNELS=1 test_swap.cpp "$fw/audio/audio_io.cpp" "$fw/effects/dsp_pipeline.cpp" $(effects new_sub | grep -v dsp_pipeline)
wanted system   && job link new_sub system -DRELEASE_BUILD $fake test_system.cpp "$fw/control/system_control.cpp"
# shellcheck disable=SC2046
wanted menu_params && job link new_sub menu_params -DUSING_DISPLAY $fake test_menu_params.cpp "$fw"/control/display/menu_*.cpp $(control new_sub) $(effects new_sub)
# shellcheck disable=SC2046
wanted battery  && job link new_sub battery $fake test_battery.cpp "$fw/control/display/battery_monitor.cpp" "$fw"/control/param/p*.cpp "$fw/control/graph_control.cpp" "$fw/control/bt_link.cpp" "$fw/utils/crash_record.cpp" "$fw/utils/firmware_info.cpp" "$fw/audio/test_signal.cpp" "$fw/audio/compare.cpp" $(effects new_sub)
wanted tft      && job link new_sub tft -DUSING_DISPLAY $fake test_tft.cpp "$fw/control/display/st7789.cpp" "$fw"/control/display/t*.cpp
wanted spectrum && job link new_sub spectrum -DUSING_DISPLAY $fake test_spectrum.cpp "$fw/control/display/spectrum.cpp" "$fw/control/param/settings_manager.cpp"
wanted latch    && job link new_sub latch $fake test_latch.cpp "$fw/control/soft_latch.cpp"
wanted wifi     && job link new_sub wifi $fake -DREAL_WIFI test_wifi.cpp "$fw/control/wifi/wifi_manager.cpp"
wanted ws_out   && job link new_sub ws_out $fake -DRELEASE_BUILD -DUSE_BUILTIN_SERIAL test_ws_out.cpp "$fw/control/uart_protocol.cpp"
wanted web      && job link new_sub web $fake -DRELEASE_BUILD -DUSE_BUILTIN_SERIAL test_web.cpp "$fw/control/wifi/web_server.cpp" "$fw/control/wifi/access.cpp" "$fw/control/wifi/fw_update.cpp" "$fw/control/uart_protocol.cpp" "$fw/utils/firmware_info.cpp"
wanted crash    && job link new_sub crash $fake test_crash.cpp "$fw/control/uart_protocol.cpp"
wanted usb      && job link new_sub usb $fake -DARDUINO_USB_MODE=1 test_usb.cpp "$fw/control/uart_protocol.cpp"
# shellcheck disable=SC2046
wanted signal   && job link new_sub signal test_signal.cpp $(control new_sub) $(effects new_sub)
wanted compare  && job link new_sub compare $fake test_compare.cpp "$fw/audio/compare.cpp" $(control new_sub | grep -v compare) $(effects new_sub)
# shellcheck disable=SC2046
wanted sound    && job link new_sub sound $fake -DREAL_SOUNDS test_sound.cpp "$fw/audio/sound_player.cpp" $(control new_sub) $(effects new_sub)
panel_src="$fw/control/panel.cpp $fw/control/display/encoder.cpp $(echo "$fw"/control/param/p*.cpp) $fw/control/graph_control.cpp $fw/control/bt_link.cpp $fw/utils/crash_record.cpp $fw/utils/firmware_info.cpp $fw/audio/test_signal.cpp $fw/audio/compare.cpp"
# shellcheck disable=SC2046,SC2086
{ wanted panel  && job link new_sub panel $fake -DUSING_ENCODER -DUSING_AT_COMMAND_FOR_BT test_panel.cpp "$fw/control/system_control.cpp" $panel_src $(effects new_sub)
  wanted panel  && job link new_nosub panel_pots $fake -DUSING_ENCODER -DUSING_TONE_POTS test_panel.cpp "$fw/control/system_control.cpp" $panel_src $(effects new_nosub); }
# shellcheck disable=SC2046
wanted bt       && job link new_sub bt $fake -DREAL_SOUNDS -DREAL_BT -DUSING_AT_COMMAND_FOR_BT test_bt.cpp "$fw/audio/sound_player.cpp" "$fw/control/bt_at.cpp" "$fw/control/bt_link.cpp" $(control new_sub | grep -v bt_link) $(effects new_sub)
# The pages of the TFT, with LVGL as a library that is built once for each lv_conf.h. The switches of the board are those of esp32s3_full
LVGL="${LVGL:-$(ls -d "$PWD/$ROOT"/.pio/libdeps/*/lvgl 2>/dev/null | head -1)}"
screens() {
    local conf="$PWD/$ROOT/include/lvgl" f
    if [ ! -f "$B/lvgl/liblvgl.a" ] || [ "$conf/lv_conf.h" -nt "$B/lvgl/liblvgl.a" ]; then bash build_lvgl.sh "$LVGL" "$conf" "$PWD/$B/lvgl" > "$B/lvgl.log" 2>&1 || { tail -5 "$B/lvgl.log"; touch "$B/failed"; return; }; fi
    for f in "$fw"/control/display/fonts/*.c; do
        [ "$B/lvgl/$(basename "$f").o" -nt "$f" ] || gcc -O2 -w -DLV_CONF_INCLUDE_SIMPLE -I"$conf" -I"$LVGL" -c -o "$B/lvgl/$(basename "$f").o" "$f" || touch "$B/failed"
    done
    # shellcheck disable=SC2046
    link new_sub screens -I"$LVGL" -I"$conf" -DLV_CONF_INCLUDE_SIMPLE -DRELEASE_BUILD -DUSING_DISPLAY -DUSING_BATTERY_MON $fake test_screens.cpp "$fw"/control/display/menu*.cpp "$fw/control/display/touch_setup.cpp" "$fw/control/display/tft_frame.cpp" "$fw/control/display/spectrum.cpp" "$fw"/control/display/ui*.cpp \
        "$fw/control/wifi/access.cpp" "$fw/control/wifi/fw_update.cpp" "$fw"/control/param/p*.cpp "$fw/control/graph_control.cpp" "$fw/control/bt_link.cpp" "$fw/utils/crash_record.cpp" "$fw/utils/firmware_info.cpp" "$fw/audio/test_signal.cpp" "$fw/audio/compare.cpp" $(effects new_sub) "$B"/lvgl/*.c.o "$B/lvgl/liblvgl.a"
}
if wanted screens && [ -n "$LVGL" ]; then job screens; fi
for v in sub nosub; do
    n=new_$v
    # shellcheck disable=SC2046
    {
        wanted blocks      && job link $n blocks_$v test_blocks.cpp $(effects $n)
        wanted prof        && job link $n prof_$v $fake test_prof.cpp "$fw/control/log_stream.cpp" "$fw/utils/log_buffer.cpp" $(effects $n)
        wanted swap        && job link $n swap_$v test_swap.cpp "$fw/audio/audio_io.cpp" $(effects $n)
        wanted preset      && job link $n preset_$v test_preset.cpp $(control $n) $(effects $n)
        wanted graph_cmd   && job link $n graph_cmd_$v test_graph_cmd.cpp $(control $n) $(effects $n)
        wanted control     && job link $n control_$v test_control.cpp $(control $n) $(effects $n)
        wanted display     && job link $n display_$v -DUSING_DISPLAY $fake test_display.cpp "$fw"/control/display/menu*.cpp "$fw/control/display/spectrum.cpp" "$fw/control/display/touch_setup.cpp" $(control $n) $(effects $n)
        for w in ref new; do
            wanted pipeline && job link ${w}_$v pipeline_${w}_$v test_pipeline.cpp $(effects ${w}_$v)
            wanted protocol && job link ${w}_$v protocol_${w}_$v test_protocol.cpp $(control ${w}_$v) $(effects ${w}_$v)
            if wanted slots || wanted preset; then job link ${w}_$v slots_${w}_$v test_slots.cpp $(control ${w}_$v) $(effects ${w}_$v); fi
        done
    }
done
# shellcheck disable=SC2046
{ wanted system_tab || wanted backup; } && job link new_sub device_full -DREAL_SOUNDS -DREAL_SYSTEM -DUSING_ENCODER cli_device.cpp "$fw/control/system_control.cpp" "$fw/audio/sound_player.cpp" "$fw/control/display/battery_monitor.cpp" $panel_src $(effects new_sub)
# shellcheck disable=SC2046
{ wanted cli || wanted schematic || wanted schem_file; } && job link new_sub device -DREAL_SOUNDS -DUSING_ENCODER cli_device.cpp "$fw/audio/sound_player.cpp" "$fw/control/display/battery_monitor.cpp" $panel_src $(effects new_sub)
wait
[ -f "$B/failed" ] && { echo "FAIL  build"; exit 1; }

# Presets as REF saves them, for the tests that load them
if wanted slots || wanted preset; then
    for v in sub nosub; do job "$B/slots_ref_$v.exe" write "$B/slots_$v.txt" "$SEEDS" > "$B/slots_out_$v.ref.txt"; done
    wait
fi

# All at once, the output in order
names=()
run() {       # <name> <command>
    local o="$B/out_$1.txt"; shift
    "$@" > "$o" 2>&1 || echo "FAIL  exit code $? of $*" >> "$o"
}
start() { names+=("$1"); job run "$@"; }
same() {      # <test> <sub|nosub> <arguments>: same output from both versions?
    local t="$1" v="$2" tag w n; shift 2
    tag="$t, $v$(printf ', %s' "$@")"
    local o="$B/${t}_out_$v$(printf '_%s' "$@")"
    for w in ref new; do "$B/${t}_${w}_$v.exe" "$@" > "$o.$w.txt" & done; wait
    n=$(wc -l < "$o.new.txt")
    if [ "$n" -gt 0 ] && cmp -s "$o.ref.txt" "$o.new.txt"; then echo "PASS  same as $REF: $tag ($n lines)"; return; fi
    echo "FAIL  differs from $REF: $tag"
    diff "$o.ref.txt" "$o.new.txt" | head -4
}
slots() {     # <sub|nosub>
    local o="$B/slots_out_$1" n
    "$B/slots_new_$1.exe" read "$B/slots_$1.txt" > "$o.new.txt"
    n=$(wc -l < "$o.new.txt")
    if [ "$n" -gt 0 ] && cmp -s "$o.ref.txt" "$o.new.txt"; then echo "PASS  presets of $REF load as they do there: $1 ($n lines)"; return; fi
    echo "FAIL  presets of $REF: $1"
    diff "$o.ref.txt" "$o.new.txt" | head -6
}
for t in graph filter compander detector bassenh dcblock limiter delay xover eq exciter isf leveler width system audio_io menu_params tft spectrum panel battery latch usb wifi ws_out web crash sound signal compare bt; do wanted $t && start $t "$B/$t.exe"; done
if wanted screens; then
    if [ -n "$LVGL" ]; then rm -rf "$B/pages" && mkdir -p "$B/pages" && start screens "$B/screens.exe" "$B/pages"; else echo "SKIP  screens: no LVGL"; fi
fi
wanted loudness && for p in use 44100 48000 96000; do start loudness_$p "$B/loudness.exe" $p; done
for t in audio_io swap; do wanted $t && start ${t}_mono "$B/${t}_mono.exe"; done      # sub output with one channel (classic ESP32)
wanted panel && start panel_pots "$B/panel_pots.exe"
wanted audio_io && start audio_io_nosub "$B/audio_io_nosub.exe"
for v in sub nosub; do
    for t in blocks prof swap control display; do wanted $t && start ${t}_$v "$B/${t}_$v.exe"; done
    if wanted graph_cmd; then for p in commands websocket control rate; do start graph_cmd_${v}_$p "$B/graph_cmd_$v.exe" $p; done; fi
    wanted preset && start preset_$v "$B/preset_$v.exe" "$B/slots_$v.txt"
done
for t in cli_graph schematic schem_file; do
    wanted "${t%_graph}" || continue
    if command -v node > /dev/null; then start "${t%_graph}" node --no-warnings "test_$t.mjs" "$B/device.exe"; else echo "SKIP  $t: node not found"; fi
done
if wanted system_tab; then
    if command -v node > /dev/null; then start system_tab node --no-warnings test_system_tab.mjs "$B/device_full.exe"; else echo "SKIP  system_tab: node not found"; fi
fi
if wanted backup; then
    if command -v node > /dev/null; then start backup node --no-warnings test_backup.mjs "$B/device_full.exe"; else echo "SKIP  backup: node not found"; fi
fi
if wanted web; then
    if command -v node > /dev/null; then start web_app node --no-warnings test_web.mjs "$B/web.exe"; else echo "SKIP  web_app: node not found"; fi
fi
if wanted serial; then
    if command -v node > /dev/null; then start serial node --no-warnings test_serial.mjs; else echo "SKIP  serial: node not found"; fi
fi
for t in discover firmware reconnect; do
    wanted "$t" || continue
    if command -v node > /dev/null && [ -d "$ROOT/dsp-control-app/node_modules/ws" ]; then start $t node --no-warnings test_$t.mjs
    else echo "SKIP  $t: node or the packages of the app not found"; fi
done
if wanted ws; then
    if command -v node > /dev/null && [ -d "$ROOT/dsp-control-app/node_modules/ws" ]; then start ws node --no-warnings test_ws.mjs
    else echo "SKIP  ws: node or the packages of the app not found"; fi
fi
if wanted pages; then
    if python -c '' 2> /dev/null; then start pages python -B test_pages.py; else echo "SKIP  pages: python not found"; fi
fi
if wanted quiet_upload; then
    if python -c 'import serial' 2> /dev/null; then start quiet_upload python -B test_quiet_upload.py; else echo "SKIP  quiet_upload: python with pyserial not found"; fi
fi
if wanted protocol; then for v in sub nosub; do start protocol_$v same protocol $v "$SEEDS"; done; fi
if wanted slots; then for v in sub nosub; do start slots_$v slots $v; done; fi
if wanted pipeline; then
    for mode in single dual; do
        for fs in 44100 48000 96000; do start pipeline_sub_${mode}_$fs same pipeline sub $mode $fs "$SEEDS"; done
        start pipeline_nosub_$mode same pipeline nosub $mode 96000 "$SEEDS"
    done
fi
wait
fail=0
for n in "${names[@]}"; do
    echo "-- $n"; cat "$B/out_$n.txt"
    grep -q '^FAIL' "$B/out_$n.txt" && fail=1
    grep -q '^PASS' "$B/out_$n.txt" || { echo "FAIL  no result"; fail=1; }
done
exit $fail
