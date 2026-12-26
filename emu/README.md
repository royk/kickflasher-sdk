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

The panel at `emu/web/` loads `kf_emu.js`. Build that module from the
Thumb interpreter and the Wasm block JIT:

```
emu/wasm/build_jit_panel.sh
python3 -m http.server 8777
```

`emu/wasm/build.sh` still builds the older Unicorn WASM core into the same
`kf_emu.js` path.

Open `http://127.0.0.1:8777/emu/web/`. The page boots stock
`firmware/build/Kickflasher.bin`, draws the firmware framebuffer, and sends
knob, button, and footswitch changes into the core. A `.bin` or `.elf` can
be dropped on the page. The firmware samples buttons once per UI frame, so
the page keeps a clicked button down until the firmware has sampled it.
Holding Next FX switches the firmware from Drive to Tremolo, and moving a
knob updates the parameter on the screen.

Node measurement of the JIT, settled on the Drive screen:

```
emu/wasm/build_jit.sh
node emu/web/kf_jit.js firmware/build/Kickflasher.elf
```

On this machine that run kept framebuffer hash `502c4a4f`, `audio=1029`,
`fb=76800`, `effect=0`, and `spi1=307283`. Boot took about 1.1 s and one
UI frame about 31 ms. The Wasm interpreter took about 7.4 s to boot and
258 ms for the same frame.
