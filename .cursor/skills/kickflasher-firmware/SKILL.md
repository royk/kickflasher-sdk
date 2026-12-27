---
name: kickflasher-firmware
description: >-
  Create, build, and check custom Kickflasher pedal firmware from a cloned
  Kickflasher SDK. Use when the user asks for Kickflasher firmware, a Daisy
  Seed pedal effect, Kickflasher examples, or to load a Kickflasher ELF or
  BIN in the local emulator.
---

# Kickflasher custom firmware

## When to use

Use this skill after the Kickflasher SDK is cloned and the user wants custom
firmware in that clone or in another local directory. Read `README.md`,
`firmware/README.md`, `docs/pinout.md`, and `emu/README.md` in the SDK before
writing code.

## Result

A firmware directory with a Makefile and sources that:

- Include `kickflasher.h` and drive the board through `kickflasher::Kickflasher`
- Build with the SDK `sdk.mk` plus libDaisy's core Makefile
- Produce `build/<TARGET>.elf` and `build/<TARGET>.bin`
- Boot on the local emulator when the image starts audio and draws the TFT

## Layout

Treat the SDK root as `KICKFLASHER_SDK_DIR`.

| Path | Role |
| --- | --- |
| `src/kickflasher.h` | Board class and public members |
| `src/kickflasher_pins.h` | Proposed Seed pin map. Contract until a schematic replaces it |
| `src/kickflasher_tft.h` | 320x240 RGB565 TFT helpers |
| `src/kickflasher_rings.h` | Two WS2812 rings, 12 pixels each |
| `sdk.mk` | Adds the three `src/*.cpp` files and include paths |
| `firmware/` | Stock Drive + Tremolo image |
| `examples/Blink` | Rings |
| `examples/Controls` | Knobs, buttons, footswitches, TFT, rings |
| `examples/Passthrough` | Stereo audio, knob 1 as level, TFT |
| `examples/Screen` | TFT drawing |
| `examples/Midi` | USB MIDI monitor |
| `libDaisy/`, `DaisySP/` | Submodules |
| `emu/` | Local emulator |

Copy an example Makefile. Do not invent a new board API.

## Steps

### 1. Prepare the SDK

From the SDK root:

```
git submodule update --init --recursive
```

Need `arm-none-eabi-g++` and `make` on `PATH`. Then:

```
make -C libDaisy
make -C DaisySP
```

`make` at the SDK root builds the libraries, every example, and stock firmware.

### 2. Choose where the firmware lives

**Inside the SDK** (same layout as `examples/Passthrough`):

```
TARGET = MyFirmware
CPP_SOURCES = main.cpp
KICKFLASHER_SDK_DIR = ../..
include $(KICKFLASHER_SDK_DIR)/sdk.mk
SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core
include $(SYSTEM_FILES_DIR)/Makefile
```

If the directory sits directly under the SDK root, use `KICKFLASHER_SDK_DIR = ..`
like `firmware/Makefile`.

**Outside the SDK:** same Makefile, with `KICKFLASHER_SDK_DIR` set to the clone.
The SDK README does not document this path; `sdk.mk` does allow it because
`KICKFLASHER_SDK_DIR`, `LIBDAISY_DIR`, and `DAISYSP_DIR` are overridable.

Keep `include $(KICKFLASHER_SDK_DIR)/sdk.mk` before libDaisy's core Makefile.

### 3. Write firmware against the board class

Use one global `Kickflasher hw`. Documented startup from `README.md`:

1. `hw.Init()` — Seed, knobs, buttons, footswitches, TFT, rings, USB MIDI
2. `hw.StartAdc()` before reading knobs
3. `hw.StartAudio(callback)` for audio
4. Main loop: `hw.ProcessAllControls()`, then control reads
5. Draw with `hw.display`, then `hw.display.Update()`
6. Set ring colors, then `hw.UpdateLeds()`
7. `hw.midi.Listen()` when using USB MIDI

Keep `display.Update()` and `UpdateLeds()` out of the audio callback.

Public members and methods that exist on `Kickflasher`:

- Knobs: `hw.knob1` … `hw.knob4`, `hw.knobs[]`, `hw.GetKnobValue(k)`, `Value()` after `ProcessAllControls()`
- Buttons: `hw.button1` … `hw.button4`, `hw.buttons[]`
- Footswitches: `hw.footswitch1`, `hw.footswitch2`, `hw.footswitches[]`
- Switch reads used in examples and stock firmware: `Pressed()`, `RisingEdge()`. libDaisy `Switch` also has `FallingEdge()` and `TimeHeldMs()`
- Display: `hw.display.Width()`, `Height()`, `Fill`, `DrawPixel`, `DrawLine`, `DrawRect`, `WriteChar`, `WriteString`, `Update`, `SetBacklight`, `Framebuffer`
- Color: `Rgb565(r, g, b)`
- Fonts used by the examples: `Font_7x10`, `Font_11x18`, `Font_6x8`
- Rings: `hw.ClearLeds()`, `hw.SetRing(ring, r, g, b)`, `hw.SetRingLed(ring, pixel, r, g, b)`, `hw.UpdateLeds()`
- Ring ids: `Kickflasher::RING_LEFT`, `Kickflasher::RING_RIGHT`
- Audio: `StartAudio`, `ChangeAudioCallback`, `StopAudio`, `SetAudioSampleRate`, `AudioSampleRate`, `SetAudioBlockSize`, `AudioBlockSize`, `AudioCallbackRate`
- Other: `hw.DelayMs`, `hw.seed`, `hw.midi`

