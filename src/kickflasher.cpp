#include "kickflasher.h"

using namespace daisy;

namespace kickflasher
{
void Kickflasher::Init(bool boost)
{
    seed.Configure();
    seed.Init(boost);
    InitButtons();
    InitFootswitches();
    InitKnobs();
    InitDisplay();
    InitRings();
    InitMidi();
    SetAudioBlockSize(48);
}

void Kickflasher::DelayMs(size_t del)
{
    seed.DelayMs(del);
}

void Kickflasher::SetHidUpdateRates()
{
    for(int i = 0; i < KNOB_LAST; i++)
        knobs[i]->SetSampleRate(AudioCallbackRate());
}

void Kickflasher::StartAudio(AudioHandle::InterleavingAudioCallback cb)
{
    seed.StartAudio(cb);
}

void Kickflasher::StartAudio(AudioHandle::AudioCallback cb)
{
    seed.StartAudio(cb);
}

void Kickflasher::ChangeAudioCallback(AudioHandle::InterleavingAudioCallback cb)
{
    seed.ChangeAudioCallback(cb);
}

void Kickflasher::ChangeAudioCallback(AudioHandle::AudioCallback cb)
{
    seed.ChangeAudioCallback(cb);
}

void Kickflasher::StopAudio()
{
    seed.StopAudio();
}

void Kickflasher::SetAudioBlockSize(size_t size)
{
    seed.SetAudioBlockSize(size);
    SetHidUpdateRates();
}

size_t Kickflasher::AudioBlockSize()
{
    return seed.AudioBlockSize();
}

void Kickflasher::SetAudioSampleRate(SaiHandle::Config::SampleRate samplerate)
{
    seed.SetAudioSampleRate(samplerate);
    SetHidUpdateRates();
}

float Kickflasher::AudioSampleRate()
{
    return seed.AudioSampleRate();
}

float Kickflasher::AudioCallbackRate()
{
    return seed.AudioCallbackRate();
}

void Kickflasher::StartAdc()
{
    seed.adc.Start();
}

void Kickflasher::StopAdc()
{
    seed.adc.Stop();
}

void Kickflasher::ProcessAnalogControls()
{
    knob1.Process();
    knob2.Process();
    knob3.Process();
    knob4.Process();
}

float Kickflasher::GetKnobValue(Knob k)
{
    size_t idx = k < KNOB_LAST ? k : KNOB_1;
    return knobs[idx]->Value();
}

void Kickflasher::ProcessDigitalControls()
{
    button1.Debounce();
    button2.Debounce();
    button3.Debounce();
    button4.Debounce();
    footswitch1.Debounce();
    footswitch2.Debounce();
}

void Kickflasher::ClearLeds()
{
    rings.Clear();
}

void Kickflasher::UpdateLeds()
{
    rings.Show();
}

void Kickflasher::SetRingLed(Ring    ring,
                             int     pixel,
                             uint8_t r,
                             uint8_t g,
                             uint8_t b)
{
    rings.SetRingPixel(static_cast<int>(ring), pixel, r, g, b);
}

void Kickflasher::SetRing(Ring ring, uint8_t r, uint8_t g, uint8_t b)
{
    rings.SetRing(static_cast<int>(ring), r, g, b);
}

void Kickflasher::InitButtons()
{
    button1.Init(pin_button_1);
    button2.Init(pin_button_2);
    button3.Init(pin_button_3);
    button4.Init(pin_button_4);

    buttons[BUTTON_1] = &button1;
    buttons[BUTTON_2] = &button2;
    buttons[BUTTON_3] = &button3;
    buttons[BUTTON_4] = &button4;
}

void Kickflasher::InitFootswitches()
{
    footswitch1.Init(pin_footswitch_1);
    footswitch2.Init(pin_footswitch_2);

    footswitches[FOOTSWITCH_1] = &footswitch1;
    footswitches[FOOTSWITCH_2] = &footswitch2;
}

void Kickflasher::InitKnobs()
{
    AdcChannelConfig knob_init[KNOB_LAST];
    knob_init[KNOB_1].InitSingle(pin_knob_1);
    knob_init[KNOB_2].InitSingle(pin_knob_2);
    knob_init[KNOB_3].InitSingle(pin_knob_3);
    knob_init[KNOB_4].InitSingle(pin_knob_4);

    seed.adc.Init(knob_init, KNOB_LAST);

    knobs[KNOB_1] = &knob1;
    knobs[KNOB_2] = &knob2;
    knobs[KNOB_3] = &knob3;
    knobs[KNOB_4] = &knob4;

    for(int i = 0; i < KNOB_LAST; i++)
        knobs[i]->Init(seed.adc.GetPtr(i), seed.AudioCallbackRate());
}

void Kickflasher::InitDisplay()
{
    display.Init();
}

void Kickflasher::InitRings()
{
    rings.Init();
    ClearLeds();
    UpdateLeds();
}

void Kickflasher::InitMidi()
{
    MidiUsbHandler::Config midi_config;
    midi_config.transport_config.periph = MidiUsbTransport::Config::INTERNAL;
    midi.Init(midi_config);
    midi.StartReceive();
}

} // namespace kickflasher
