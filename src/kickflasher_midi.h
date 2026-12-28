#pragma once
#ifndef KICKFLASHER_MIDI_H
#define KICKFLASHER_MIDI_H

#include "daisy_seed.h"

namespace kickflasher
{
/** MIDI IN jack, on UART4.

    The bytes are collected once per audio block, just before the audio callback,
    so events are at most a block late and never interrupt it. The UART holds 16
    bytes, and MIDI brings about 3 per millisecond. */
class MidiJack
{
  public:
    void Init();

    /** Collect what has arrived. The board class calls this before every audio
        callback. */
    void Poll();

    /** Events, oldest first. Read them inside the audio callback. */
    bool             HasEvents() const { return count_ > 0; }
    daisy::MidiEvent PopEvent();

  private:
    static constexpr size_t kMaxEvents = 32;

    daisy::UartHandler uart_;
    daisy::MidiParser  parser_;
    daisy::MidiEvent   events_[kMaxEvents];
    size_t             first_ = 0;
    size_t             count_ = 0;
    bool               ready_ = false;
};

} // namespace kickflasher

#endif
