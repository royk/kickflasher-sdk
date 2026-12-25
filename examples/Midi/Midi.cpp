// USB MIDI monitor. Incoming notes light the left ring.
#include <cstdio>
#include "kickflasher.h"

using namespace daisy;
using namespace kickflasher;

Kickflasher hw;

int main(void)
{
    hw.Init();

    const Color565 bg    = Rgb565(8, 10, 12);
    const Color565 fg    = Rgb565(230, 230, 220);
    const Color565 amber = Rgb565(232, 156, 48);

    char line[40];
    int  last_note = -1;
    int  last_vel  = 0;

    while(1)
    {
        hw.midi.Listen();
        while(hw.midi.HasEvents())
        {
            MidiEvent msg = hw.midi.PopEvent();
            if(msg.type == NoteOn)
            {
                auto note = msg.AsNoteOn();
                last_note = note.note;
                last_vel  = note.velocity;
            }
            else if(msg.type == NoteOff)
            {
                last_vel = 0;
            }
        }

        hw.display.Fill(bg);
        hw.display.WriteString(12, 12, "USB MIDI", Font_11x18, amber, bg);
        if(last_note >= 0)
        {
            snprintf(line, sizeof(line), "note %d  vel %d", last_note, last_vel);
            hw.display.WriteString(12, 48, line, Font_7x10, fg, bg);
        }
        else
        {
            hw.display.WriteString(12, 48, "waiting for notes", Font_7x10, fg, bg);
        }
        hw.display.Update();

        hw.ClearLeds();
        if(last_vel > 0)
            hw.SetRing(Kickflasher::RING_LEFT, last_vel * 2, 40, 10);
        hw.UpdateLeds();

        hw.DelayMs(16);
    }
}
