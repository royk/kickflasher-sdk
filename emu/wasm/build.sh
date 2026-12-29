#!/bin/sh
# Build the native Kickflasher core to WebAssembly.
# Unicorn needs a TCI interpreter on WASM; stock Unicorn 2.1.4 only JITs.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
EMU="$ROOT/emu"
SRC="$EMU/.unicorn-src"
BUILD="$EMU/.unicorn-wasm"
OUT="$EMU/web"
UNICORN_REPO=${UNICORN_REPO:-https://github.com/petabyt/unicorn.git}
UNICORN_REF=${UNICORN_REF:-tci-emscripten}

if ! command -v emcc >/dev/null 2>&1; then
    echo "emcc is required. Install Emscripten, then rerun this script." >&2
    exit 1
fi
if ! command -v cmake >/dev/null 2>&1; then
    echo "cmake is required." >&2
    exit 1
fi
if ! command -v pkg-config >/dev/null 2>&1; then
    echo "pkg-config is required." >&2
    exit 1
fi

if [ ! -d "$SRC/.git" ]; then
    git clone --depth 1 --branch "$UNICORN_REF" "$UNICORN_REPO" "$SRC"
fi

python3 "$EMU/wasm/patch_unicorn.py" "$SRC"

# Host CMake on macOS otherwise forces x86_64;arm64, which emcc rejects.
python3 - "$SRC/CMakeLists.txt" <<'PY'
from pathlib import Path
import sys
path = Path(sys.argv[1])
text = path.read_text()
old = "if(APPLE)\n    # The cibuildwheel"
new = "if(APPLE AND NOT CMAKE_TOOLCHAIN_FILE MATCHES \"Emscripten\")\n    # The cibuildwheel"
if old in text:
    path.write_text(text.replace(old, new, 1))
text = path.read_text()
text = text.replace(
    'if (${UC_RET} GREATER "0")\n                set(UNICORN_TARGET_ARCH "tci")',
    'if (${UC_RET} GREATER_EQUAL "0")\n                set(UNICORN_TARGET_ARCH "tci")',
)
path.write_text(text)
PY

mkdir -p "$BUILD"
emcmake cmake -S "$SRC" -B "$BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DUNICORN_BUILD_TESTS=OFF \
    -DUNICORN_INSTALL=OFF \
    -DUNICORN_LEGACY_STATIC_ARCHIVE=ON \
    -DUNICORN_INTERPRETER=ON \
    -DUNICORN_ARCH=arm
if [ ! -s "$BUILD/config-host.mak" ]; then
    echo "Unicorn configure did not write config-host.mak" >&2
    exit 1
fi
cmake --build "$BUILD" --config Release -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

LIB=""
for candidate in \
    "$BUILD/libunicorn.a" \
    "$BUILD/libunicorn-common.a"
do
    if [ -f "$candidate" ]; then
        LIB="$candidate"
        break
    fi
done
if [ -z "$LIB" ]; then
    echo "Unicorn WASM library was not produced:" >&2
    ls -la "$BUILD" >&2
    exit 1
fi

mkdir -p "$OUT"

# Node bench: same CLI as the native runner, with the host filesystem.
emcc -O2 -std=gnu11 -I"$SRC/include" \
    "$EMU/kf_emu.c" "$EMU/kf_emu_cli.c" \
    "$BUILD/libunicorn.a" \
    -lm \
    -sNODERAWFS=1 \
    -sALLOW_MEMORY_GROWTH=1 \
    -sINITIAL_MEMORY=268435456 \
    -sSTACK_SIZE=1048576 \
    -sENVIRONMENT=node \
    -o "$OUT/kf_emu_wasm.js"

# Browser module: C ABI only, loaded from a Worker.
emcc -O2 -std=gnu11 -I"$SRC/include" \
    "$EMU/kf_emu.c" \
    "$BUILD/libunicorn.a" \
    -lm \
    -sMODULARIZE=1 \
    -sEXPORT_ES6=1 \
    -sEXPORT_NAME=createKfModule \
    -sEXPORTED_FUNCTIONS='["_kf_create","_kf_destroy","_kf_load","_kf_turn_knob","_kf_press_knob","_kf_set_button","_kf_set_footswitch","_kf_boot","_kf_run_audio_block","_kf_run_idle","_kf_framebuffer","_kf_leds","_kf_effect_index","_kf_audio_callbacks","_kf_spi1_bytes","_kf_fb_nonzero","_kf_pc","_kf_stop_reason","_malloc","_free"]' \
    -sEXPORTED_RUNTIME_METHODS='["ccall","cwrap","HEAPU8","HEAPU16","HEAPF32","UTF8ToString","getValue"]' \
    -sALLOW_MEMORY_GROWTH=1 \
    -sINITIAL_MEMORY=268435456 \
    -sSTACK_SIZE=1048576 \
    -sENVIRONMENT=web,worker,node \
    -sFILESYSTEM=0 \
    -o "$OUT/kf_emu.js"

echo "wrote $OUT/kf_emu_wasm.js and $OUT/kf_emu.js"
