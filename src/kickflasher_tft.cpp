#include "kickflasher_tft.h"
#include <cstring>

using namespace daisy;

namespace kickflasher
{
namespace
{
// First what the panel shows, then the frame being drawn. The emulator expects
// the first one at the start of SDRAM.
uint16_t DSY_SDRAM_BSS tft_framebuffer[2][kTftWidth * kTftHeight];

// Update() compares and sends tiles of this size.
constexpr int kTileWidth  = 16;
constexpr int kTileHeight = 8;

constexpr uint8_t kSwReset  = 0x01;
constexpr uint8_t kSlpOut   = 0x11;
constexpr uint8_t kInvOn    = 0x21;
constexpr uint8_t kDispOn   = 0x29;
constexpr uint8_t kCaSet    = 0x2A;
constexpr uint8_t kRaSet    = 0x2B;
constexpr uint8_t kRamWr    = 0x2C;
constexpr uint8_t kMadCtl   = 0x36;
constexpr uint8_t kColMod   = 0x3A;
constexpr uint8_t kPorch    = 0xB2;
constexpr uint8_t kGateCtrl = 0xB7;
constexpr uint8_t kVcom     = 0xBB;
constexpr uint8_t kLcmCtrl  = 0xC0;
constexpr uint8_t kVdvVrhEn = 0xC2;
constexpr uint8_t kVrhSet   = 0xC3;
constexpr uint8_t kVdvSet   = 0xC4;
constexpr uint8_t kFrCtrl   = 0xC6;
constexpr uint8_t kPwrCtrl  = 0xD0;
constexpr uint8_t kPvGamma  = 0xE0;
constexpr uint8_t kNvGamma  = 0xE1;

// Landscape: MV | MX. Some panels want MY instead; flip in one place if needed.
constexpr uint8_t kMadCtlLandscape = 0x60;
} // namespace

void Tft::Init()
{
    shown_       = tft_framebuffer[0];
    framebuffer_ = tft_framebuffer[1];

    SpiHandle::Config spi_cfg;
    spi_cfg.periph               = SpiHandle::Config::Peripheral::SPI_1;
    spi_cfg.mode                 = SpiHandle::Config::Mode::MASTER;
    spi_cfg.direction            = SpiHandle::Config::Direction::TWO_LINES_TX_ONLY;
    spi_cfg.datasize             = 8;
    spi_cfg.clock_polarity       = SpiHandle::Config::ClockPolarity::LOW;
    spi_cfg.clock_phase          = SpiHandle::Config::ClockPhase::ONE_EDGE;
    spi_cfg.nss                  = SpiHandle::Config::NSS::SOFT;
    // PLL2P is 25 MHz on Daisy Seed. PS_2 is 12.5 MHz.
    spi_cfg.baud_prescaler       = SpiHandle::Config::BaudPrescaler::PS_2;
    spi_cfg.pin_config.sclk      = pin_tft_sck;
    spi_cfg.pin_config.mosi      = pin_tft_mosi;
    spi_cfg.pin_config.miso      = Pin();
    spi_cfg.pin_config.nss       = Pin();
    spi_.Init(spi_cfg);

    cs_.Init(pin_tft_cs, GPIO::Mode::OUTPUT, GPIO::Pull::NOPULL, GPIO::Speed::VERY_HIGH);
    dc_.Init(pin_tft_dc, GPIO::Mode::OUTPUT, GPIO::Pull::NOPULL, GPIO::Speed::VERY_HIGH);
    rst_.Init(pin_tft_rst, GPIO::Mode::OUTPUT, GPIO::Pull::NOPULL, GPIO::Speed::HIGH);
    bl_.Init(pin_tft_bl, GPIO::Mode::OUTPUT, GPIO::Pull::NOPULL, GPIO::Speed::LOW);

    cs_.Write(true);
    dc_.Write(true);
    SetBacklight(false);

    Reset();

    SendCommand(kSwReset);
    System::Delay(150);
    SendCommand(kSlpOut);
    System::Delay(120);

    SendCommand(kColMod);
    SendData8(0x55); // 16-bit RGB565

    SendCommand(kMadCtl);
    SendData8(kMadCtlLandscape);

    SendCommand(kPorch);
    {
        const uint8_t data[] = {0x0C, 0x0C, 0x00, 0x33, 0x33};
        SendData(data, sizeof(data));
    }
    SendCommand(kGateCtrl);
    SendData8(0x35);
    SendCommand(kVcom);
    SendData8(0x19);
    SendCommand(kLcmCtrl);
    SendData8(0x2C);
    SendCommand(kVdvVrhEn);
    SendData8(0x01);
    SendCommand(kVrhSet);
    SendData8(0x12);
    SendCommand(kVdvSet);
    SendData8(0x20);
    SendCommand(kFrCtrl);
    SendData8(0x0F);
    SendCommand(kPwrCtrl);
    {
        const uint8_t data[] = {0xA4, 0xA1};
        SendData(data, sizeof(data));
    }
    SendCommand(kPvGamma);
    {
        const uint8_t data[] = {0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F,
                                0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23};
        SendData(data, sizeof(data));
    }
    SendCommand(kNvGamma);
    {
        const uint8_t data[] = {0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F,
                                0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23};
        SendData(data, sizeof(data));
    }

    SendCommand(kInvOn);
    SendCommand(kDispOn);
    System::Delay(20);

    Fill(0x0000);
    UpdateRect(0, 0, kTftWidth, kTftHeight);
    SetBacklight(true);
}

void Tft::SetBacklight(bool on)
{
    bl_.Write(on);
}

void Tft::Fill(Color565 color)
{
    for(int i = 0; i < kTftWidth * kTftHeight; i++)
        framebuffer_[i] = color;
}

void Tft::DrawPixel(int x, int y, Color565 color)
{
    if(x < 0 || y < 0 || x >= kTftWidth || y >= kTftHeight)
        return;
    framebuffer_[y * kTftWidth + x] = color;
}

void Tft::DrawLine(int x1, int y1, int x2, int y2, Color565 color)
{
    int dx  = x2 > x1 ? x2 - x1 : x1 - x2;
    int sx  = x1 < x2 ? 1 : -1;
    int dy  = y2 > y1 ? y1 - y2 : y2 - y1;
    int sy  = y1 < y2 ? 1 : -1;
    int err = dx + dy;

    while(true)
    {
        DrawPixel(x1, y1, color);
        if(x1 == x2 && y1 == y2)
            break;
        int e2 = 2 * err;
        if(e2 >= dy)
        {
            err += dy;
            x1 += sx;
        }
        if(e2 <= dx)
        {
            err += dx;
            y1 += sy;
        }
    }
}

void Tft::DrawRect(int x, int y, int w, int h, Color565 color, bool fill)
{
    if(w <= 0 || h <= 0)
        return;

    if(fill)
    {
        for(int yy = y; yy < y + h; yy++)
        {
            for(int xx = x; xx < x + w; xx++)
                DrawPixel(xx, yy, color);
        }
        return;
    }

    DrawLine(x, y, x + w - 1, y, color);
    DrawLine(x, y + h - 1, x + w - 1, y + h - 1, color);
    DrawLine(x, y, x, y + h - 1, color);
    DrawLine(x + w - 1, y, x + w - 1, y + h - 1, color);
}

void Tft::WriteChar(int x, int y, char ch, FontDef font, Color565 fg, Color565 bg)
{
    if(ch < 32 || ch > 126)
        return;

    for(uint8_t row = 0; row < font.FontHeight; row++)
    {
        uint16_t bits = font.data[(ch - 32) * font.FontHeight + row];
        for(uint8_t col = 0; col < font.FontWidth; col++)
        {
            bool on = (bits << col) & 0x8000;
            DrawPixel(x + col, y + row, on ? fg : bg);
        }
    }
}

void Tft::WriteString(int         x,
                      int         y,
                      const char* str,
                      FontDef     font,
                      Color565    fg,
                      Color565    bg)
{
    int cursor = x;
    while(*str)
    {
        WriteChar(cursor, y, *str, font, fg, bg);
        cursor += font.FontWidth;
        str++;
    }
}

void Tft::Update()
{
    for(int y = 0; y < kTftHeight; y += kTileHeight)
    {
        int run = -1; // start of the current run of changed tiles
        for(int x = 0; x <= kTftWidth; x += kTileWidth)
        {
            bool changed = false;
            for(int row = 0; x < kTftWidth && row < kTileHeight; row++)
            {
                const int    offset = (y + row) * kTftWidth + x;
                const size_t bytes  = kTileWidth * sizeof(Color565);
                if(memcmp(&shown_[offset], &framebuffer_[offset], bytes) == 0)
                    continue;
                memcpy(&shown_[offset], &framebuffer_[offset], bytes);
                changed = true;
            }
            if(changed && run < 0)
                run = x;
            if(!changed && run >= 0)
            {
                Send(run, y, x - run, kTileHeight);
                run = -1;
            }
        }
    }
}

void Tft::UpdateRect(int x, int y, int w, int h)
{
    if(w <= 0 || h <= 0)
        return;
    if(x < 0)
    {
        w += x;
        x = 0;
    }
    if(y < 0)
    {
        h += y;
        y = 0;
    }
    if(x >= kTftWidth || y >= kTftHeight)
        return;
    if(x + w > kTftWidth)
        w = kTftWidth - x;
    if(y + h > kTftHeight)
        h = kTftHeight - y;
    if(w <= 0 || h <= 0)
        return;

    for(int row = y; row < y + h; row++)
        memcpy(&shown_[row * kTftWidth + x],
               &framebuffer_[row * kTftWidth + x],
               w * sizeof(Color565));
    Send(x, y, w, h);
}

void Tft::Send(int x, int y, int w, int h)
{
    SetWindow(static_cast<uint16_t>(x),
              static_cast<uint16_t>(y),
              static_cast<uint16_t>(x + w - 1),
              static_cast<uint16_t>(y + h - 1));
    SendCommand(kRamWr);

    uint8_t line[kTftWidth * 2];
    dc_.Write(true);
    cs_.Write(false);
    for(int row = 0; row < h; row++)
    {
        const Color565* src = &shown_[(y + row) * kTftWidth + x];
        for(int col = 0; col < w; col++)
        {
            line[col * 2]     = static_cast<uint8_t>(src[col] >> 8);
            line[col * 2 + 1] = static_cast<uint8_t>(src[col] & 0xFF);
        }
        spi_.BlockingTransmit(line, static_cast<size_t>(w * 2), 50);
    }
    cs_.Write(true);
}

void Tft::Reset()
{
    rst_.Write(true);
    System::Delay(10);
    rst_.Write(false);
    System::Delay(10);
    rst_.Write(true);
    System::Delay(120);
}

void Tft::SendCommand(uint8_t cmd)
{
    dc_.Write(false);
    cs_.Write(false);
    spi_.BlockingTransmit(&cmd, 1);
    cs_.Write(true);
}

void Tft::SendData(const uint8_t* data, size_t size)
{
    dc_.Write(true);
    cs_.Write(false);
    spi_.BlockingTransmit(const_cast<uint8_t*>(data), size, 50);
    cs_.Write(true);
}

void Tft::SendData8(uint8_t data)
{
    SendData(&data, 1);
}

void Tft::SetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t col[] = {static_cast<uint8_t>(x0 >> 8),
                     static_cast<uint8_t>(x0 & 0xFF),
                     static_cast<uint8_t>(x1 >> 8),
                     static_cast<uint8_t>(x1 & 0xFF)};
    uint8_t row[] = {static_cast<uint8_t>(y0 >> 8),
                     static_cast<uint8_t>(y0 & 0xFF),
                     static_cast<uint8_t>(y1 >> 8),
                     static_cast<uint8_t>(y1 & 0xFF)};

    SendCommand(kCaSet);
    SendData(col, sizeof(col));
    SendCommand(kRaSet);
    SendData(row, sizeof(row));
}

} // namespace kickflasher
