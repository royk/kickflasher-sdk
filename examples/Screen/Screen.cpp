// Draw a simple panel UI on the 320x240 TFT.
#include "kickflasher.h"

using namespace kickflasher;

Kickflasher hw;

int main(void)
{
    hw.Init();

    const Color565 bg    = Rgb565(8, 10, 12);
    const Color565 fg    = Rgb565(230, 230, 220);
    const Color565 amber = Rgb565(232, 156, 48);
    const Color565 cyan  = Rgb565(48, 196, 196);

    hw.display.Fill(bg);
    hw.display.DrawRect(0, 0, hw.display.Width(), 28, amber, true);
    hw.display.WriteString(10, 6, "KICKFLASHER", Font_11x18, bg, amber);
    hw.display.WriteString(220, 10, "SDK", Font_7x10, bg, amber);

    hw.display.WriteString(12, 48, "2 inch IPS  320x240", Font_7x10, fg, bg);
    hw.display.WriteString(12, 66, "ST7789 landscape", Font_7x10, fg, bg);

    for(int i = 0; i < 4; i++)
    {
        int x = 16 + i * 76;
        hw.display.DrawRect(x, 110, 64, 64, cyan, false);
        hw.display.DrawLine(x + 32, 142, x + 32, 118, amber);
    }

    hw.display.DrawRect(40, 196, 48, 28, amber, false);
    hw.display.DrawRect(232, 196, 48, 28, cyan, false);
    hw.display.WriteString(12, 204, "FS1", Font_7x10, fg, bg);
    hw.display.WriteString(286, 204, "FS2", Font_7x10, fg, bg);
    hw.display.Update();

    hw.SetRing(Kickflasher::RING_LEFT, 0, 80, 90);
    hw.SetRing(Kickflasher::RING_RIGHT, 90, 50, 8);
    hw.UpdateLeds();

    while(1) {}
}
