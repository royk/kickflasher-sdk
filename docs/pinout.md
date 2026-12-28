# Kickflasher pin map

This map is a **proposed** Daisy Seed assignment. The published hardware list
says what the pedal has; it does not yet freeze which Seed pin each part uses.
The SDK treats this file and `src/kickflasher_pins.h` as the contract until a
schematic replaces the guesses.

## Hardware the map has to cover

- Daisy Seed 3 (STM32H750, USB-C, 64 MB SDRAM)
- 4 potentiometers
- 4 tactile buttons
- 2 momentary footswitches
- 2 RGB LED rings
- 2" IPS TFT, assumed ST7789 240x320, used as 320x240 landscape
- USB MIDI on the Seed USB-C port
- MIDI IN and MIDI OUT jacks
- Stereo audio on the Seed codec (no extra pins)
- IN 3 sidechain on leftover ADC A5

## Assignments

| Function | Seed pin | Why this pin |
| --- | --- | --- |
| Knob 1 | D15 / A0 | First ADC channel |
| Knob 2 | D16 / A1 | ADC |
| Knob 3 | D17 / A2 | ADC |
| Knob 4 | D18 / A3 | ADC |
| IN 3 sidechain | D20 / A5 | Extra ADC. The Seed codec is stereo. ADC3 samples it at the audio rate, using TIM15 and DMA2 stream 7 |
| Button 1 | D0 | GPIO, active low, internal pull-up |
| Button 2 | D1 | GPIO |
| Button 3 | D3 | GPIO. D2 is SPI3 clock for the rings |
| Button 4 | D4 | GPIO |
| Footswitch 1 | D5 | GPIO |
| Footswitch 2 | D13 | GPIO |
| TFT CS | D7 | SPI1 NSS |
| TFT SCK | D8 | SPI1 SCK |
| TFT RST | D9 | SPI1 MISO is unused by the panel |
| TFT MOSI | D10 | SPI1 MOSI |
| TFT DC | D14 | Command / data |
| TFT backlight | D19 | GPIO, high = on |
| Ring SPI SCK | D2 | SPI3 SCK. The clock is not wired to the LEDs |
| Ring data | D6 | SPI3 MOSI, WS2812 bitstream |
| MIDI IN / OUT | D11 / D12 | UART4 RX / TX. MIDI IN needs an optocoupler. MIDI OUT is not used yet |
| Extra ADC | D21 | Left free |
| DAC | D22 / D23 | Left free |
| SAI2 | D24–D28 | Left free |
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

- Guess: WS2812 (or SK6812) GRB, 12 pixels per ring, 24 pixels total
- Chain order: left ring (footswitch 1), then right ring (footswitch 2)
- Drive: SPI3 at about 3 MHz, 4 SPI bits per WS2812 bit

If the rings have 8 or 16 pixels, change `kLedsPerRing`.

## Controls electrical guess

Buttons and footswitches are assumed to short to ground when pressed, matching
Daisy Pod / Petal switches (`Switch` default: momentary, inverted, pull-up).
Pots are assumed to read 0.0 at the counter-clockwise stop and 1.0 at the
clockwise stop.
