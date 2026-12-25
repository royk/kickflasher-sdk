// Stock Kickflasher firmware: Drive and Tremolo.
// Knobs edit the four parameters on the current screen.
// Left two buttons change effect. Right two buttons change screen.
#include <cmath>
#include <cstdio>
#include "daisysp.h"
#include "kickflasher.h"

using namespace daisy;
using namespace daisysp;
using namespace kickflasher;

Kickflasher hw;

static const Color565 kBg    = Rgb565(8, 10, 12);
static const Color565 kFg    = Rgb565(230, 230, 220);
static const Color565 kDim   = Rgb565(90, 96, 100);
static const Color565 kAmber = Rgb565(232, 156, 48);
static const Color565 kCyan  = Rgb565(48, 196, 196);

enum EffectId
{
    EFFECT_DRIVE,
    EFFECT_TREMOLO,
    EFFECT_LAST
};

enum
{
    kParamsPerEffect = 8,
    kScreenCount     = 2
};

static constexpr float kCatchWindow = 0.03f;

struct Param
{
    const char* name;
    float       value;
};

struct Effect
{
    const char* name;
    Param       param[kParamsPerEffect];
};

static Effect effects[EFFECT_LAST] = {
    {"DRIVE",
     {{"DRIVE", 0.35f},
      {"TONE", 0.70f},
      {"MIX", 1.00f},
      {"LEVEL", 0.80f},
      {"INPUT", 0.50f},
      {"HP", 0.15f},
      {"BIAS", 0.50f},
      {"HARD", 0.00f}}},
    {"TREMOLO",
     {{"RATE", 0.35f},
      {"DEPTH", 0.70f},
      {"MIX", 1.00f},
      {"LEVEL", 0.80f},
      {"WAVE", 0.00f},
      {"STEREO", 0.00f},
      {"SMOOTH", 0.20f},
      {"PULSE", 0.50f}}},
};

static int  effect_index = 0;
static int  screen_index = 0;
static bool bypass       = false;
static bool caught[Kickflasher::KNOB_LAST];

static Overdrive drive_l, drive_r;
static OnePole   hp_l, hp_r, tone_l, tone_r;
static Oscillator lfo;
static OnePole    lfo_smooth;

static volatile float p_drive  = 0.35f;
static volatile float p_tone   = 0.70f;
static volatile float p_mix    = 1.00f;
static volatile float p_level  = 0.80f;
static volatile float p_input  = 0.50f;
static volatile float p_hp     = 0.15f;
static volatile float p_bias   = 0.50f;
static volatile float p_hard   = 0.00f;
static volatile float p_rate   = 0.35f;
static volatile float p_depth  = 0.70f;
static volatile float p_wave   = 0.00f;
static volatile float p_stereo = 0.00f;
static volatile float p_smooth = 0.20f;
static volatile float p_pulse  = 0.50f;
static volatile int   p_effect = EFFECT_DRIVE;
static volatile bool  p_bypass = false;

static float sample_rate = 48000.f;

static float Clampf(float x, float lo, float hi)
{
    if(x < lo)
        return lo;
    if(x > hi)
        return hi;
    return x;
}

static float ExpMap(float x, float lo, float hi)
{
    return lo * powf(hi / lo, Clampf(x, 0.f, 1.f));
}

static float Lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static void UncatchKnobs()
{
    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
        caught[i] = false;
}

static Param& ScreenParam(int knob)
{
    return effects[effect_index].param[screen_index * 4 + knob];
}

