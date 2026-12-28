#pragma once
#ifndef KICKFLASHER_PINS_H
#define KICKFLASHER_PINS_H

#include "daisy_seed.h"

namespace kickflasher
{
/** Proposed Daisy Seed pin map for Kickflasher.

    These assignments are educated guesses based on Seed capabilities and the
    published Kickflasher hardware list. They are the SDK contract until a
    schematic freezes the real wiring. Change this header, not application
    code, if the board lands on different pins.

    Reserved on purpose:
    - D21        leftover ADC (A6)
    - D22 / D23  DAC
    - D24–D28    SAI2
    - D29 / D30  USB HS
*/

// Four panel pots, first four Seed ADC channels.
constexpr daisy::Pin pin_knob_1 = daisy::seed::D15; // A0
constexpr daisy::Pin pin_knob_2 = daisy::seed::D16; // A1
constexpr daisy::Pin pin_knob_3 = daisy::seed::D17; // A2
constexpr daisy::Pin pin_knob_4 = daisy::seed::D18; // A3

// IN 3 sidechain. Seed codec is stereo, so this jack is ADC A5.
constexpr daisy::Pin pin_sidechain = daisy::seed::D20; // A5
// The same pin (PC1) as an ADC3 input. Change it together with pin_sidechain.
constexpr uint32_t kSidechainAdc3Channel = ADC_CHANNEL_11;

// Four tactile buttons. D2 is skipped because SPI3_SCK drives the rings.
constexpr daisy::Pin pin_button_1 = daisy::seed::D0;
constexpr daisy::Pin pin_button_2 = daisy::seed::D1;
constexpr daisy::Pin pin_button_3 = daisy::seed::D3;
constexpr daisy::Pin pin_button_4 = daisy::seed::D4;

constexpr daisy::Pin pin_footswitch_1 = daisy::seed::D5;
constexpr daisy::Pin pin_footswitch_2 = daisy::seed::D13;

// ST7789 on SPI1, the usual Daisy display bus.
constexpr daisy::Pin pin_tft_cs   = daisy::seed::D7;  // SPI1_NSS
constexpr daisy::Pin pin_tft_sck  = daisy::seed::D8;  // SPI1_SCK
constexpr daisy::Pin pin_tft_rst  = daisy::seed::D9;  // SPI1_MISO unused
constexpr daisy::Pin pin_tft_mosi = daisy::seed::D10; // SPI1_MOSI
constexpr daisy::Pin pin_tft_dc   = daisy::seed::D14;
constexpr daisy::Pin pin_tft_bl   = daisy::seed::D19;

// WS2812 rings on SPI3 so they do not share the display bus.
constexpr daisy::Pin pin_ring_sck  = daisy::seed::D2; // SPI3_SCK
constexpr daisy::Pin pin_ring_data = daisy::seed::D6; // SPI3_MOSI

// MIDI jacks on UART4. MIDI OUT is wired but not used yet.
constexpr daisy::Pin pin_midi_rx = daisy::seed::D11; // UART4_RX
constexpr daisy::Pin pin_midi_tx = daisy::seed::D12; // UART4_TX

static constexpr int kKnobCount       = 4;
static constexpr int kButtonCount     = 4;
static constexpr int kFootswitchCount = 2;
static constexpr int kRingCount       = 2;
static constexpr int kLedsPerRing     = 12;
static constexpr int kRingLedCount    = kRingCount * kLedsPerRing;

static constexpr int kTftNativeWidth  = 240;
static constexpr int kTftNativeHeight = 320;
static constexpr int kTftWidth        = 320;
static constexpr int kTftHeight       = 240;

} // namespace kickflasher

#endif
