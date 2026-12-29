#include "kickflasher_rings.h"

#include <cstring>

using namespace daisy;

namespace kickflasher
{
namespace
{
// Above hearing. It is also the rate at which IN 3 is sampled, so PWM noise that
// reaches that input lands near DC, which the sidechain filter removes.
constexpr uint32_t kPwmHz = 48000;
} // namespace

void Rings::Init()
{
    // libDaisy runs APB1 at half the bus clock, and its timers at twice APB1.
    ticks_ = System::GetPClk1Freq() * 2 / kPwmHz;

    left_.Init({PWMHandle::Config::Peripheral::TIM_3, 0, ticks_ - 1});
    left_.Channel1().Init({pin_ring_left_r});
    left_.Channel2().Init({pin_ring_left_g});
    left_.Channel4().Init({pin_ring_left_b});

    right_.Init({PWMHandle::Config::Peripheral::TIM_5, 0, ticks_ - 1});
    right_.Channel1().Init({pin_ring_right_r});
    right_.Channel2().Init({pin_ring_right_g});
    right_.Channel3().Init({pin_ring_right_b});

    Clear();
    Show();
}

void Rings::Clear()
{
    memset(rgb_, 0, sizeof(rgb_));
}

void Rings::SetRing(int ring, uint8_t r, uint8_t g, uint8_t b)
{
    if(ring < 0 || ring >= kRingCount)
        return;
    rgb_[ring][0] = r;
    rgb_[ring][1] = g;
    rgb_[ring][2] = b;
}

void Rings::Show()
{
    // 255 gives a compare value one past the period, which is always on.
    auto duty = [this](uint8_t value) { return value * ticks_ / 255; };
    left_.Channel1().SetRaw(duty(rgb_[0][0]));
    left_.Channel2().SetRaw(duty(rgb_[0][1]));
    left_.Channel4().SetRaw(duty(rgb_[0][2]));
    right_.Channel1().SetRaw(duty(rgb_[1][0]));
    right_.Channel2().SetRaw(duty(rgb_[1][1]));
    right_.Channel3().SetRaw(duty(rgb_[1][2]));
}

} // namespace kickflasher
