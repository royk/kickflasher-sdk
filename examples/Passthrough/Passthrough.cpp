// Stereo passthrough. Knob 1 is output level.
#include "kickflasher.h"

using namespace daisy;
using namespace kickflasher;

Kickflasher hw;

void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    float gain = hw.knob1.Value();
    for(size_t i = 0; i < size; i++)
    {
        out[0][i] = in[0][i] * gain;
        out[1][i] = in[1][i] * gain;
    }
}

int main(void)
{
    hw.Init();
    hw.knob1.SetValue(0.8f);

    hw.display.Fill(Rgb565(8, 10, 12));
    hw.display.WriteString(12, 12, "Passthrough", Font_11x18, Rgb565(232, 156, 48), Rgb565(8, 10, 12));
    hw.display.WriteString(12, 40, "Knob 1 = level", Font_7x10, Rgb565(230, 230, 220), Rgb565(8, 10, 12));
    hw.display.Update();

    hw.StartAudio(AudioCallback);

    while(1)
    {
        hw.ProcessAllControls();
        hw.DelayMs(1);
    }
}
