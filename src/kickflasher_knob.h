#pragma once
#ifndef KICKFLASHER_KNOB_H
#define KICKFLASHER_KNOB_H

#include "kickflasher_switches.h"

namespace kickflasher
{
/** An endless knob: a rotary encoder with outputs A and B, which short to ground.

    It has no position, only movement. For a knob that works on several values,
    add Delta() to the one it is on, so nothing ever jumps. For a knob that always
    works on the same value, use Value().

    Slow turns move in fine steps. Fast ones cover the range in half a turn.

    It is a button, too. Pressing it always turns it a little, so while it is down,
    small movements do not count.
*/
class Knob
{
  public:
    /** When turned clockwise, A changes before B. If a knob works backwards, swap
        its pins. */
    void Init(daisy::Pin a, daisy::Pin b);

    /** Reads the pins. The board class calls this every millisecond, from the system
        tick interrupt, so no movement is lost while the screen is drawn. */
    void Poll();

    /** Takes in the movement since the last call. Call it from one place only, at any
        rate. */
    void Process();

    /** Movement in the last Process(), clockwise > 0. 1 is the range of a parameter. */
    float Delta() const { return delta_; }

    /** 0..1, moved by the knob and held at the ends. Starts in the middle. */
    float Value() const { return emulated_.value; }
    /** If the knob works on several values, set the current one after every change, and
        controllers in the browser emulator will know where it is. */
    void  SetValue(float value);

    bool  Pressed() const { return press_.Pressed(); }
    bool  RisingEdge() const { return press_.RisingEdge(); }
    bool  FallingEdge() const { return press_.FallingEdge(); }
    float TimeHeldMs() const { return press_.TimeHeldMs(); }
    /** True once, when the knob is let go without having been turned while it was down. */
    bool Clicked() const { return clicked_; }

    /** The board class calls this with every reading of the switch. */
    void DebouncePress(bool down);

    /** For the browser emulator. With a controller whose knobs have ends, such as a
        Hothouse, it moves the value itself instead of turning the encoder. */
    struct Emulated
    {
        float value; // Value()
        float total; // all movement so far. Only the emulator writes it
        float taken; // how much of it Process() has used
    };
    volatile Emulated* GetEmulated() { return &emulated_; }

  private:
    daisy::GPIO a_, b_;
    int         phase_     = 0;
    int         direction_ = 1;
    int         idle_ms_   = 0;
    float       speed_     = 0.f; // turns per second

    volatile uint32_t total_ = 0; // written by Poll() only, and wraps around
    uint32_t          taken_ = 0;
    uint32_t          processed_at_ = 0;
    float             pending_ = 0.f;
    float             delta_   = 0.f;
    volatile Emulated emulated_ = {0.5f, 0.f, 0.f};

    PanelSwitch press_;
    bool        held_      = false; // from the first contact until the last
    bool        turned_    = false; // while held
    float       held_back_ = 0.f;
    bool        clicked_   = false;
};

} // namespace kickflasher

#endif
