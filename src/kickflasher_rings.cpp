#include "kickflasher_rings.h"

#include <cstring>
#include "sys/dma.h"

using namespace daisy;

namespace kickflasher
{
namespace
{
// 4 SPI bits per WS2812 bit, plus a reset tail of zeros.
constexpr int kBytesPerLed   = 12; // 24 bits * 4 SPI bits / 8
constexpr int kResetBytes    = 32;
constexpr int kEncodedBytes  = kRingLedCount * kBytesPerLed + kResetBytes;

uint8_t DMA_BUFFER_MEM_SECTION ring_encoded[kEncodedBytes];

void EncodeByte(uint8_t value, uint8_t* out)
{
    for(int i = 0; i < 8; i++)
    {
        bool     one    = value & (0x80 >> i);
        uint8_t  nibble = one ? 0xC : 0x8; // 1100 or 1000
        int      shift  = (i & 1) ? 0 : 4;
        if((i & 1) == 0)
            out[i / 2] = 0;
        out[i / 2] |= static_cast<uint8_t>(nibble << shift);
    }
}
} // namespace

void Rings::Init()
{
    SpiHandle::Config spi_cfg;
    spi_cfg.periph         = SpiHandle::Config::Peripheral::SPI_3;
    spi_cfg.mode           = SpiHandle::Config::Mode::MASTER;
    spi_cfg.direction      = SpiHandle::Config::Direction::TWO_LINES_TX_ONLY;
    spi_cfg.datasize       = 8;
    spi_cfg.clock_polarity = SpiHandle::Config::ClockPolarity::LOW;
    spi_cfg.clock_phase    = SpiHandle::Config::ClockPhase::ONE_EDGE;
    spi_cfg.nss            = SpiHandle::Config::NSS::SOFT;
    // PLL2P is 25 MHz. PS_8 is 3.125 MHz: four SPI bits make one 1.25 us WS2812 bit.
    spi_cfg.baud_prescaler  = SpiHandle::Config::BaudPrescaler::PS_8;
    spi_cfg.pin_config.sclk = pin_ring_sck;
    spi_cfg.pin_config.mosi = pin_ring_data;
    spi_cfg.pin_config.miso = Pin();
    spi_cfg.pin_config.nss  = Pin();
    spi_.Init(spi_cfg);

    Clear();
    Show();
}

void Rings::Clear()
{
    memset(rgb_, 0, sizeof(rgb_));
}

void Rings::SetPixel(int index, uint8_t r, uint8_t g, uint8_t b)
{
    if(index < 0 || index >= kRingLedCount)
        return;
    rgb_[index][0] = r;
    rgb_[index][1] = g;
    rgb_[index][2] = b;
}

void Rings::SetRing(int ring, uint8_t r, uint8_t g, uint8_t b)
{
    if(ring < 0 || ring >= kRingCount)
        return;
    for(int i = 0; i < kLedsPerRing; i++)
        SetPixel(ring * kLedsPerRing + i, r, g, b);
}

void Rings::SetRingPixel(int ring, int pixel, uint8_t r, uint8_t g, uint8_t b)
{
    if(ring < 0 || ring >= kRingCount)
        return;
    if(pixel < 0 || pixel >= kLedsPerRing)
        return;
    SetPixel(ring * kLedsPerRing + pixel, r, g, b);
}

void Rings::Encode()
{
    uint8_t* out = ring_encoded;
    for(int i = 0; i < kRingLedCount; i++)
    {
        EncodeByte(rgb_[i][1], out); // G
        out += 4;
        EncodeByte(rgb_[i][0], out); // R
        out += 4;
        EncodeByte(rgb_[i][2], out); // B
        out += 4;
    }
    memset(out, 0, kResetBytes);
}

void Rings::Show()
{
    Encode();
    dsy_dma_clear_cache_for_buffer(ring_encoded, kEncodedBytes);
    spi_.BlockingTransmit(ring_encoded, kEncodedBytes, 20);
}

} // namespace kickflasher
