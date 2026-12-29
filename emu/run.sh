#!/bin/sh
# Build what is out of date, then serve the emulator page and open it.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"

if command -v arm-none-eabi-g++ >/dev/null 2>&1; then
    echo "building the firmware"
    log=$(mktemp)
    if ! make firmware >"$log" 2>&1; then
        cat "$log" >&2
        rm -f "$log"
        exit 1
    fi
    rm -f "$log"
elif [ -f firmware/build/Kickflasher.bin ]; then
    echo "warning: arm-none-eabi-g++ is not on PATH, running the firmware as last built" >&2
else
    echo "missing firmware/build/Kickflasher.bin and arm-none-eabi-g++ is not on PATH" >&2
    exit 1
fi

if [ ! -f emu/web/kf_emu.js ] || [ "$(cat emu/web/kf_emu.sources 2>/dev/null)" != "$(emu/wasm/sources.sh panel)" ]; then
    if command -v emcc >/dev/null 2>&1; then
        echo "building the emulator"
        emu/wasm/build_jit_panel.sh
    elif [ -f emu/web/kf_emu.js ]; then
        echo "warning: the emulator is older than its sources; install Emscripten to rebuild it" >&2
    else
        echo "missing emu/web/kf_emu.js; install Emscripten to build it" >&2
        exit 1
    fi
fi

exec python3 emu/serve.py "$@"
