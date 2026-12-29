#include "kickflasher_knob.h"
#include "kickflasher_pins.h"

using namespace daisy;

namespace kickflasher
{
namespace
{
constexpr float kSlowTurns  = 2.5f; // for the whole range
constexpr float kSlowSpeed  = 0.8f; // turns per second. Above it, steps grow with the speed
constexpr float kMaxGain    = 5.f;
constexpr int   kStoppedMs  = 100;
constexpr float kGlideMs    = 10.f; // spreads the steps, so that they are not heard
constexpr float kPressSlack = 0.02f; // some five counts
constexpr float kTotalScale = 65536.f;

float Clamp01(float x)
{
    return x < 0.f ? 0.f : x > 1.f ? 1.f : x;
}

// How far into the cycle the outputs are. Clockwise counts up.
int Phase(bool a, bool b)
{
    return a ? (b ? 0 : 3) : (b ? 1 : 2);
}
} // namespace

void Knob::Init(Pin a, Pin b)
{
    a_.Init(a, GPIO::Mode::INPUT, GPIO::Pull::PULLUP);
    b_.Init(b, GPIO::Mode::INPUT, GPIO::Pull::PULLUP);
    System::DelayUs(50); // for the pull-ups
    phase_ = Phase(a_.Read(), b_.Read());
}

void Knob::Poll()
{
    if(idle_ms_ < kStoppedMs)
        idle_ms_++;
    const int phase = Phase(a_.Read(), b_.Read());
    int       moved = (phase - phase_) & 3;
    if(moved == 0)
        return;
    phase_ = phase;
    if(moved == 3)
        moved = -1;
    else if(moved == 2)
    {
        // Too fast to see one of the steps: it went on as before. Without a steady turn,
        // it was a bouncing contact, and there is no telling the direction.
        if(speed_ == 0.f)
            return;
        moved = 2 * direction_;
    }

    const int direction = moved > 0 ? 1 : -1;
    if(direction != direction_ || idle_ms_ >= kStoppedMs)
        speed_ = 0.f;
    else
    {
        const float turns = static_cast<float>(moved * direction) / kKnobCountsPerTurn;
        speed_ += (turns * 1000.f / idle_ms_ - speed_) * 0.2f;
    }
    direction_ = direction;
    idle_ms_   = 0;

    float gain = speed_ / kSlowSpeed;
    gain       = gain < 1.f ? 1.f : gain > kMaxGain ? kMaxGain : gain;
    total_     = total_
             + static_cast<uint32_t>(static_cast<int32_t>(
                 moved * gain * kTotalScale / (kSlowTurns * kKnobCountsPerTurn)));
}

void Knob::Process()
{
    const uint32_t total = total_;
    const float    moved = static_cast<float>(static_cast<int32_t>(total - taken_)) / kTotalScale;
    taken_               = total;
    if(held_ && !turned_)
    {
        held_back_ += moved;
        turned_ = held_back_ > kPressSlack || held_back_ < -kPressSlack;
    }
    else
        pending_ += moved;

    const uint32_t now     = System::GetNow();
    const float    elapsed = static_cast<float>(now - processed_at_);
    processed_at_          = now;
    const bool nearly_done = pending_ < 0.0005f && pending_ > -0.0005f;
    delta_ = nearly_done ? pending_ : pending_ * elapsed / (elapsed + kGlideMs);
    pending_ -= delta_;

    const float left_over = emulated_.total - emulated_.taken;
    const float step
        = left_over < 0.0005f && left_over > -0.0005f ? left_over : left_over * 0.1f;
    emulated_.taken = emulated_.taken + step;
    delta_ += step;
    emulated_.value = Clamp01(emulated_.value + delta_);
}

void Knob::DebouncePress(bool down)
{
    press_.Debounce(down);
    clicked_ = press_.FallingEdge() && !turned_;
    held_    = press_.Touched() || press_.Pressed();
    if(!held_)
    {
        turned_    = false;
        held_back_ = 0.f;
    }
}

void Knob::SetValue(float value)
{
    emulated_.value = Clamp01(value);
}

} // namespace kickflasher
