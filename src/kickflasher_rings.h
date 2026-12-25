#pragma once
#ifndef KICKFLASHER_RINGS_H
#define KICKFLASHER_RINGS_H

#include <cstdint>
#include "daisy_seed.h"
#include "kickflasher_pins.h"

namespace kickflasher
{
/** Two daisy-chained WS2812 rings, 12 LEDs each.

    Pixel order is left ring (footswitch 1) then right ring (footswitch 2).
    Color order on the wire is GRB, the WS2812 default.

    LED count and part type are guesses. If the hardware uses 8- or 16-pixel
    rings, change kLedsPerRing in kickflasher_pins.h.
*/
class Rings
{
  public:
    Rings() {}

    void Init();

    void Clear();
    void SetPixel(int index, uint8_t r, uint8_t g, uint8_t b);
    void SetRing(int ring, uint8_t r, uint8_t g, uint8_t b);
    void SetRingPixel(int ring, int pixel, uint8_t r, uint8_t g, uint8_t b);

    /** Encode and clock the current colors out on SPI3. Call from the main loop. */
    void Show();

  private:
    void Encode();

    daisy::SpiHandle spi_;
    uint8_t          rgb_[kRingLedCount][3];
};

} // namespace kickflasher

#endif
