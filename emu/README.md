# Firmware emulator

This runs the same `Kickflasher.elf` or `.bin` the Daisy would flash. It
emulates the STM32H750 Cortex-M7 and the peripherals libDaisy touches at
boot: clocks, SysTick, QSPI, SDRAM, SAI DMA audio, ADC knobs, GPIO, and the
SPI display and LED rings. USB MIDI is stubbed so `Init()` can return.

No Daisy or ST-Link is required.

## Setup

```
python3 -m venv emu/.venv
emu/.venv/bin/pip install unicorn
make -C firmware
make -C emu
```

## Python oracle

```
emu/.venv/bin/python emu/kf_emu.py --ppm /tmp/kickflasher-fb.ppm
```

A successful run boots the stock firmware, draws the Drive screen into the
SDRAM framebuffer, and executes audio callbacks. `--ppm` writes that
framebuffer as a 320x240 image.

## Native core

`emu/kf_emu.c` is the same machine behind a small C ABI in `emu/kf_emu.h`:
load an ELF or `.bin`, set knobs, buttons, and footswitches, feed a stereo
block, run until the next audio callback, and read the 320x240 framebuffer
and LED state.

```
make -C emu
emu/kf_emu_native --elf firmware/build/Kickflasher.elf --ppm /tmp/kf-native.ppm --bench 500 --host-audio
emu/kf_emu_native --bin firmware/build/Kickflasher.bin --bench 200
emu/.venv/bin/python emu/compare.py
```

`compare.py` boots the same image on the Python oracle and the native core
and checks audio callback count, framebuffer occupancy, `effect_index`, and
SPI1 byte count.

On this machine, stock firmware after boot measured about 1.09x real time
when each host audio block waited for the next firmware callback, and about
1.33x when the bench only counted callbacks from the slice runner.

## Browser core

`emu/web/kf_machine.js` is a unicorn.js port of the same machine. It is not
yet a usable browser emulator: unicorn.js traps or stalls on stock firmware,
and the instruction-step workaround is far below real time. `/try` still
uses the JavaScript stand-in until that core boots and runs in real time.
