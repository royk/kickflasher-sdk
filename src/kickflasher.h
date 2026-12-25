#pragma once
#ifndef KICKFLASHER_H
#define KICKFLASHER_H

#include "daisy_seed.h"
#include "kickflasher_pins.h"
#include "kickflasher_rings.h"
#include "kickflasher_tft.h"

namespace kickflasher
{
/** Board support for the Kickflasher pedal.

    Modeled on daisy::DaisyPod: construct one global instance, call Init(),
    then StartAdc() / StartAudio() and poll controls from the main loop.

    Public members match the Pod style so firmware can read `hw.knob1.Value()`
    or walk the `knobs[]` / `buttons[]` arrays.
*/
class Kickflasher
{
  public:
    enum Knob
    {
        KNOB_1,
        KNOB_2,
        KNOB_3,
        KNOB_4,
        KNOB_LAST,
    };

    enum Button
    {
        BUTTON_1,
        BUTTON_2,
        BUTTON_3,
        BUTTON_4,
        BUTTON_LAST,
    };

    enum Footswitch
    {
        FOOTSWITCH_1,
        FOOTSWITCH_2,
        FOOTSWITCH_LAST,
    };

    enum Ring
    {
        RING_LEFT,
        RING_RIGHT,
        RING_LAST,
    };

    Kickflasher() {}
    ~Kickflasher() {}

    /** Initialize Seed hardware, controls, display, rings, and USB MIDI. */
    void Init(bool boost = false);

    void DelayMs(size_t del);

    void StartAudio(daisy::AudioHandle::InterleavingAudioCallback cb);
    void StartAudio(daisy::AudioHandle::AudioCallback cb);
    void ChangeAudioCallback(daisy::AudioHandle::InterleavingAudioCallback cb);
    void ChangeAudioCallback(daisy::AudioHandle::AudioCallback cb);
    void StopAudio();

    void  SetAudioSampleRate(daisy::SaiHandle::Config::SampleRate samplerate);
    float AudioSampleRate();
    void  SetAudioBlockSize(size_t blocksize);
    size_t AudioBlockSize();
    float AudioCallbackRate();

    void StartAdc();
    void StopAdc();

    void ProcessAnalogControls();
    void ProcessDigitalControls();
    void ProcessAllControls()
    {
        ProcessAnalogControls();
        ProcessDigitalControls();
    }

    float GetKnobValue(Knob k);

    void ClearLeds();
    void UpdateLeds();
    void SetRingLed(Ring ring, int pixel, uint8_t r, uint8_t g, uint8_t b);
    void SetRing(Ring ring, uint8_t r, uint8_t g, uint8_t b);

    daisy::DaisySeed      seed;
    daisy::AnalogControl  knob1, knob2, knob3, knob4;
    daisy::AnalogControl* knobs[KNOB_LAST];
    daisy::Switch         button1, button2, button3, button4;
    daisy::Switch*        buttons[BUTTON_LAST];
    daisy::Switch         footswitch1, footswitch2;
    daisy::Switch*        footswitches[FOOTSWITCH_LAST];
    Tft                   display;
    Rings                 rings;
    daisy::MidiUsbHandler midi;

  private:
    void SetHidUpdateRates();
    void InitButtons();
    void InitFootswitches();
    void InitKnobs();
    void InitDisplay();
    void InitRings();
    void InitMidi();
};

} // namespace kickflasher

#endif
