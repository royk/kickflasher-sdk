#!/usr/bin/env python3
"""Boot the same Kickflasher image on the Python oracle and the native core."""

from __future__ import annotations

import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

from kf_emu import DEFAULT_ELF, ElfImage, KickflasherMachine  # noqa: E402


def boot_python(elf_path: Path) -> dict:
    elf = ElfImage(elf_path)
    machine = KickflasherMachine(elf)
    for _ in range(4000):
        machine.run_slice(80000)
        if (
            machine.audio_callbacks >= 8
            and machine.spi_bytes[0x40013000] > 153600
            and machine.framebuffer_stats()["nonzero"] > 1000
        ):
            break
    snap = machine.snapshot()
    fb = machine.framebuffer_stats()["bytes"]
    snap["fb_sha1"] = hashlib.sha1(fb).hexdigest()
    return snap


def boot_native(native: Path, elf_path: Path) -> dict:
    proc = subprocess.run(
        [str(native), "--elf", str(elf_path), "--ppm", "/tmp/kf-native-compare.ppm"],
        check=False,
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise SystemExit(proc.stdout + proc.stderr)
    snap = {}
    for line in proc.stdout.splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            snap[key] = value
    ppm = Path("/tmp/kf-native-compare.ppm").read_bytes()
    payload = ppm.split(b"\n", 3)[-1]
    snap["fb_sha1"] = hashlib.sha1(payload).hexdigest()
    snap["audio_callbacks"] = int(snap["audio_callbacks"])
    snap["framebuffer_nonzero"] = int(snap["framebuffer_nonzero"])
    snap["effect_index"] = int(snap["effect_index"])
    snap["spi1_bytes"] = int(snap["spi1_bytes"])
    return snap


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", default=str(DEFAULT_ELF))
    parser.add_argument("--native", default=str(Path(__file__).resolve().parent / "kf_emu_native"))
    args = parser.parse_args()

    py = boot_python(Path(args.elf))
    native = boot_native(Path(args.native), Path(args.elf))

    print(f"python  audio={py['audio_callbacks']} fb={py['fb_nonzero']} effect={py['effect_index']} spi1={py['spi1_bytes']} sha1={py['fb_sha1']}")
    print(f"native  audio={native['audio_callbacks']} fb={native['framebuffer_nonzero']} effect={native['effect_index']} spi1={native['spi1_bytes']} sha1={native['fb_sha1']}")

    ok = (
        py["audio_callbacks"] > 0
        and native["audio_callbacks"] > 0
        and py["fb_nonzero"] > 1000
        and native["framebuffer_nonzero"] > 1000
        and py["effect_index"] == native["effect_index"]
        and py["fb_nonzero"] == native["framebuffer_nonzero"]
        and py["audio_callbacks"] == native["audio_callbacks"]
        and py["spi1_bytes"] == native["spi1_bytes"]
    )
    print("match" if ok else "MISMATCH")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
