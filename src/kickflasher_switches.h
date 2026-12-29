#pragma once
#ifndef KICKFLASHER_SWITCHES_H
#define KICKFLASHER_SWITCHES_H

#include "daisy_seed.h"

namespace kickflasher
{
/** A momentary switch that does not have a pin of its own. Read it like a
    daisy::Switch. */
class PanelSwitch
{
  public:
    /** Takes a new reading, at most once per millisecond. Eight equal ones count. */
    void Debounce(bool down);

    bool  Pressed() const { return pressed_; }
    bool  RisingEdge() const { return changed_ && pressed_; }
    bool  FallingEdge() const { return changed_ && !pressed_; }
    float TimeHeldMs() const;

    /** Whether the contact was closed in any of the last eight readings. */
    bool Touched() const { return readings_ != 0; }

  private:
    uint8_t  readings_   = 0;
    bool     pressed_    = false;
    bool     changed_    = false;
    uint32_t read_at_    = 0;
    uint32_t pressed_at_ = 0;
};

/** The 74HC165 shift register that reads the buttons and the switches in the knobs. */
class SwitchScanner
{
  public:
    void Init(daisy::Pin load, daisy::Pin clock, daisy::Pin data);
    /** Bits 0-3 are the buttons and bits 4-7 the knobs. 1 is pressed. */
    uint8_t Read();

  private:
    daisy::GPIO load_, clock_, data_;
};

} // namespace kickflasher

#endif
