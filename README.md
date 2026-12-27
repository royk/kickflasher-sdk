# Kickflasher SDK

Open-source firmware SDK for the Kickflasher pedal. It sits on
[libDaisy](https://github.com/daisyaudio/libDaisy) and
[DaisySP](https://github.com/daisyaudio/DaisySP) the same way Daisy Pod
firmware sits on `DaisyPod`: one board class, public controls, and a handful
of helpers.

The pin map is an educated guess from the published hardware list and Daisy
Seed capabilities. Treat `src/kickflasher_pins.h` as the contract until a
schematic freezes the wiring. Details live in [docs/pinout.md](docs/pinout.md).

## Hardware

- Daisy Seed 3, 480 MHz, 32-bit stereo, 64 MB SDRAM
- 2 in / 2 out on the Seed codec, plus IN 3 sidechain on ADC A5
- USB-C for MIDI and flashing
- 4 knobs, 4 buttons, 2 footswitches
- 2" IPS TFT (assumed ST7789, 320x240 landscape)
- 2 RGB LED rings (assumed WS2812, 12 pixels each)

## Layout

```
src/                  Board class, pin map, TFT, rings
firmware/             Stock Drive + Tremolo firmware
examples/             Blink, Controls, Passthrough, Screen, Midi, Sidechain
libDaisy/             Submodule
DaisySP/              Submodule
docs/pinout.md        Proposed Seed pin map
```

## Get the code

```
git clone --recurse-submodules <this-repo>
cd kickflasher-sdk
```

If the clone already exists without submodules:

```
git submodule update --init --recursive
```

## Toolchain

Install an ARM bare-metal toolchain so `arm-none-eabi-g++` is on your
`PATH`, plus `make`. On macOS with Homebrew:

```
brew install --cask gcc-arm-embedded
```

Confirm the compiler, then build:

```
arm-none-eabi-g++ --version
make
```

That builds libDaisy, DaisySP, every example, and the stock firmware in
`firmware/`. A single example:

```
make -C libDaisy
make -C DaisySP
make -C examples/Passthrough
```

Flash with the Daisy bootloader:

```
make -C examples/Passthrough program-dfu
```

Firmware can also live outside this clone. Point `KICKFLASHER_SDK_DIR` at
the SDK and use the same Makefile as the examples:

```
TARGET = MyFirmware
CPP_SOURCES = main.cpp
KICKFLASHER_SDK_DIR ?= /path/to/kickflasher-sdk
include $(KICKFLASHER_SDK_DIR)/sdk.mk
SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core
include $(SYSTEM_FILES_DIR)/Makefile
```

```
make -C libDaisy
make -C DaisySP
make -C /path/to/my-firmware
```

The default link is internal flash (128 KB on the STM32H750). Larger
firmware should build for QSPI:

```
make -C examples/Passthrough APP_TYPE=BOOT_QSPI
make -C examples/Passthrough program-dfu APP_TYPE=BOOT_QSPI
```

## Stock firmware

`firmware/` is the image a clone can flash as-is. It runs two effects,
Drive and Tremolo. The four knobs edit the four parameters on the current
screen. The left two buttons change effect. The right two buttons change
parameter screen. Details are in [firmware/README.md](firmware/README.md).

```
make -C firmware
make -C firmware program-dfu
```

IN 3 is the sidechain jack. In the audio callback, read frame `i` with
`hw.GetSidechain(i)`. `examples/Sidechain` copies that sample to both outputs.

The same ELF or `.bin` can be booted on this machine without a Daisy attached.
The Python runner is the debug oracle. The native core is the fast path. The
browser page at `emu/web/` runs that core as WebAssembly. See
[emu/README.md](emu/README.md).

After an SDK or emulator change, run `emu/check.sh`. That is the standing
check for stock boot, the Drive screen, Next FX, knobs, and the 220 Hz tone.

## First firmware

```cpp
#include "kickflasher.h"

using namespace kickflasher;

Kickflasher hw;

void AudioCallback(daisy::AudioHandle::InputBuffer  in,
                   daisy::AudioHandle::OutputBuffer out,
                   size_t                           size)
{
    for(size_t i = 0; i < size; i++)
    {
        out[0][i] = in[0][i];
        out[1][i] = in[1][i];
    }
}

int main(void)
{
    hw.Init();
    hw.StartAdc();

    hw.display.Fill(Rgb565(8, 10, 12));
    hw.display.WriteString(12, 12, "Kickflasher", Font_11x18,
                           Rgb565(232, 156, 48), Rgb565(8, 10, 12));
    hw.display.Update();

    hw.StartAudio(AudioCallback);

    while(1)
    {
        hw.ProcessAllControls();
        float mix = hw.knob1.Value();
        (void)mix;
        hw.midi.Listen();
        hw.DelayMs(1);
    }
}
```

`Init()` brings up the Seed, knobs, buttons, footswitches, TFT, rings, and
USB MIDI. Call `StartAdc()` before reading knobs. Call `ProcessAllControls()`
from the main loop, about once per millisecond, so switch debounce can see
eight 1 kHz samples. A full `display.Update()` blocks that loop; push a
changed region with `hw.display.UpdateRect()`. Draw to `hw.display` and
keep `Update()`, `UpdateRect()`, and `UpdateLeds()` out of the audio
callback. Knob filters are initialized at the audio callback rate, so
`ProcessAnalogControls()` may also run from that callback.

## Board API

The class follows Daisy Pod:

| Pod | Kickflasher |
| --- | --- |
| `DaisyPod hw` | `Kickflasher hw` |
| `hw.Init()` | `hw.Init()` |
| `hw.knob1`, `hw.knob2` | `hw.knob1` … `hw.knob4` |
| `hw.button1`, `hw.button2` | `hw.button1` … `hw.button4` |
| — | `hw.footswitch1`, `hw.footswitch2` |
| `hw.ProcessAllControls()` | same |
| `hw.StartAudio()` | same |
| `hw.midi` UART | `hw.midi` USB |
| `hw.led1`, `hw.led2` | `hw.SetRing()` / `hw.SetRingLed()` |
| — | `hw.display` |

## License

MIT. See [LICENSE](LICENSE). libDaisy and DaisySP are also MIT.
