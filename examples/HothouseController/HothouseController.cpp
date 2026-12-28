// Turns a Cleveland Music Co. Hothouse into a controller for the browser emulator.
//
// Knobs 1-4 and both footswitches go out over USB MIDI, on channel 1:
//   CC 16-19 and 48-51   knobs, upper and lower 7 bits
//   CC 80, 81            footswitches, 127 while pressed
// The emulator sends CC 80 and 81 back: the brightness of the two rings.
//
// No audio passes through the pedal. To flash it again, hold the left footswitch
// while connecting power.
#include <cmath>
#include "daisy_seed.h"

using namespace daisy;

constexpr int  kKnobs                = 4;
constexpr int  kFeet                 = 2;
constexpr Pin  kKnobPins[kKnobs]     = {seed::D16, seed::D17, seed::D18, seed::D19};
constexpr Pin  kFootPins[kFeet]      = {seed::D25, seed::D26};
constexpr Pin  kLedPins[kFeet]       = {seed::D22, seed::D23};
constexpr int  kKnobCc               = 16;
constexpr int  kFootCc               = 80;
constexpr float kKnobMoved           = 0.002f;
constexpr uint32_t kMinIntervalMs    = 2;
constexpr uint32_t kRepeatIntervalMs = 50;

DaisySeed      hw;
AnalogControl  knobs[kKnobs];
Switch         feet[kFeet];
Led            leds[kFeet];
MidiUsbHandler midi;

float knob_sent[kKnobs] = {-1.f, -1.f, -1.f, -1.f};
bool  foot_down[kFeet]  = {};

// Pots rarely reach the very ends.
static float WithFullRange(float v)
{
    return v < 0.004f ? 0.f : v > 0.996f ? 1.f : v;
}

static void SendState()
{
    uint8_t msg[(kKnobs * 2 + kFeet) * 3];
    size_t  n   = 0;
    auto    add = [&](int cc, int value) {
        msg[n++] = 0xB0;
        msg[n++] = cc;
        msg[n++] = value;
    };
    for(int i = 0; i < kFeet; i++)
        add(kFootCc + i, foot_down[i] ? 127 : 0);
    for(int i = 0; i < kKnobs; i++)
    {
        const int v = static_cast<int>(knob_sent[i] * 16383.f + 0.5f);
        add(kKnobCc + i, v >> 7);
        add(kKnobCc + 32 + i, v & 127);
    }
    midi.SendMessage(msg, n);
}

int main(void)
{
    hw.Init();

    AdcChannelConfig adc[kKnobs];
    for(int i = 0; i < kKnobs; i++)
        adc[i].InitSingle(kKnobPins[i]);
    hw.adc.Init(adc, kKnobs);
    hw.adc.Start();
    for(int i = 0; i < kKnobs; i++)
        knobs[i].Init(hw.adc.GetPtr(i), 1000.f, false, false, 0.01f);
    for(int i = 0; i < kFeet; i++)
    {
        feet[i].Init(kFootPins[i]);
        leds[i].Init(kLedPins[i], false);
    }

    // Let the switches and knobs settle.
    for(int ms = 0; ms < 100; ms++)
    {
        for(auto &f : feet)
            f.Debounce();
        for(auto &k : knobs)
            k.Process();
        System::Delay(1);
    }
    if(feet[0].Pressed())
        System::ResetToBootloader();

    MidiUsbHandler::Config config;
    config.transport_config.periph = MidiUsbTransport::Config::INTERNAL;
    midi.Init(config);
    midi.StartReceive();

    uint32_t last_ms = System::GetNow(), sent_ms = last_ms;
    bool     changed = true;
    while(1)
    {
        const uint32_t now = System::GetNow();
        if(now == last_ms)
            continue;
        last_ms = now;

        for(int i = 0; i < kFeet; i++)
        {
            feet[i].Debounce();
            if(feet[i].RisingEdge() || feet[i].FallingEdge())
            {
                foot_down[i] = feet[i].RisingEdge();
                changed      = true;
            }
        }
        for(int i = 0; i < kKnobs; i++)
        {
            const float v      = WithFullRange(knobs[i].Process());
            const bool  at_end = v == 0.f || v == 1.f;
            if(std::fabs(v - knob_sent[i]) > kKnobMoved || (at_end && v != knob_sent[i]))
            {
                knob_sent[i] = v;
                changed      = true;
            }
        }

        // Everything is sent every time, and repeated, so a lost message or a page
        // that connects late corrects itself.
        if((changed && now - sent_ms >= kMinIntervalMs) || now - sent_ms >= kRepeatIntervalMs)
        {
            SendState();
            sent_ms = now;
            changed = false;
        }

        midi.Listen();
        while(midi.HasEvents())
        {
            MidiEvent event = midi.PopEvent();
            if(event.type != ControlChange)
                continue;
            const auto cc  = event.AsControlChange();
            const int  led = cc.control_number - kFootCc;
            if(led >= 0 && led < kFeet)
                leds[led].Set(cc.value / 127.f);
        }
        for(auto &led : leds)
            led.Update();
    }
}
