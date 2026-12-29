// Fade both footswitch rings through the color wheel, half a turn apart.
#include "kickflasher.h"

using namespace kickflasher;

Kickflasher hw;

static void SetWheel(Kickflasher::Ring ring, int pos)
{
    pos %= 768;
    int up   = pos % 256;
    int down = 255 - up;
    if(pos < 256)
        hw.SetRing(ring, down, up, 0);
    else if(pos < 512)
        hw.SetRing(ring, 0, down, up);
    else
        hw.SetRing(ring, up, 0, down);
}

int main(void)
{
    hw.Init();

    int pos = 0;

    while(1)
    {
        SetWheel(Kickflasher::RING_LEFT, pos);
        SetWheel(Kickflasher::RING_RIGHT, pos + 384);
        hw.UpdateLeds();

        hw.seed.SetLed((pos / 64) & 1);

        pos = (pos + 4) % 768;
        hw.DelayMs(16);
    }
}
