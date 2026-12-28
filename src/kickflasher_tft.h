#pragma once
#ifndef KICKFLASHER_TFT_H
#define KICKFLASHER_TFT_H

#include <cstddef>
#include <cstdint>
#include "daisy_seed.h"
#include "kickflasher_pins.h"

namespace kickflasher
{
/** RGB565 color. Stored in the framebuffer in CPU byte order. */
using Color565 = uint16_t;

inline constexpr Color565 Rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return static_cast<Color565>(((r & 0xF8) << 8) | ((g & 0xFC) << 3)
                                 | (b >> 3));
}

/** ST7789 240x320 IPS panel, driven in 320x240 landscape.

    libDaisy ships SSD130x / SSD1351 drivers and no ST7789 driver, so this
    class is part of the Kickflasher SDK. Drawing happens in a 16-bit
    framebuffer in SDRAM and shows after Update() or UpdateRect(), so a frame
    can be cleared and redrawn without flicker. Call those from the main loop,
    never from the audio callback.
*/
class Tft
{
  public:
    Tft() {}

    void Init();

    uint16_t Width() const { return kTftWidth; }
    uint16_t Height() const { return kTftHeight; }

    void SetBacklight(bool on);
    void Fill(Color565 color);
    void DrawPixel(int x, int y, Color565 color);
    void DrawLine(int x1, int y1, int x2, int y2, Color565 color);
    void DrawRect(int x, int y, int w, int h, Color565 color, bool fill = false);
    void WriteChar(int x, int y, char ch, FontDef font, Color565 fg, Color565 bg);
    void WriteString(int      x,
                     int      y,
                     const char* str,
                     FontDef     font,
                     Color565    fg,
                     Color565    bg);

    /** Show the framebuffer. Only the parts that changed go over SPI: a whole
        frame takes about 100 ms. */
    void Update();

    /** Send one rectangle, changed or not. Clipped to the panel. */
    void UpdateRect(int x, int y, int w, int h);

    Color565* Framebuffer() { return framebuffer_; }

  private:
    void Reset();
    void Send(int x, int y, int w, int h);
    void SendCommand(uint8_t cmd);
    void SendData(const uint8_t* data, size_t size);
    void SendData8(uint8_t data);
    void SetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);

    daisy::SpiHandle spi_;
    daisy::GPIO      cs_;
    daisy::GPIO      dc_;
    daisy::GPIO      rst_;
    daisy::GPIO      bl_;
    Color565*        framebuffer_; // drawn into
    Color565*        shown_;       // what the panel has
};

} // namespace kickflasher

#endif
