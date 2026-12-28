# Firmware emulator

This runs the same `Kickflasher.elf` or `.bin` the Daisy would flash. It
emulates the STM32H750 Cortex-M7 and the peripherals libDaisy touches at
boot: clocks, SysTick, QSPI, SDRAM, SAI DMA audio, ADC knobs, GPIO, and the
SPI display and LED rings. USB MIDI is stubbed so `Init()` can return.

No Daisy or ST-Link is required.

Images for internal flash, `BOOT_SRAM`, and `BOOT_QSPI` all load, as `.elf` or
`.bin`. The start address in the image tells them apart. The emulator starts a
bootloaded image the way the Daisy bootloader would, without running the
bootloader itself.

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

A successful run boots the firmware until `hw.Init()` has talked to the
TFT and rings, or until audio callbacks and a drawn framebuffer appear.
Stock firmware still draws the Drive screen. `--ppm` writes that
framebuffer as a 320x240 image.

## Standing checks

After an SDK or emulator change, run:

```
emu/check.sh
```

It starts with random instructions, a second or two for about 100 instruction
forms:

- `kf_insn_check` runs them on the interpreter (`kf_cpu.c`, `kf_vfp.c`) and on
  Unicorn.
- `kf_jit.js --insn-check` runs them on the Wasm JIT and on the interpreter.

A failure prints the instruction and every register that differs. The cases
depend only on the seed, so they repeat. For a longer search after a change to
the interpreter or the JIT, give more cases per form and another seed:

```
emu/kf_insn_check 40000 7
node emu/web/kf_jit.js --insn-check 1500 7
```

New instruction support needs a line in `kf_insn_cases.h`.

The script then rebuilds the native core, boots stock firmware, and checks the
settled Drive screen hash `502c4a4f`, a 220 Hz tone, Next FX to Tremolo, a
knob sweep, the Ducker with a key on IN 3, and the update shortcut. It does the
same with the `.bin`, and boots the Wasm JIT runner when Node is present.

Each Wasm build script stores a fingerprint of its sources in `emu/web/`. When
the sources have changed since, the check rebuilds the module, or fails if
Emscripten is not installed. `kf_jit.js`, `kf_jit.wasm`, and `kf_jit.sources`
are committed together.

## Native core

`emu/kf_emu.c` is the same machine behind a small C ABI in `emu/kf_emu.h`:
load an ELF or `.bin`, set knobs, buttons, and footswitches, feed a stereo
block, run until the next audio callback, and read the 320x240 framebuffer
and LED state.

```
make -C emu
emu/kf_emu_native --elf firmware/build/Kickflasher.elf --ppm /tmp/kf-native.ppm --bench 500 --host-audio
emu/kf_emu_native --bin firmware/build/Kickflasher.bin --bench 200
emu/kf_emu_native --elf firmware/build/Kickflasher.elf --tone 220 --wav-out /tmp/kf.wav --knob 1 0.5 --button 2
emu/.venv/bin/python emu/compare.py
```

`compare.py` boots the same image on the Python oracle and the native core
and checks audio callback count, framebuffer occupancy, `effect_index`, and
SPI1 byte count.

`--knob n value`, `--button n`, and `--footswitch n` use 1-based indices
and are applied before boot. `--tone hz`, `--wav-in file`, and
`--wav-out file` feed host audio. `--sidechain hz` feeds IN 3.
`--wav-in` accepts 16-bit PCM WAV.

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
be dropped on the page. The page uses a CSS pedal mock, latches a
footswitch click, and holds a switch long enough for firmware debounce.
IN 1 and IN 2 stay silent until Start audio, then feed the selected source
(220 Hz tone, silence, a WAV file, or an audio interface) to the stereo codec.
IN 3 is a separate sidechain source with its own Start control. Start IN 3
feeds those samples into the firmware. Custom firmware reads them with
`hw.GetSidechain(i)` in the audio callback. Jacks at the top of the pedal
light only while that input is receiving audio. Stock firmware still reads
IN 1 and IN 2. After a drop, set firmware, knob, button, and footswitch labels,
then copy a share link. The link stores those labels, and the dropped firmware bytes
when the image is not stock, so the `.bin` / `.elf` format stays unchanged.
On stock firmware, Button 2 switches Drive to Tremolo, and moving a knob
updates the parameter on the screen.

Node measurement of the JIT, settled on the Drive screen:

```
emu/wasm/build_jit.sh
node emu/web/kf_jit.js firmware/build/Kickflasher.elf
```

On this machine that run kept framebuffer hash `502c4a4f`, `audio=1029`,
`fb=76800`, `effect=0`, and `spi1=307283`. Boot took about 1.1 s and one
UI frame about 31 ms. The Wasm interpreter took about 7.4 s to boot and
258 ms for the same frame.

### Playing through an audio interface

Use Chrome. Set a source to **Audio interface**, allow the microphone, and pick
the device. IN 1 / IN 2 and IN 3 each have their own device and channel.

Chrome on macOS only passes inputs 1 and 2 of an interface, however many it has:

- One interface: input 1 feeds IN 1 and IN 2, input 2 feeds IN 3. This is the
  default.
- Two interfaces: one feeds IN 1 and IN 2 in stereo, the other feeds IN 3.

Under **Output**, play through the interface too. Set it to 48 kHz, turn off its
direct monitoring, and do not use speakers near a microphone. The page shows the
delay the browser reports. **Measure delay with a cable** plays a pulse: connect
an output to the input that feeds IN 1, and turn the output down first. Raise the
safety buffer if there are dropouts.

WAV files on IN 1 / IN 2 and IN 3 stay in sync. **Start all inputs together**
starts both from the beginning. The shorter one loops until the longer one ends.
