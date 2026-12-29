#pragma once
#ifndef KICKFLASHER_H
#define KICKFLASHER_H

#include "daisy_seed.h"
#include "kickflasher_knob.h"
#include "kickflasher_midi.h"
#include "kickflasher_pins.h"
#include "kickflasher_rings.h"
#include "kickflasher_switches.h"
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
    enum KnobIndex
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
    /** Debounce the switches, those in the knobs included. Holding both footswitches for 1.5 s starts update
        mode, so firmware that calls this can always be replaced over USB. */
    void ProcessDigitalControls();
    void ProcessAllControls()
    {
        ProcessAnalogControls();
        ProcessDigitalControls();
    }

    /** Say so on the display and restart into the bootloader, which waits for
        new firmware over USB. Main loop only. Does not return. */
    void EnterUpdateMode();

    /** Knob::Value(), 0..1. See Knob::Delta() for a knob that works on several values. */
    float GetKnobValue(KnobIndex k);

    /** First IN 3 sample of this audio block, in [-1, 1]. */
    float GetSidechain() const;
    /** IN 3 sample at frame index in the current audio block. The jack is
        sampled at the audio rate and DC-blocked, so this is an audio signal.
        Valid inside the audio callback, after StartAdc(). */
    float GetSidechain(size_t index) const;

    void ClearLeds();
    void UpdateLeds();
    /** Set the one color of a footswitch light. UpdateLeds() shows it. */
    void SetRing(Ring ring, uint8_t r, uint8_t g, uint8_t b);

    daisy::DaisySeed      seed;
    Knob                  knob1, knob2, knob3, knob4;
    Knob*                 knobs[KNOB_LAST];
    daisy::AnalogControl  sidechain;
    PanelSwitch           button1, button2, button3, button4;
    PanelSwitch*          buttons[BUTTON_LAST];
    SwitchScanner         switches; ///< Reads the buttons and the knob switches
    daisy::Switch         footswitch1, footswitch2;
    daisy::Switch*        footswitches[FOOTSWITCH_LAST];
    Tft                   display;
    Rings                 rings;
    daisy::MidiUsbHandler midi;      ///< USB
    MidiJack              midi_jack; ///< MIDI IN jack

  private:
    void SetHidUpdateRates();
    void InitButtons();
    void InitFootswitches();
    void InitKnobs();
    void InitDisplay();
    void InitRings();
    void InitMidi();
    void CheckUpdateShortcut();
    void ServiceUpdateRequest();
    void CaptureSidechain(size_t size);
    bool StartSidechainAdc();
    void StopSidechainAdc();
    void SetSidechainRate();

    volatile bool update_requested_    = false;
    uint32_t      update_requested_at_ = 0;

    float  sidechain_buf[48];
    bool   sidechain_running_ = false;
    bool   sidechain_primed_  = false;
    size_t sidechain_read_    = 0;
    float  sidechain_last_    = 0.f;
    float  sidechain_dc_x_    = 0.f;
    float  sidechain_dc_y_    = 0.f;
    static Kickflasher* active_;
    static daisy::AudioHandle::AudioCallback user_cb_;
    static daisy::AudioHandle::InterleavingAudioCallback user_icb_;
    static void AudioHook(daisy::AudioHandle::InputBuffer in,
                          daisy::AudioHandle::OutputBuffer out,
                          size_t size);
    static void AudioHookInterleaved(daisy::AudioHandle::InterleavingInputBuffer in,
                                     daisy::AudioHandle::InterleavingOutputBuffer out,
                                     size_t size);
};

} // namespace kickflasher

#endif