static void PublishParams()
{
    Param* d = effects[EFFECT_DRIVE].param;
    Param* t = effects[EFFECT_TREMOLO].param;

    p_drive  = d[0].value;
    p_tone   = d[1].value;
    p_mix    = (effect_index == EFFECT_DRIVE) ? d[2].value : t[2].value;
    p_level  = (effect_index == EFFECT_DRIVE) ? d[3].value : t[3].value;
    p_input  = d[4].value;
    p_hp     = d[5].value;
    p_bias   = d[6].value;
    p_hard   = d[7].value;
    p_rate   = t[0].value;
    p_depth  = t[1].value;
    p_wave   = t[4].value;
    p_stereo = t[5].value;
    p_smooth = t[6].value;
    p_pulse  = t[7].value;
    p_effect = effect_index;
    p_bypass = bypass;
}

static void ApplyDriveControls()
{
    drive_l.SetDrive(p_drive);
    drive_r.SetDrive(p_drive);

    float hp_hz   = ExpMap(p_hp, 20.f, 800.f);
    float tone_hz = ExpMap(p_tone, 400.f, 12000.f);
    hp_l.SetFrequency(hp_hz / sample_rate);
    hp_r.SetFrequency(hp_hz / sample_rate);
    tone_l.SetFrequency(tone_hz / sample_rate);
    tone_r.SetFrequency(tone_hz / sample_rate);
}

static void ApplyTremoloControls()
{
    float rate = ExpMap(p_rate, 0.15f, 12.0f);
    lfo.SetFreq(rate);

    int wave = Oscillator::WAVE_SIN;
    if(p_wave > 0.66f)
        wave = Oscillator::WAVE_SQUARE;
    else if(p_wave > 0.33f)
        wave = Oscillator::WAVE_TRI;
    lfo.SetWaveform(wave);
    lfo.SetPw(Clampf(p_pulse, 0.05f, 0.95f));
    lfo.SetAmp(1.f);

    float smooth_hz = ExpMap(1.f - p_smooth, 8.f, 200.f);
    lfo_smooth.SetFrequency(smooth_hz / sample_rate);
}

static float ProcessDrive(Overdrive& drive, OnePole& hp, OnePole& tone, float in)
{
    float x = in * Lerpf(0.25f, 2.0f, p_input);
    x       = hp.Process(x);
    x += (p_bias - 0.5f) * 0.6f;

    float od   = drive.Process(x);
    float hard = Clampf(x * Lerpf(1.0f, 8.0f, p_drive), -1.f, 1.f);
    float wet  = Lerpf(od, hard, p_hard);
    wet        = tone.Process(wet);
    return Lerpf(in, wet, p_mix) * p_level;
}

static float ProcessTremolo(float in, float mod)
{
    float wet = in * Lerpf(1.f, mod, p_depth);
    return Lerpf(in, wet, p_mix) * p_level;
}

void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    if(p_bypass)
    {
        for(size_t i = 0; i < size; i++)
        {
            out[0][i] = in[0][i];
            out[1][i] = in[1][i];
        }
        return;
    }

    if(p_effect == EFFECT_DRIVE)
    {
        ApplyDriveControls();
        for(size_t i = 0; i < size; i++)
        {
            out[0][i] = ProcessDrive(drive_l, hp_l, tone_l, in[0][i]);
            out[1][i] = ProcessDrive(drive_r, hp_r, tone_r, in[1][i]);
        }
        return;
    }

    ApplyTremoloControls();
    for(size_t i = 0; i < size; i++)
    {
        float raw  = lfo.Process();
        float mod  = lfo_smooth.Process(raw);
        float uni  = 0.5f + 0.5f * mod;
        float uni_r = 0.5f + 0.5f * Lerpf(mod, -mod, p_stereo);
        out[0][i]  = ProcessTremolo(in[0][i], uni);
        out[1][i]  = ProcessTremolo(in[1][i], uni_r);
    }
}

