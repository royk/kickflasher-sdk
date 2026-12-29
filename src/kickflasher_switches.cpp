#include "kickflasher_switches.h"

using namespace daisy;

namespace kickflasher
{
namespace
{
// Over 60 ns at 480 MHz: a 74HC165 on 3.3 V needs some time for every step.
inline void Settle()
{
    __asm__ volatile(".rept 64\n\tnop\n\t.endr");
}
} // namespace

void PanelSwitch::Debounce(bool down)
{
    changed_           = false;
    const uint32_t now = System::GetNow();
    if(now == read_at_)
        return;
    read_at_  = now;
    readings_ = static_cast<uint8_t>(readings_ << 1 | (down ? 1 : 0));
    if(readings_ == (pressed_ ? 0x00 : 0xff))
    {
        pressed_ = !pressed_;
        changed_ = true;
        if(pressed_)
            pressed_at_ = now;
    }
}

float PanelSwitch::TimeHeldMs() const
{
    return pressed_ ? static_cast<float>(System::GetNow() - pressed_at_) : 0.f;
}

void SwitchScanner::Init(Pin load, Pin clock, Pin data)
{
    load_.Init(load, GPIO::Mode::OUTPUT);
    clock_.Init(clock, GPIO::Mode::OUTPUT);
    data_.Init(data, GPIO::Mode::INPUT, GPIO::Pull::PULLUP);
    load_.Write(true);
    clock_.Write(false);
}

uint8_t SwitchScanner::Read()
{
    load_.Write(false);
    Settle();
    load_.Write(true);
    Settle();
    uint8_t levels = 0;
    for(int i = 0; i < 8; i++) // the last input comes first
    {
        levels = static_cast<uint8_t>(levels << 1 | (data_.Read() ? 1 : 0));
        clock_.Write(true);
        Settle();
        clock_.Write(false);
        Settle();
    }
    return static_cast<uint8_t>(~levels);
}

} // namespace kickflasher
