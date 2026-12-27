#!/bin/sh
# Build the interpreter plus the Wasm block JIT for Node.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
OUT="$ROOT/emu/web"
mkdir -p "$OUT"
emcc -O2 -std=c11 -DKF_WASM_JIT -I"$ROOT/emu" \
    "$ROOT/emu/kf_jit_boot.c" "$ROOT/emu/kf_interp.c" "$ROOT/emu/kf_cpu.c" \
    "$ROOT/emu/kf_vfp.c" "$ROOT/emu/kf_jit.c" \
    -lm -o "$OUT/kf_jit.js" \
    -s NODERAWFS=1 \
    -s INITIAL_MEMORY=134217728 \
    -s EXPORTED_FUNCTIONS=_main,_kf_jit_read,_kf_jit_write,_kf_jit_vfp,_kf_jit_fmaf \
    -s EXPORTED_RUNTIME_METHODS=ccall \
    -s ALLOW_MEMORY_GROWTH=0 \
    -s ALLOW_TABLE_GROWTH=1 \
    -s ENVIRONMENT=node
"$ROOT/emu/wasm/sources.sh" jit > "$OUT/kf_jit.sources"
