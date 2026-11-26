#!/bin/sh
# Generate build/generated/graphics/shader_*.h (WGSL) from
# src/graphics/shaders/*.glsl with the pinned sokol-shdc, then minify the
# WGSL in them (tools/minify_wgsl.py) by assigning fresh short names to
# declared spellings in frequency order per module and removing comments
# and unnecessary spaces. Keep the entry point, keywords, reserved words,
# built-in names, swizzles, attributes and directives. The headers are build output:
# platforms/web/Makefile runs this whenever a header is older than a .glsl,
# this script or the minifier, and adds build/generated to its include path.
# Skips when every header is newer than every input.

set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
OUT="$ROOT/build/generated/graphics"
SHDC="$ROOT/tools/bin/sokol-shdc"
SHDC_COMMIT=af9a893b745c9302114791cde57371b66af9aed6
SHDC_SHA256=92db37975ad7ff3c3c9bc27cba1503287377cb287ebabf60d1c6b597abfa3244
SHDC_URL="https://github.com/floooh/sokol-tools-bin/raw/$SHDC_COMMIT/bin/osx_arm64/sokol-shdc"

PROGRAMS="scene shadow sky bloom tree garden life"

stale=0
for prog in $PROGRAMS program_count; do
    h="$OUT/shader_$prog.h"
    if [ ! -f "$h" ] || [ "$0" -nt "$h" ] || [ "$ROOT/tools/minify_wgsl.py" -nt "$h" ] ||
       [ -n "$(find "$ROOT/src/graphics/shaders" -name '*.glsl' -newer "$h")" ]; then
        stale=1
    fi
done
[ "$stale" -eq 1 ] || exit 0

compiler=$SHDC
if [ ! -f "$SHDC" ]; then
    if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
        echo "ERROR: the pinned sokol-shdc binary is for macOS arm64 only" >&2
        exit 1
    fi
    mkdir -p "$ROOT/tools/bin"
    compiler=$(mktemp "$SHDC.XXXXXX")
    trap 'rm -f "$compiler"' EXIT
    echo "Fetching pinned sokol-shdc $SHDC_COMMIT..."
    curl --fail --location --retry 3 --proto '=https' "$SHDC_URL" --output "$compiler"
fi
if [ "$(shasum -a 256 "$compiler" | awk '{print $1}')" != "$SHDC_SHA256" ]; then
    echo "ERROR: sokol-shdc checksum mismatch. Remove an invalid tools/bin/sokol-shdc and retry." >&2
    exit 1
fi
if [ "$compiler" != "$SHDC" ]; then
    chmod +x "$compiler"
    mv "$compiler" "$SHDC"
fi

# Every header is written and minified in a scratch folder and moved into
# place only when all steps succeeded, so a failed run leaves them stale and
# the next one runs again.
mkdir -p "$OUT"
TMP=$(mktemp -d "$OUT/.regen.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
set --
for prog in $PROGRAMS; do
    input="$ROOT/src/graphics/shaders/$prog.glsl"
    set -- "$@" "$input"
    "$SHDC" -i "$input" -o "$TMP/shader_$prog.h" \
        -l wgsl -f sokol --no-log-cmdline
done
python3 "$ROOT/tools/minify_wgsl.py" "$TMP"/shader_*.h
# The shader pool has room for one shader per program, including phone-only ones.
awk '$1 == "@program" { count++ }
     END { print "#define GFX_SHADER_PROGRAM_COUNT " count }' "$@" > "$TMP/shader_program_count.h"
mv -f "$TMP"/shader_*.h "$OUT"/
echo "Generated build/generated/graphics/shader_{$(echo $PROGRAMS | tr ' ' ','),program_count}.h"
