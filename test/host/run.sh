#!/usr/bin/env bash
# Host tests of the effect graph (compiler, switching, presets, commands, CLI), the pipeline, the mute logic, the I2S clock setup
# and the output fades. Needs g++ with C++20, and node for the CLI test; run from anywhere.
#   test/host/run.sh [seeds]      REF=<commit> compares with another version
# The pipeline test compares every output sample with firmware v20 (REF), bit by bit.
set -u
REF="${REF:-a91c573}"
SEEDS="${1:-40}"
cd "$(dirname "$0")" || exit 2
ROOT=../..
B=build
mkdir -p "$B"
FLAGS="-std=gnu++20 -O2 -ffp-contract=off -w -Istub -DDSP_DUAL_CORE=1 -DDSP_SPLIT_HOST"
fail=0

if [ "$(cat "$B/ref.id" 2>/dev/null)" != "$REF" ]; then
    rm -rf "$B/ref" && mkdir -p "$B/ref"
    git -C "$ROOT" archive "$REF" include src | tar -x -C "$B/ref" || exit 2
    echo "$REF" > "$B/ref.id"
fi

build() {   # <tree> <exe> [sub|nosub]: nosub = config.h without USING_SUB_OUT
    local t="$1" exe="$2" inc="$B/inc_$2"
    rm -rf "$inc" && mkdir -p "$inc" && cp "$t"/include/*.h "$inc"/
    if [ "$3" = nosub ]; then sed -i -E 's/^#define USING_SUB_OUT\b/\/\/&/' "$inc/config.h"; fi
    # shellcheck disable=SC2086
    g++ $FLAGS -I"$inc" -I"$t/src" -o "$B/$exe" test_pipeline.cpp "$t"/src/effects/*.cpp "$t"/src/effects/helper/*.cpp
}

# Effects as objects, shared by the tests below: <sub|nosub>
effects() {
    local v="$1" inc="$B/inc_fx_$1" o="$B/fx_$1" f p=()
    rm -rf "$inc" "$o" && mkdir -p "$inc" "$o" && cp "$ROOT"/include/*.h "$inc"/
    if [ "$v" = nosub ]; then sed -i -E 's/^#define USING_SUB_OUT\b/\/\/&/' "$inc/config.h"; fi
    for f in "$ROOT"/src/effects/*.cpp "$ROOT"/src/effects/helper/*.cpp; do
        # shellcheck disable=SC2086
        g++ $FLAGS $S3 -I"$inc" -I"$ROOT/src" -c -o "$o/$(basename "$f" .cpp).o" "$f" & p+=($!)
    done
    for f in "${p[@]}"; do wait "$f" || return 1; done
}
with_effects() {   # <sub|nosub> <exe> <sources>
    local v="$1" exe="$2"; shift 2
    # shellcheck disable=SC2086
    g++ $FLAGS $S3 -I"$B/inc_fx_$v" -I"$ROOT/src" -o "$B/${exe}_$v.exe" "$@" "$B/fx_$v"/*.o
}
S3="-DAQ_HOST -DCONFIG_IDF_TARGET_ESP32S3"

pids=()
if [ -f "$ROOT/src/effects/dsp_graph.cpp" ]; then
    g++ $FLAGS -I"$ROOT/include" -I"$ROOT/src" -o "$B/graph.exe" test_graph.cpp "$ROOT/src/effects/dsp_graph.cpp" & pids+=($!)
fi
g++ $FLAGS -DHOST_FAKE_TIME -DCONFIG_IDF_TARGET_ESP32S3 -I"$ROOT/include" -I"$ROOT/src" -o "$B/audio_io.exe" test_audio_io.cpp "$ROOT/src/audio/audio_io.cpp" & pids+=($!)
g++ $FLAGS -DHOST_FAKE_TIME -DCONFIG_IDF_TARGET_ESP32S3 -I"$ROOT/include" -I"$ROOT/src" -o "$B/system.exe" test_system.cpp "$ROOT/src/control/system_control.cpp" & pids+=($!)
for v in sub nosub; do
    r="$B/ref_$v.exe"
    if ! { [ -x "$r" ] && [ "$r" -nt test_pipeline.cpp ] && [ "$r" -nt "$B/ref.id" ]; }; then build "$B/ref" ref_$v.exe $v & pids+=($!); fi
    build "$ROOT" new_$v.exe $v & pids+=($!)
done
for v in sub nosub; do
    (
        effects $v || exit 1
        q=()
        with_effects $v swap      test_swap.cpp "$ROOT/src/audio/audio_io.cpp" & q+=($!)
        with_effects $v preset    test_preset.cpp "$ROOT/src/control/param/preset_manager.cpp" & q+=($!)
        with_effects $v graph_cmd test_graph_cmd.cpp "$ROOT/src/control/graph_control.cpp" & q+=($!)
        with_effects $v device    cli_device.cpp "$ROOT/src/control/graph_control.cpp" & q+=($!)
        for p in "${q[@]}"; do wait "$p" || exit 1; done
    ) & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p" || { echo "FAIL  build"; exit 1; }; done

if [ -x "$B/graph.exe" ]; then "$B/graph.exe" || fail=1; fi
"$B/system.exe" || fail=1
"$B/audio_io.exe" || fail=1
for v in sub nosub; do
    for t in swap preset graph_cmd; do echo "-- $t, $v"; "$B/${t}_$v.exe" || fail=1; done
done
if command -v node > /dev/null; then node --no-warnings test_cli_graph.mjs "$B/device_sub.exe" || fail=1
else echo "SKIP  CLI: node not found"; fi

# All configurations at once, one process at a time in each
one() {   # <sub|nosub> <mode> <fs>
    local v="$1"; shift
    local tag="${v}_$1_$2"
    "$B/ref_$v.exe" "$1" "$2" "$SEEDS" > "$B/ref_$tag.txt"
    "$B/new_$v.exe" "$1" "$2" "$SEEDS" > "$B/new_$tag.txt"
    local n; n=$(wc -l < "$B/new_$tag.txt")
    if [ "$n" -gt 0 ] && cmp -s "$B/ref_$tag.txt" "$B/new_$tag.txt"; then
        echo "PASS  pipeline = v20, $v, $1 core, $2 Hz ($n lines)"
    else
        echo "FAIL  pipeline differs from v20, $v, $1 core, $2 Hz"
        diff "$B/ref_$tag.txt" "$B/new_$tag.txt" | head -4
        return 1
    fi
}
pids=()
for mode in single dual; do
    for fs in 44100 48000 96000; do one sub $mode $fs & pids+=($!); done
    one nosub $mode 96000 & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p" || fail=1; done
exit $fail