`Init()` sets the audio block size to 48. Stereo callbacks match the README
and `examples/Passthrough`.

USB MIDI in `examples/Midi`: `hw.midi.Listen()`, `HasEvents()`, `PopEvent()`,
`msg.type == NoteOn` / `NoteOff`, `msg.AsNoteOn()`.

DaisySP is available after `DaisySP` is built. Stock firmware includes
`daisysp.h`. Use DaisySP types from that library; do not invent Kickflasher
DSP helpers.

Pin numbers live in `src/kickflasher_pins.h` and `docs/pinout.md`. Application
code should use the board class, not raw pins. The map is a proposed guess.

The README first-firmware sketch starts audio and reads knob 1, but it does
not draw. Native emulator boot needs a non-zero framebuffer, so start from
`examples/Passthrough` when the image must pass `kf_emu_native`.

### 4. Build

Default link is internal flash (128 KB on the STM32H750):

```
make -C path/to/firmware
```

Outputs: `path/to/firmware/build/<TARGET>.elf` and `.bin`.

README flash commands, only when a Daisy is attached:

```
make -C path/to/firmware program-dfu
```

Larger images, from the SDK README:

```
make -C path/to/firmware APP_TYPE=BOOT_QSPI
make -C path/to/firmware program-dfu APP_TYPE=BOOT_QSPI
```

For emulator checks, build the default internal-flash image. The emulator
`.bin` loader copies at most 128 KB to `0x08000000`.

### 5. Check in the local emulator

Set up once from the SDK root, as in `emu/README.md`:

```
python3 -m venv emu/.venv
emu/.venv/bin/pip install unicorn
make -C emu
```

Native core (ELF or internal-flash BIN):

```
emu/kf_emu_native --elf path/to/build/MyFirmware.elf --ppm /tmp/kf.ppm
emu/kf_emu_native --bin path/to/build/MyFirmware.bin --ppm /tmp/kf.ppm
```

Python oracle (32-bit ELF only):

```
emu/.venv/bin/python emu/kf_emu.py --elf path/to/build/MyFirmware.elf --ppm /tmp/kf.ppm
```

`--ppm` writes the 320x240 framebuffer. Native stdout includes `pc`,
`spi1_bytes`, `framebuffer_nonzero`, `audio_callbacks`, and `effect_index`.

Browser panel, after `emu/web/kf_emu.js` exists:

```
python3 -m http.server 8777
```

Open `http://127.0.0.1:8777/emu/web/` and drop the `.bin` or `.elf` on the
page. Rebuild the Wasm module with `emu/wasm/build_jit_panel.sh` only if
`kf_emu.js` is missing. Do not change emulator sources to make a firmware
pass.

Native `kf_boot` succeeds when audio callbacks have run and the framebuffer
has non-zero pixels. Firmware that never calls `StartAudio` fails with
`boot timed out`, even if the TFT drew. `examples/Passthrough` and stock
firmware pass. `examples/Blink`, `Screen`, `Controls`, and `Midi` do not
start audio, so native boot fails.

USB MIDI is stubbed so `Init()` can return. The emulator does not deliver
MIDI events.

`effect_index` is a fixed RAM address used by stock firmware. Ignore it for
custom images.

The native CLI cannot move knobs or press buttons. Use the browser panel
for interactive checks. Panel button labels match stock firmware
(`Prev FX`, `Next FX`, and so on); the underlying controls are still
buttons 1–4 and the two footswitches.

Compare oracle vs native with `emu/.venv/bin/python emu/compare.py --elf ...`
only as a machine check. It also compares `effect_index`.

## Checks

- Makefile includes `sdk.mk` and libDaisy `core/Makefile`
- Sources include `kickflasher.h` and use `Kickflasher` members listed above
- `make` produces `build/<TARGET>.elf` and `build/<TARGET>.bin`
- Internal-flash `.bin` is at most 128 KB
- If the firmware starts audio and draws the TFT: `emu/kf_emu_native --elf ...` exits 0, `audio_callbacks` > 0, `framebuffer_nonzero` > 0
- `--ppm` image matches the intended screen
- No edits under `src/`, `emu/`, `libDaisy/`, or `DaisySP/` unless the user asked to change the SDK itself
- No invented pins, APIs, or emulator flags

## Do not change

- `src/kickflasher_pins.h` and the TFT/ring drivers, unless the user is updating the SDK pin contract
- Anything under `emu/`
- libDaisy or DaisySP sources
- Stock `firmware/` unless the user asked to edit the stock image
- Landing pages or other repos

## Extra reading

- Board API table: `README.md`
- Stock control map: `firmware/README.md`
- Pin guesses: `docs/pinout.md`
- Emulator commands: `emu/README.md`
- Working programs: `examples/`
