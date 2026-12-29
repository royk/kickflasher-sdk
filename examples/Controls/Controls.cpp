// Show knob, button, and footswitch state on the TFT and rings. Clicking a knob centers it.
#include <cstdio>
#include "kickflasher.h"

using namespace kickflasher;

Kickflasher hw;

static const Color565 kBg    = Rgb565(8, 10, 12);
static const Color565 kFg    = Rgb565(230, 230, 220);
static const Color565 kAmber = Rgb565(232, 156, 48);
static const Color565 kCyan  = Rgb565(48, 196, 196);

int main(void)
{
    hw.Init();
    hw.StartAdc();

    char line[40];

    while(1)
    {
        hw.ProcessAllControls();
        hw.midi.Listen();

        hw.display.Fill(kBg);
        hw.display.WriteString(12, 10, "Kickflasher controls", Font_11x18, kAmber, kBg);

        for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
        {
            if(hw.knobs[i]->Clicked())
                hw.knobs[i]->SetValue(0.5f);
            float v = hw.GetKnobValue(static_cast<Kickflasher::KnobIndex>(i));
            int   w = static_cast<int>(v * 180.0f);
            int   y = 48 + i * 28;
            snprintf(line, sizeof(line), "K%d", i + 1);
            hw.display.WriteString(12, y, line, Font_7x10, kFg, kBg);
            hw.display.DrawRect(40, y, 184, 12, kFg, false);
            hw.display.DrawRect(42, y + 2, w, 8, kCyan, true);
        }

        snprintf(line,
                 sizeof(line),
                 "BTN %d%d%d%d   KNOB %d%d%d%d   FS %d%d",
                 hw.button1.Pressed(),
                 hw.button2.Pressed(),
                 hw.button3.Pressed(),
                 hw.button4.Pressed(),
                 hw.knob1.Pressed(),
                 hw.knob2.Pressed(),
                 hw.knob3.Pressed(),
                 hw.knob4.Pressed(),
                 hw.footswitch1.Pressed(),
                 hw.footswitch2.Pressed());
        hw.display.WriteString(12, 168, line, Font_7x10, kFg, kBg);
        hw.display.Update();

        hw.ClearLeds();
        if(hw.footswitch1.Pressed())
            hw.SetRing(Kickflasher::RING_LEFT, 0, 180, 200);
        if(hw.footswitch2.Pressed())
            hw.SetRing(Kickflasher::RING_RIGHT, 220, 140, 20);
        hw.UpdateLeds();

        hw.DelayMs(16);
    }
}
