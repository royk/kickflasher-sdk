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
- MIDI IN and MIDI OUT jacks (MIDI OUT is not used yet)
- 4 endless knobs (rotary encoders) that can be pressed, 4 buttons, 2 footswitches
- 2" IPS TFT (assumed ST7789, 320x240 landscape)
- An RGB LED ring at each footswitch, one color at a time per ring

## Layout

```
src/                  Board class, pin map, TFT, rings
firmware/             Stock firmware with six effects
examples/             Blink, Controls, Passthrough, Screen, Midi, Sidechain,
                      HothouseController (a Hothouse as a controller for the emulator)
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

## Flashing

The pedal ships with the Daisy bootloader, so new firmware needs only a USB
cable. Nothing inside the pedal has to be pressed.

```
make -C examples/Passthrough flash
```

This waits until the pedal is ready to receive. Either:

- Hold both footswitches for 1.5 s, until the screen says UPDATE MODE. This
  works in every firmware that calls `hw.ProcessAllControls()` or
  `hw.ProcessDigitalControls()`.
- Or disconnect the pedal from power and USB, and connect it again. The
  bootloader listens for about 2.5 s each time it starts, before it runs the
  firmware. This works with any firmware, also one that crashes.

`make flash` needs dfu-util 0.10 or later. New firmware replaces the old one and
leaves the bootloader in place.

### Memory

Firmware is stored in the 8 MB QSPI flash and copied to RAM to run
(`APP_TYPE=BOOT_SRAM`, set by `sdk.mk`). It may be 480 KB. Variables and the
stack share 128 KB of DTCM RAM, so put large buffers in SDRAM with
`DSY_SDRAM_BSS`. DMA cannot reach DTCM: DMA buffers need
`DMA_BUFFER_MEM_SECTION`.

Larger firmware can run from the QSPI flash itself, up to 7.9 MB but slower. Use
the same type for both commands:

```
make -C examples/Passthrough APP_TYPE=BOOT_QSPI
make -C examples/Passthrough flash APP_TYPE=BOOT_QSPI
```

### Installing the bootloader

Needed once per pedal, before it ships. Hold BOOT and tap RESET on the Daisy,
then:

```
make -C firmware program-boot
make -C firmware flash
```

`APP_TYPE=BOOT_NONE` builds for a board without the bootloader, up to 128 KB.
Flashing such an image with the BOOT button replaces the bootloader.

## Stock firmware

`firmware/` is the image a clone can flash as-is. It runs six
effects: Drive, Tremolo, Delay, Reverb, Ducker, a compressor keyed from IN 3, and Freeze, an overdub
loop that can freeze the last bars you played. An options screen sets whether they
run in series or one at a time. The four knobs edit the four parameters on the current
screen. The left two buttons change effect. The right two buttons change
parameter screen. Details are in [firmware/README.md](firmware/README.md).

```
make -C firmware
make -C firmware flash
```

IN 3 is the sidechain jack. In the audio callback, read frame `i` with
`hw.GetSidechain(i)`. The jack is sampled at the audio rate once `StartAdc()`
has run, and DC is removed. `examples/Sidechain` copies that sample to both outputs.

The same ELF or `.bin` can be booted on this machine without a Daisy attached.
`make run` builds the stock firmware and opens it in the browser emulator.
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
USB MIDI. Call `StartAdc()` before reading IN 3. Call `ProcessAllControls()`
from the main loop, about once per millisecond, so switch debounce can see
eight 1 kHz samples. `display.Update()` sends only what changed, but a whole new
screen still blocks that loop for about 100 ms. For quick buttons, call
`ProcessAllControls()` from the audio callback instead, as the stock firmware does. Draw to `hw.display` and
keep `Update()`, `UpdateRect()`, and `UpdateLeds()` out of the audio
callback.

The MIDI IN jack is read just before every audio callback, so read its events there:

```
static void AudioCallback(AudioHandle::InputBuffer in, AudioHandle::OutputBuffer out, size_t size)
{
    while(hw.midi_jack.HasEvents())
    {
        MidiEvent event = hw.midi_jack.PopEvent();
        if(event.type == SystemRealTime && event.srt_type == TimingClock)
            tick(); // 24 per beat
    }
    ...
}
```

## Board API

The knobs are rotary encoders without end stops. `hw.knob1.Value()` is a value from 0 to 1
that the knob moves, and `SetValue()` sets where it starts. If one knob works on several
values, add `hw.knob1.Delta()` to the current one instead, and give the result to `SetValue()`. A knob is a button, too:
`Clicked()` is true once when it is let go without having been turned, and `Pressed()`,
`RisingEdge()`, `FallingEdge()` and `TimeHeldMs()` work as on the buttons. The board class reads the knobs
in `HAL_SYSTICK_Callback()`, so firmware cannot define that function itself.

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
| `hw.midi` UART | `hw.midi_jack` (MIDI IN), `hw.midi` (USB) |
| `hw.led1`, `hw.led2` | `hw.SetRing()` |
| — | `hw.display` |

## License

MIT. See [LICENSE](LICENSE). libDaisy and DaisySP are also MIT.
