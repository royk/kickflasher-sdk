// Pass IN 3 to both outputs. Stock firmware ignores this jack.
#include <cmath>
#include <cstdio>
#include "kickflasher.h"

using namespace daisy;
using namespace kickflasher;

Kickflasher hw;

static volatile float peak = 0.f;

void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    (void)in;
    float block_peak = 0.f;
    for(size_t i = 0; i < size; i++)
    {
        float sample = hw.GetSidechain(i);
        out[0][i] = sample;
        out[1][i] = sample;
        float mag = fabsf(sample);
        if(mag > block_peak)
            block_peak = mag;
    }
    peak = block_peak;
}

int main(void)
{
    hw.Init();
    hw.StartAdc();
    hw.StartAudio(AudioCallback);

    char line[24];
    while(1)
    {
        hw.ProcessAllControls();
        hw.display.Fill(Rgb565(8, 10, 12));
        hw.display.WriteString(12, 12, "Sidechain", Font_11x18, Rgb565(232, 156, 48), Rgb565(8, 10, 12));
        hw.display.WriteString(12, 40, "IN 3 to both outs", Font_7x10, Rgb565(230, 230, 220), Rgb565(8, 10, 12));
        int hundredths = (int)(peak * 100.f + 0.5f);
        snprintf(line, sizeof(line), "peak %d.%02d", hundredths / 100, hundredths % 100);
        hw.display.WriteString(12, 64, line, Font_7x10, Rgb565(48, 196, 196), Rgb565(8, 10, 12));
        hw.display.Update();
        hw.DelayMs(16);
    }
}
