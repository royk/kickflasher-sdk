#!/bin/sh
# Build the interpreter plus Wasm JIT as the browser panel module.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
OUT="$ROOT/emu/web"
mkdir -p "$OUT"
emcc -O2 -std=c11 -DKF_WASM_JIT -I"$ROOT/emu" \
    "$ROOT/emu/kf_jit_panel.c" "$ROOT/emu/kf_interp.c" "$ROOT/emu/kf_cpu.c" \
    "$ROOT/emu/kf_vfp.c" "$ROOT/emu/kf_jit.c" \
    -lm -o "$OUT/kf_emu.js" \
    -s MODULARIZE=1 \
    -s EXPORT_ES6=1 \
    -s EXPORT_NAME=createKfModule \
    -s EXPORTED_FUNCTIONS=_kf_create,_kf_destroy,_kf_load,_kf_turn_knob,_kf_press_knob,_kf_move_pot,_kf_update_mode,_kf_set_button,_kf_set_footswitch,_kf_set_sidechain,_kf_midi_in,_kf_boot,_kf_run_audio_block,_kf_run_idle,_kf_framebuffer,_kf_leds,_kf_effect_index,_kf_audio_callbacks,_kf_spi1_bytes,_kf_fb_nonzero,_kf_pc,_kf_stop_reason,_kf_jit_read,_kf_jit_write,_kf_jit_vfp,_kf_jit_fmaf,_malloc,_free \
    -s EXPORTED_RUNTIME_METHODS=ccall,cwrap,HEAPU8,HEAPU16,HEAPF32,UTF8ToString,getValue \
    -s ALLOW_MEMORY_GROWTH=0 \
    -s INITIAL_MEMORY=134217728 \
    -s ALLOW_TABLE_GROWTH=1 \
    -s ENVIRONMENT=web,worker,node \
    -s FILESYSTEM=0
"$ROOT/emu/wasm/sources.sh" panel > "$OUT/kf_emu.sources"
