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
    - D4         GPIO
    - D29 / D30  USB HS
*/

// Four endless knobs: rotary encoders, two GPIO each. If one works backwards,
// swap its pins.
constexpr daisy::Pin pin_knob_1a = daisy::seed::D15;
constexpr daisy::Pin pin_knob_1b = daisy::seed::D16;
constexpr daisy::Pin pin_knob_2a = daisy::seed::D21;
constexpr daisy::Pin pin_knob_2b = daisy::seed::D22;
constexpr daisy::Pin pin_knob_3a = daisy::seed::D23;
constexpr daisy::Pin pin_knob_3b = daisy::seed::D2;
constexpr daisy::Pin pin_knob_4a = daisy::seed::D26;
constexpr daisy::Pin pin_knob_4b = daisy::seed::D27;
// Four per pulse: 96 for a 24 PPR encoder.
constexpr int kKnobCountsPerTurn = 96;

// IN 3 sidechain. Seed codec is stereo, so this jack is ADC A5.
constexpr daisy::Pin pin_sidechain = daisy::seed::D20; // A5
// The same pin (PC1) as an ADC3 input. Change it together with pin_sidechain.
constexpr uint32_t kSidechainAdc3Channel = ADC_CHANNEL_11;

// A 74HC165 reads the four buttons (inputs A to D) and the switches in the four
// knobs (E to H).
constexpr daisy::Pin pin_switches_load  = daisy::seed::D0; // SH/LD
constexpr daisy::Pin pin_switches_clock = daisy::seed::D1; // CLK
constexpr daisy::Pin pin_switches_data  = daisy::seed::D3; // QH

constexpr daisy::Pin pin_footswitch_1 = daisy::seed::D5;
constexpr daisy::Pin pin_footswitch_2 = daisy::seed::D13;

// ST7789 on SPI1, the usual Daisy display bus.
constexpr daisy::Pin pin_tft_cs   = daisy::seed::D7;  // SPI1_NSS
constexpr daisy::Pin pin_tft_sck  = daisy::seed::D8;  // SPI1_SCK
constexpr daisy::Pin pin_tft_rst  = daisy::seed::D9;  // SPI1_MISO unused
constexpr daisy::Pin pin_tft_mosi = daisy::seed::D10; // SPI1_MOSI
constexpr daisy::Pin pin_tft_dc   = daisy::seed::D14;
constexpr daisy::Pin pin_tft_bl   = daisy::seed::D6;

// One RGB color per footswitch. Each pin is a PWM output and switches a
// transistor, high = on. The timer channels are fixed: see Rings::Init().
constexpr daisy::Pin pin_ring_left_r  = daisy::seed::D19; // TIM3_CH1
constexpr daisy::Pin pin_ring_left_g  = daisy::seed::D18; // TIM3_CH2
constexpr daisy::Pin pin_ring_left_b  = daisy::seed::D17; // TIM3_CH4
constexpr daisy::Pin pin_ring_right_r = daisy::seed::D25; // TIM5_CH1
constexpr daisy::Pin pin_ring_right_g = daisy::seed::D24; // TIM5_CH2
constexpr daisy::Pin pin_ring_right_b = daisy::seed::D28; // TIM5_CH3

// MIDI jacks on UART4. MIDI OUT is wired but not used yet.
constexpr daisy::Pin pin_midi_rx = daisy::seed::D11; // UART4_RX
constexpr daisy::Pin pin_midi_tx = daisy::seed::D12; // UART4_TX

static constexpr int kKnobCount       = 4;
static constexpr int kButtonCount     = 4;
static constexpr int kFootswitchCount = 2;
static constexpr int kRingCount       = 2;

static constexpr int kTftNativeWidth  = 240;
static constexpr int kTftNativeHeight = 320;
static constexpr int kTftWidth        = 320;
static constexpr int kTftHeight       = 240;

} // namespace kickflasher

#endif
