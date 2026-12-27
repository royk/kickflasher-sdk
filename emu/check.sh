#!/bin/sh
# Fast stock-firmware checks after an SDK or emulator change.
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

make -C emu kf_check

WASM_FLAG=
if command -v node >/dev/null 2>&1 && [ -f emu/web/kf_jit.js ] && [ -f emu/web/kf_jit.wasm ]; then
    :
else
    WASM_FLAG=--wasm-skipped
fi

# Fail the suite if the native emulator hangs.
python3 - "$WASM_FLAG" <<'PY'
import subprocess, sys
flag = sys.argv[1]
cmd = ["emu/kf_check", "--elf", "firmware/build/Kickflasher.elf"]
if flag:
    cmd.append(flag)
try:
    rc = subprocess.run(cmd, timeout=30).returncode
except subprocess.TimeoutExpired:
    print("FAIL freeze: native checks exceeded 30s")
    sys.exit(1)
sys.exit(rc)
PY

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
        if grep -q 'hash=502c4a4f' "$wasm_out" && grep -q 'fb=76800' "$wasm_out"; then
            hash_line=$(grep 'hash=502c4a4f' "$wasm_out" | tail -n 1)
            echo "PASS wasm $hash_line"
        else
            echo "FAIL wasm: settled Drive hash was not 502c4a4f"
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
