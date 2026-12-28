#include "kickflasher_midi.h"
#include "kickflasher_pins.h"
#include "stm32h7xx_hal.h"

using namespace daisy;

namespace kickflasher
{
void MidiJack::Init()
{
    parser_.Init();

    UartHandler::Config config;
    config.periph        = UartHandler::Config::Peripheral::UART_4;
    config.mode          = UartHandler::Config::Mode::TX_RX;
    config.baudrate      = 31250;
    config.pin_config.rx = pin_midi_rx;
    config.pin_config.tx = pin_midi_tx;
    if(uart_.Init(config) != UartHandler::Result::OK)
        return;

    // Keep the line idle when nothing is connected to the pin.
    GPIO_TypeDef*  port  = GPIOB;
    const uint32_t shift = pin_midi_rx.pin * 2u;
    static_assert(pin_midi_rx.port == PORTB, "change the port above as well");
    port->PUPDR = (port->PUPDR & ~(3u << shift)) | (1u << shift);

    // libDaisy turns the FIFO off. It can only be changed while the UART is off.
    UART4->CR1 &= ~USART_CR1_UE;
    UART4->CR1 |= USART_CR1_FIFOEN;
    UART4->CR3 |= USART_CR3_OVRDIS;
    UART4->CR1 |= USART_CR1_UE;
    ready_ = true;
}

void MidiJack::Poll()
{
    if(!ready_)
        return;
    // No more than the FIFO holds, so that this always ends.
    for(int i = 0; i < 16 && (UART4->ISR & USART_ISR_RXNE_RXFNE); i++)
    {
        MidiEvent event;
        if(!parser_.Parse(static_cast<uint8_t>(UART4->RDR), &event))
            continue;
        if(count_ == kMaxEvents) // nobody reads them: keep the newest
            PopEvent();
        events_[(first_ + count_) % kMaxEvents] = event;
        count_++;
    }
}

MidiEvent MidiJack::PopEvent()
{
    if(count_ == 0)
        return MidiEvent();
    const MidiEvent event = events_[first_];
    first_                = (first_ + 1) % kMaxEvents;
    count_--;
    return event;
}

} // namespace kickflasher
