// Chase a pixel around both footswitch rings.
#include "kickflasher.h"

using namespace kickflasher;

Kickflasher hw;

int main(void)
{
    hw.Init();

    int  pixel = 0;
    bool on    = false;

    while(1)
    {
        hw.ClearLeds();
        hw.SetRingLed(Kickflasher::RING_LEFT, pixel, 0, 180, 200);
        hw.SetRingLed(Kickflasher::RING_RIGHT, pixel, 220, 140, 20);
        hw.UpdateLeds();

        hw.seed.SetLed(on);
        on = !on;

        pixel = (pixel + 1) % kLedsPerRing;
        hw.DelayMs(60);
    }
}
