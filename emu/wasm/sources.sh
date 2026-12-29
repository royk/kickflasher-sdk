#!/bin/sh
# Print a fingerprint of the sources behind one Wasm module: jit or panel.
# The build scripts store it next to the module, and emu/check.sh compares it.
set -eu
cd "$(dirname "$0")/.."
case "$1" in
jit) set -- kf_jit_boot.c kf_insn_cases.h wasm/build_jit.sh ;;
panel) set -- kf_jit_panel.c wasm/build_jit_panel.sh ;;
*) echo "usage: $0 jit|panel" >&2; exit 1 ;;
esac
cat kf_controls.h kf_image.h kf_interp.c kf_interp.h kf_cpu.c kf_cpu.h kf_vfp.c kf_jit.c kf_jit.h "$@" | cksum
