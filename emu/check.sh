#!/bin/sh
# Fast instruction and stock-firmware checks after an SDK or emulator change.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"

if command -v arm-none-eabi-g++ >/dev/null 2>&1; then
    make -C firmware
elif [ ! -f firmware/build/Kickflasher.elf ]; then
    echo "missing firmware/build/Kickflasher.elf and arm-none-eabi-g++ is not on PATH" >&2
    exit 1
elif [ firmware/main.cpp -nt firmware/build/Kickflasher.elf ]; then
    echo "warning: firmware/main.cpp is newer than the existing ELF; install arm-none-eabi-g++ to rebuild" >&2
fi

# A Wasm module built from older sources would hide a new bug, or an old one.
fresh() { # name in web/, name for sources.sh, build script
    [ "$(cat "emu/web/$1.sources" 2>/dev/null)" = "$(emu/wasm/sources.sh "$2")" ] && return 0
    if ! command -v emcc >/dev/null 2>&1; then
        echo "FAIL stale: emu/web/$1.js is older than its sources; install Emscripten and run emu/wasm/$3" >&2
        return 1
    fi
    echo "emu/web/$1.js is older than its sources, rebuilding"
    "emu/wasm/$3"
}
fresh kf_jit jit build_jit.sh
if [ -f emu/web/kf_emu.js ]; then
    fresh kf_emu panel build_jit_panel.sh
fi

make -C emu kf_check kf_insn_check kf_emu_native

# Every instruction form: Unicorn checks the interpreter, and the interpreter
# checks the Wasm JIT.
emu/kf_insn_check
if command -v node >/dev/null 2>&1; then
    node emu/web/kf_jit.js --insn-check
fi

WASM_FLAG=
if command -v node >/dev/null 2>&1 && [ -f emu/web/kf_jit.js ] && [ -f emu/web/kf_jit.wasm ]; then
    :
else
    WASM_FLAG=--wasm-skipped
fi

# A raw .bin has no symbols or addresses: its vector table has to place it.
bin_out=$(mktemp)
emu/kf_check --elf firmware/build/Kickflasher.bin >"$bin_out" 2>&1 &
bin_pid=$!

freeze_pid=
sync_pid=
effects_pid=
view_pid=
pots_pid=
if [ -z "$WASM_FLAG" ]; then
    node emu/web/kf_jit.js --freeze-check firmware/build/Kickflasher.elf &
    freeze_pid=$!
    node emu/web/kf_jit.js --sync-check firmware/build/Kickflasher.elf &
    sync_pid=$!
    node emu/web/kf_jit.js --effects-check firmware/build/Kickflasher.elf &
    effects_pid=$!
    node emu/web/kf_jit.js --freeze-view-check firmware/build/Kickflasher.elf &
    view_pid=$!
    node emu/web/kf_jit.js --pots-check firmware/build/Kickflasher.elf &
    pots_pid=$!
fi

# Fail the suite if the native emulator hangs.
python3 - "$WASM_FLAG" <<'PY'
import subprocess, sys
flag = sys.argv[1]
cmd = ["emu/kf_check", "--elf", "firmware/build/Kickflasher.elf"]
if flag:
    cmd.append(flag)
try:
    rc = subprocess.run(cmd, timeout=75).returncode
except subprocess.TimeoutExpired:
    print("FAIL freeze: native checks exceeded 75s")
    sys.exit(1)
sys.exit(rc)
PY

# The .bin run started above, next to the ELF run.
if wait "$bin_pid"; then
    echo "PASS bin"
else
    cat "$bin_out"
    echo "FAIL bin: the same checks failed on firmware/build/Kickflasher.bin" >&2
    exit 1
fi
rm -f "$bin_out"

if [ -n "$freeze_pid" ]; then
    wait "$freeze_pid"
    wait "$sync_pid"
    wait "$effects_pid"
    wait "$view_pid"
    wait "$pots_pid"
fi

if [ -z "$WASM_FLAG" ]; then
    wasm_out=$(mktemp)
    if python3 - "$wasm_out" <<'PY'
import subprocess, sys
out_path = sys.argv[1]
try:
    proc = subprocess.run(
        ["node", "emu/web/kf_jit.js", "firmware/build/Kickflasher.elf"],
        capture_output=True,
        text=True,
        timeout=15,
    )
except subprocess.TimeoutExpired:
    print("FAIL wasm: JIT boot exceeded 15s")
    sys.exit(1)
open(out_path, "w").write(proc.stdout + proc.stderr)
sys.exit(proc.returncode)
PY
    then
        if grep -q 'hash=a91cf62b' "$wasm_out" && grep -q 'fb=76800' "$wasm_out"; then
            hash_line=$(grep 'hash=a91cf62b' "$wasm_out" | tail -n 1)
            echo "PASS wasm $hash_line"
        else
            echo "FAIL wasm: settled Drive hash was not a91cf62b"
            cat "$wasm_out"
            rm -f "$wasm_out"
            exit 1
        fi
    else
        echo "FAIL wasm: JIT boot failed"
        cat "$wasm_out"
        rm -f "$wasm_out"
        exit 1
    fi
    rm -f "$wasm_out"
fi

if command -v arm-none-eabi-g++ >/dev/null 2>&1; then
    make -C examples/Sidechain
    side_wav=$(mktemp /tmp/kf-sidechain.XXXXXX)
    if emu/kf_emu_native --elf examples/Sidechain/build/Sidechain.elf \
        --sidechain 110 --wav-out "$side_wav" --bench 200 >/tmp/kf-sidechain.out
    then
        python3 - "$side_wav" <<'PY'
import math, struct, sys, wave
path = sys.argv[1]
with wave.open(path, "rb") as wav:
    frames = wav.getnframes()
    raw = wav.readframes(frames)
    ch = wav.getnchannels()
    sw = wav.getsampwidth()
if sw != 2 or frames < 48:
    print("FAIL sidechain: unexpected WAV")
    sys.exit(1)
samples = struct.unpack("<" + "h" * (len(raw) // 2), raw)
left = samples[0::ch]
acc = sum(s * s for s in left) / max(1, len(left))
rms = math.sqrt(acc) / 32768.0
if rms < 0.05:
    print("FAIL sidechain: IN 3 did not reach firmware, rms=%.4f" % rms)
    sys.exit(1)
print("PASS sidechain rms=%.4f" % rms)
PY
    else
        echo "FAIL sidechain: native run failed"
        cat /tmp/kf-sidechain.out
        rm -f "$side_wav"
        exit 1
    fi
    rm -f "$side_wav"
fi
