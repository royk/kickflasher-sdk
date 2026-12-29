# Firmware emulator

This runs the same `Kickflasher.elf` or `.bin` the Daisy would flash. It
emulates the STM32H750 Cortex-M7 and the peripherals libDaisy touches at
boot: clocks, SysTick, QSPI, SDRAM, SAI DMA audio, ADC, encoder knobs, GPIO, and the
SPI display, LED rings and the MIDI IN jack. USB MIDI is stubbed so `Init()` can return.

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
TFT and started the ring PWM, or until audio callbacks and a drawn framebuffer appear.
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
settled Drive screen hash `a91cf62b`, a 220 Hz tone, Next FX to Tremolo, knob
turns to both ends and clicks, the Ducker with a key on IN 3, a one-bar freeze, the Freeze screen, the Delay
and Reverb individually and in series, and the update shortcut. It does the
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
emu/kf_emu_native --elf firmware/build/Kickflasher.elf --tone 220 --wav-out /tmp/kf.wav --knob 1 40 --button 2
emu/.venv/bin/python emu/compare.py
```

`compare.py` boots the same image on the Python oracle and the native core
and checks audio callback count, framebuffer occupancy, `effect_index`, and
SPI1 byte count.

`--knob n counts`, `--press-knob n`, `--button n`, and `--footswitch n` use 1-based indices.
Switches are held from before boot. Knobs turn after it: 96 counts are one turn,
and a negative number turns counterclockwise. `--tone hz`, `--wav-in file`, and
`--wav-out file` feed host audio. `--sidechain hz` feeds IN 3.
`--wav-in` accepts 16-bit PCM WAV.

On this machine, stock firmware after boot measured about 1.09x real time
when each host audio block waited for the next firmware callback, and about
1.33x when the bench only counted callbacks from the slice runner.

## Browser core

From the SDK root, `make run` builds the stock firmware and the emulator if they are
out of date, serves the page, and opens it. Ctrl-C stops it. For another port, use
`make run PORT=8778`. After changing the firmware, build it and reload the page.

By hand: the panel at `emu/web/` loads `kf_emu.js`. Build that module from the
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
IN 1 and IN 2 stay silent until you click Start IN 1 / 2, then feed the selected source
(220 Hz tone, silence, a WAV file, or an audio interface) to the stereo codec.
IN 3 is a separate sidechain source with its own Start control. Start IN 3
feeds those samples into the firmware. Custom firmware reads them with
`hw.GetSidechain(i)` in the audio callback. Jacks at the top of the pedal
light only while that input is receiving audio. Stock firmware still reads
IN 1 and IN 2. After a drop, set firmware, knob, button, and footswitch labels,
then copy a share link. To set all labels at once, paste one line anywhere on the page, or drop
it on the pedal as text:

```
Phase Trains | Drift, Length, Repeats, Level | Voices, Step, Wide, Sync | Loop, Bypass
```

Labels that are left out get their defaults. A new build of the same file keeps its labels.

The share link stores the labels, and the dropped firmware bytes
when the image is not stock, so the `.bin` / `.elf` format stays unchanged.
On stock firmware, Button 2 switches Drive to Tremolo, and moving a knob
updates the parameter on the screen.

Node measurement of the JIT, settled on the Drive screen:

```
emu/wasm/build_jit.sh
node emu/web/kf_jit.js firmware/build/Kickflasher.elf
```

On this machine that run kept framebuffer hash `a91cf62b`, `audio=1029`,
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

Stopping an input leaves the pedal running, so a frozen loop plays on. **Turn sound
off** under Output silences the pedal.

### MIDI clock

A sequencer, drum machine or DAW can drive the pedal's MIDI IN jack. In Chrome:

1. Connect its MIDI OUT to the MIDI IN of your audio interface, and make it send clock.
   For a DAW on the same Mac, turn on the IAC Driver in Audio MIDI Setup and send the
   clock there.
2. Click **List MIDI inputs** and choose the input. The page remembers it.
3. Press play on the sender. The **MIDI** jack lights up while messages arrive.

Only clock, start, stop, continue and song position are passed on. The page holds them back
as long as the browser says live sound takes to come in, so both reach the pedal together. If
the loops still sit early or late against your drums, correct that with **Shift**.

### Hothouse as a controller

A Cleveland Music Co. Hothouse with a Daisy Seed can work the knobs and
footswitches of the emulated pedal. It only sends controls: guitar and sound still go
through the page.

1. Build with `make -C examples/HothouseController`.
2. Hold BOOT and tap RESET on the Daisy, then `make -C examples/HothouseController
   program-dfu`. Never flash Kickflasher firmware to a Hothouse: it drives pins that
   the Hothouse connects to its toggles and knob 4.
3. Connect it over the Daisy's USB port and click **Connect Hothouse**, in Chrome.

Knobs 1-4 and both footswitches do what they do on the pedal, but these knobs have ends.
A value always moves the way its knob does and never jumps. After a
change of screen, the value moves faster or slower than the knob, so that both reach the
end together. Firmware built with an older SDK only gets turns, with fast ones taking
bigger steps. If a knob is already at its end, turn it back first. For a click, use the
knob on the page. The footswitches and the two LEDs follow the
rings. The buttons stay on the page. To flash it again, hold the left footswitch while
connecting power.

### WAV files

WAV files on IN 1 / IN 2 and IN 3 stay in sync. **Start all inputs together**
starts both from the beginning. The shorter one loops until the longer one ends.
