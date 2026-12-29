# Kickflasher pin map

This map is a **proposed** Daisy Seed assignment. The published hardware list
says what the pedal has; it does not yet freeze which Seed pin each part uses.
The SDK treats this file and `src/kickflasher_pins.h` as the contract until a
schematic replaces the guesses.

## Hardware the map has to cover

- Daisy Seed 3 (STM32H750, USB-C, 64 MB SDRAM)
- 4 endless knobs (rotary encoders) that can be pressed
- 4 tactile buttons
- 2 momentary footswitches
- 2 RGB LED rings, one color at a time per ring
- 2" IPS TFT, assumed ST7789 240x320, used as 320x240 landscape
- USB MIDI on the Seed USB-C port
- MIDI IN and MIDI OUT jacks
- Stereo audio on the Seed codec (no extra pins)
- IN 3 sidechain on leftover ADC A5

## Assignments

| Function | Seed pin | Why this pin |
| --- | --- | --- |
| Knob 1 A / B | D15 / D16 | GPIO, internal pull-up |
| Knob 2 A / B | D21 / D22 | GPIO |
| Knob 3 A / B | D23 / D2 | GPIO. Uses up the DAC pins, with D22 |
| Knob 4 A / B | D26 / D27 | GPIO |
| IN 3 sidechain | D20 / A5 | Extra ADC. The Seed codec is stereo. ADC3 samples it at the audio rate, using TIM15 and DMA2 stream 7 |
| Switches: load / clock / data | D0 / D1 / D3 | GPIO, to a 74HC165 that reads the buttons and the knob switches |
| Footswitch 1 | D5 | GPIO |
| Footswitch 2 | D13 | GPIO |
| TFT CS | D7 | SPI1 NSS |
| TFT SCK | D8 | SPI1 SCK |
| TFT RST | D9 | SPI1 MISO is unused by the panel |
| TFT MOSI | D10 | SPI1 MOSI |
| TFT DC | D14 | Command / data |
| TFT backlight | D6 | GPIO, high = on |
| Left ring R / G / B | D19 / D18 / D17 | PWM, TIM3 channels 1, 2 and 4 |
| Right ring R / G / B | D25 / D24 / D28 | PWM, TIM5 channels 1, 2 and 3 |
| MIDI IN / OUT | D11 / D12 | UART4 RX / TX. MIDI IN needs an optocoupler. MIDI OUT is not used yet |
| GPIO | D4 | Left free |
| USB HS | D29 / D30 | Left free |

## Display

- Controller guess: ST7789
- Native glass: 240x320
- Firmware orientation: 320x240 landscape (`MADCTL = 0x60`)
- Color: RGB565
- Framebuffer: 320 * 240 * 2 = 153600 bytes in SDRAM
- libDaisy has no ST7789 driver, so the SDK ships `kickflasher_tft`

If the real panel is 240x240, or needs a different MADCTL / inversion bit,
change `kickflasher_tft.cpp` and `kTftWidth` / `kTftHeight`.

## LED rings

- One RGB color per footswitch: left (footswitch 1) and right (footswitch 2)
- Common anode on +9V. Each color goes through a resistor to an N-channel
  MOSFET such as a 2N7002, and the Seed pin drives its gate: high = on
- 48 kHz PWM, above hearing and equal to the default IN 3 sample rate
- A plain RGB LED next to each footswitch works with the same circuit and
  firmware, with other resistor values

## Controls electrical guess

Buttons and footswitches are assumed to short to ground when pressed, matching
Daisy Pod / Petal switches (`Switch` default: momentary, inverted, pull-up).

The knobs are assumed to be smooth encoders (no detents) with 24 pulses per
turn, or 96 counts, and a push switch: for example the Bourns PEC11R-4015F-S0024.
It is rated for 60 RPM, so try fast turns on a real one. Set `kKnobCountsPerTurn`
for others. The common pin goes to ground. Turned clockwise, A changes before B. If a knob works backwards, swap
its pins in `kickflasher_pins.h`. The pins are read every millisecond, enough
for about 10 turns per second. The internal pull-ups are weak, so add 10k to 3.3 V
at the encoder if its wires are long, and 10 nF to ground on each output of a
mechanical one.

A 74HC165 on 3.3 V reads the buttons and the knobs' push switches, so eight
switches take three pins. Buttons 1 to 4 go to inputs A to D and knobs 1 to 4 to
E to H. Each input has a 10k pull-up to 3.3 V, and its switch shorts it to ground.
SH/LD is the load pin and QH the data pin. CLK INH and SER go to ground. The
footswitches keep pins of their own, so update mode does not depend on this chip.