static void HandleControls()
{
    if(hw.button1.RisingEdge())
    {
        effect_index = (effect_index + EFFECT_LAST - 1) % EFFECT_LAST;
        screen_index = 0;
        UncatchKnobs();
    }
    if(hw.button2.RisingEdge())
    {
        effect_index = (effect_index + 1) % EFFECT_LAST;
        screen_index = 0;
        UncatchKnobs();
    }
    if(hw.button3.RisingEdge())
    {
        screen_index = (screen_index + kScreenCount - 1) % kScreenCount;
        UncatchKnobs();
    }
    if(hw.button4.RisingEdge())
    {
        screen_index = (screen_index + 1) % kScreenCount;
        UncatchKnobs();
    }
    if(hw.footswitch1.RisingEdge())
        bypass = !bypass;

    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        float knob  = hw.GetKnobValue(static_cast<Kickflasher::Knob>(i));
        Param& slot = ScreenParam(i);
        if(!caught[i])
        {
            if(fabsf(knob - slot.value) <= kCatchWindow)
                caught[i] = true;
        }
        if(caught[i])
            slot.value = knob;
    }

    PublishParams();
}

static void DrawUi()
{
    char line[24];
    hw.display.Fill(kBg);

    hw.display.WriteString(12, 10, effects[effect_index].name, Font_11x18, kAmber, kBg);
    snprintf(line, sizeof(line), "%d/%d", screen_index + 1, kScreenCount);
    hw.display.WriteString(250, 14, line, Font_7x10, kFg, kBg);
    hw.display.WriteString(12, 36, bypass ? "BYPASS" : "ON", Font_7x10, bypass ? kDim : kCyan, kBg);

    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        Param& slot = ScreenParam(i);
        int    x    = 12 + i * 76;
        int    bar  = static_cast<int>(slot.value * 60.f);
        Color565 color = caught[i] ? kCyan : kDim;

        hw.display.WriteString(x, 64, slot.name, Font_7x10, kFg, kBg);
        hw.display.DrawRect(x, 84, 64, 88, kDim, false);
        hw.display.DrawRect(x + 4, 168 - bar, 56, bar, color, true);

        snprintf(line, sizeof(line), "%d", static_cast<int>(slot.value * 100.f + 0.5f));
        hw.display.WriteString(x, 180, line, Font_7x10, color, kBg);

        if(!caught[i])
            hw.display.WriteString(x, 196, "CATCH", Font_6x8, kAmber, kBg);
    }

    hw.display.WriteString(12, 220, "FX  FX  PG  PG", Font_7x10, kDim, kBg);
    hw.display.Update();
}

static void DrawRings()
{
    hw.ClearLeds();
    if(!bypass)
    {
        if(effect_index == EFFECT_DRIVE)
        {
            hw.SetRing(Kickflasher::RING_LEFT, 180, 70, 10);
            hw.SetRing(Kickflasher::RING_RIGHT, 180, 70, 10);
        }
        else
        {
            hw.SetRing(Kickflasher::RING_LEFT, 10, 140, 160);
            hw.SetRing(Kickflasher::RING_RIGHT, 10, 140, 160);
        }
    }
    hw.UpdateLeds();
}

int main(void)
{
    hw.Init();
    hw.StartAdc();
    sample_rate = hw.AudioSampleRate();

    drive_l.Init();
    drive_r.Init();
    hp_l.Init();
    hp_r.Init();
    tone_l.Init();
    tone_r.Init();
    hp_l.SetFilterMode(OnePole::FILTER_MODE_HIGH_PASS);
    hp_r.SetFilterMode(OnePole::FILTER_MODE_HIGH_PASS);
    tone_l.SetFilterMode(OnePole::FILTER_MODE_LOW_PASS);
    tone_r.SetFilterMode(OnePole::FILTER_MODE_LOW_PASS);

    lfo.Init(sample_rate);
    lfo_smooth.Init();
    lfo_smooth.SetFilterMode(OnePole::FILTER_MODE_LOW_PASS);

    UncatchKnobs();
    PublishParams();

    hw.StartAudio(AudioCallback);

    while(1)
    {
        hw.ProcessAllControls();
        HandleControls();
        DrawUi();
        DrawRings();
        hw.DelayMs(16);
    }
}
