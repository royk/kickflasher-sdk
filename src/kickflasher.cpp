#include "kickflasher.h"

using namespace daisy;

namespace kickflasher
{
namespace
{
constexpr uint32_t kSidechainMagicAddr = 0x30007F00u;
constexpr uint32_t kSidechainBufAddr   = 0x30007F04u;
constexpr uint32_t kSidechainMagic     = 0x4B463353u; // KF3S
constexpr size_t   kSidechainMax       = 48;
}

Kickflasher* Kickflasher::active_ = nullptr;
daisy::AudioHandle::AudioCallback Kickflasher::user_cb_ = nullptr;
daisy::AudioHandle::InterleavingAudioCallback Kickflasher::user_icb_ = nullptr;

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
    for(size_t i = 0; i < kSidechainMax; i++)
        sidechain_buf[i] = 0.f;
}

void Kickflasher::DelayMs(size_t del)
{
    seed.DelayMs(del);
}

void Kickflasher::SetHidUpdateRates()
{
    for(int i = 0; i < KNOB_LAST; i++)
        knobs[i]->SetSampleRate(AudioCallbackRate());
    sidechain.SetSampleRate(AudioCallbackRate());
}

void Kickflasher::StartAudio(AudioHandle::InterleavingAudioCallback cb)
{
    active_   = this;
    user_icb_ = cb;
    user_cb_  = nullptr;
    seed.StartAudio(AudioHookInterleaved);
}

void Kickflasher::StartAudio(AudioHandle::AudioCallback cb)
{
    active_   = this;
    user_cb_  = cb;
    user_icb_ = nullptr;
    seed.StartAudio(AudioHook);
}

void Kickflasher::ChangeAudioCallback(AudioHandle::InterleavingAudioCallback cb)
{
    active_   = this;
    user_icb_ = cb;
    user_cb_  = nullptr;
    seed.ChangeAudioCallback(AudioHookInterleaved);
}

void Kickflasher::ChangeAudioCallback(AudioHandle::AudioCallback cb)
{
    active_   = this;
    user_cb_  = cb;
    user_icb_ = nullptr;
    seed.ChangeAudioCallback(AudioHook);
}

void Kickflasher::AudioHook(AudioHandle::InputBuffer  in,
                            AudioHandle::OutputBuffer out,
                            size_t                    size)
{
    if(active_)
        active_->CaptureSidechain(size);
    if(user_cb_)
        user_cb_(in, out, size);
}

void Kickflasher::AudioHookInterleaved(AudioHandle::InterleavingInputBuffer  in,
                                       AudioHandle::InterleavingOutputBuffer out,
                                       size_t                                size)
{
    if(active_)
        active_->CaptureSidechain(size / 2);
    if(user_icb_)
        user_icb_(in, out, size);
}

void Kickflasher::CaptureSidechain(size_t size)
{
    if(size > kSidechainMax)
        size = kSidechainMax;

    volatile uint32_t* magic = reinterpret_cast<volatile uint32_t*>(kSidechainMagicAddr);
    if(*magic == kSidechainMagic)
    {
        volatile float* src = reinterpret_cast<volatile float*>(kSidechainBufAddr);
        for(size_t i = 0; i < size; i++)
            sidechain_buf[i] = src[i];
        return;
    }

    sidechain.Process();
    float sample = (sidechain.Value() - 0.5f) * 2.f;
    for(size_t i = 0; i < size; i++)
        sidechain_buf[i] = sample;
}

float Kickflasher::GetSidechain() const
{
    return sidechain_buf[0];
}

float Kickflasher::GetSidechain(size_t index) const
{
    return index < kSidechainMax ? sidechain_buf[index] : 0.f;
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
    sidechain.Process();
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
    AdcChannelConfig adc_init[KNOB_LAST + 1];
    adc_init[KNOB_1].InitSingle(pin_knob_1);
    adc_init[KNOB_2].InitSingle(pin_knob_2);
    adc_init[KNOB_3].InitSingle(pin_knob_3);
    adc_init[KNOB_4].InitSingle(pin_knob_4);
    adc_init[KNOB_LAST].InitSingle(pin_sidechain);

    seed.adc.Init(adc_init, KNOB_LAST + 1);

    knobs[KNOB_1] = &knob1;
    knobs[KNOB_2] = &knob2;
    knobs[KNOB_3] = &knob3;
    knobs[KNOB_4] = &knob4;

    for(int i = 0; i < KNOB_LAST; i++)
        knobs[i]->Init(seed.adc.GetPtr(i), seed.AudioCallbackRate());
    sidechain.Init(seed.adc.GetPtr(KNOB_LAST), seed.AudioCallbackRate());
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
