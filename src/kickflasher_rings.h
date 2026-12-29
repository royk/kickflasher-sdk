#pragma once
#ifndef KICKFLASHER_RINGS_H
#define KICKFLASHER_RINGS_H

#include <cstdint>
#include "daisy_seed.h"
#include "kickflasher_pins.h"

namespace kickflasher
{
/** The light at each footswitch: one RGB color per side.

    Works the same for an LED ring and for a single RGB LED. Each color has its
    own PWM output, which switches a transistor on the LED's cathode.
    Ring 0 is at footswitch 1 (left), ring 1 at footswitch 2 (right).
    Uses TIM3 and TIM5.
*/
class Rings
{
  public:
    Rings() {}

    void Init();

    void Clear();
    void SetRing(int ring, uint8_t r, uint8_t g, uint8_t b);

    /** Put the colors set since the last call on the LEDs. */
    void Show();

  private:
    daisy::PWMHandle left_;
    daisy::PWMHandle right_;
    uint32_t         ticks_ = 0; ///< PWM period in timer ticks
    uint8_t          rgb_[kRingCount][3];
};

} // namespace kickflasher

#endif
