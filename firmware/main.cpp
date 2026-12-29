// Stock Kickflasher firmware: Drive, Tremolo, Delay, Reverb, Ducker and Freeze.
// The Options screen decides whether they form a chain or only the one on the screen sounds.
// Knobs edit the four parameters on the current screen.
// Left two buttons change effect. Right two buttons change screen.
// The SDK turns holding both footswitches for 1.5 s into update mode.
#include <cmath>
#include <cstdio>
#include <cstring>
#include "daisysp.h"
#include "BarClock.h"
#include "Delay.h"
#include "Ducker.h"
#include "FreezeScene.h"
#include "PressScene.h"
#include "Reverb.h"
#include "kickflasher.h"
#include "sl/FreezeLed.h"
#include "sl/dsp/SoftLimiter.h"

using namespace daisy;
using namespace daisysp;
using namespace kickflasher;

Kickflasher hw;

static const Color565 kBg    = Rgb565(8, 10, 12);
static const Color565 kFg    = Rgb565(230, 230, 220);
static const Color565 kDim   = Rgb565(90, 96, 100);
static const Color565 kAmber = Rgb565(232, 156, 48);
static const Color565 kCyan  = Rgb565(48, 196, 196);

// In the order of the chain, which is also the order of the screens.
enum EffectId
{
    EFFECT_DRIVE,
    EFFECT_TREMOLO,
    EFFECT_DELAY,
    EFFECT_REVERB,
    EFFECT_DUCKER, // here, so that it turns down the repeats and the reverb, too
    EFFECT_FREEZE,
    EFFECT_LAST,
    SCREEN_OPTIONS = EFFECT_LAST, // comes after the effects
    SCREEN_LAST
};

enum Routing
{
    ROUTING_INDIVIDUAL, // only the effect on the screen sounds
    ROUTING_SERIES,     // every effect that is on sounds, one after the other
    ROUTING_LAST
};

enum
{
    kParamsPerEffect = 8,
    kScreenCount     = 2
};

static constexpr float kTapHoldMs   = 800.f;
static constexpr float kFadeSeconds = 0.01f; // for switching an effect on or off
static constexpr size_t kMaxBlock   = 48;
static constexpr int   kTempoParam  = 7;
static constexpr int   kFadeInParam = 5, kFadeOutParam = 6;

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
    {"DELAY",
     {{fx::Delay::kParams[0].name, fx::Delay::kParams[0].value},
      {fx::Delay::kParams[1].name, fx::Delay::kParams[1].value},
      {fx::Delay::kParams[2].name, fx::Delay::kParams[2].value},
      {fx::Delay::kParams[3].name, fx::Delay::kParams[3].value},
      {fx::Delay::kParams[4].name, fx::Delay::kParams[4].value},
      {fx::Delay::kParams[5].name, fx::Delay::kParams[5].value},
      {fx::Delay::kParams[6].name, fx::Delay::kParams[6].value},
      {fx::Delay::kParams[7].name, fx::Delay::kParams[7].value}}},
    {"REVERB",
     {{fx::Reverb::kParams[0].name, fx::Reverb::kParams[0].value},
      {fx::Reverb::kParams[1].name, fx::Reverb::kParams[1].value},
      {fx::Reverb::kParams[2].name, fx::Reverb::kParams[2].value},
      {fx::Reverb::kParams[3].name, fx::Reverb::kParams[3].value},
      {fx::Reverb::kParams[4].name, fx::Reverb::kParams[4].value},
      {fx::Reverb::kParams[5].name, fx::Reverb::kParams[5].value},
      {fx::Reverb::kParams[6].name, fx::Reverb::kParams[6].value},
      {fx::Reverb::kParams[7].name, fx::Reverb::kParams[7].value}}},
    {"DUCKER",
     {{duck::kParams[0].name, duck::kParams[0].value},
      {duck::kParams[1].name, duck::kParams[1].value},
      {duck::kParams[2].name, duck::kParams[2].value},
      {duck::kParams[3].name, duck::kParams[3].value},
      {duck::kParams[4].name, duck::kParams[4].value},
      {duck::kParams[5].name, duck::kParams[5].value},
      {duck::kParams[6].name, duck::kParams[6].value},
      {duck::kParams[7].name, duck::kParams[7].value}}},
    {"FREEZE",
     {{"AMOUNT", 0.50f},
      {"BLEND", 1.00f},
      {"LENGTH", 7.f / 9.f}, // 1 bar
      {"HP", 0.00f},
      {"FREEZE", 2.f / 3.f}, // 4 bars
      {"FADE IN", 0.00f},
      {"FADE OUT", 1.f / 3.f},
      {"TEMPO", 0.50f}}},
};
// The parameters of the freeze engine, in the order above.
static constexpr sl::ParamId kFreezeParams[] = {sl::ParamId::OverdubAmount,
                                                sl::ParamId::BufferBlend,
                                                sl::ParamId::OverdubLength,
                                                sl::ParamId::OverdubHighPass,
                                                sl::ParamId::FreezeLength,
                                                sl::ParamId::Transition,
                                                sl::ParamId::Transition};
static_assert(static_cast<int>(duck::kParamCount) == static_cast<int>(kParamsPerEffect), "Ducker fills two screens");
static_assert(static_cast<int>(fx::Delay::kParamCount) == static_cast<int>(kParamsPerEffect), "Delay fills two screens");
static_assert(static_cast<int>(fx::Reverb::kParamCount) == static_cast<int>(kParamsPerEffect), "Reverb fills two screens");

static float defaults[EFFECT_LAST][kParamsPerEffect]; // the values above, for clicking a knob

// For the emulator, which finds this by its name: knobs with ends, as on a Hothouse,
// cannot work as endless ones without knowing the values.
struct EmulatorKnobs
{
    char  name[8] = {'K', 'F', 'K', 'N', 'O', 'B', 'S', '1'};
    float value[Kickflasher::KNOB_LAST]; // on the screen
    float total[Kickflasher::KNOB_LAST]; // all movement so far. Only the emulator writes it
    float taken[Kickflasher::KNOB_LAST]; // how much of it the values have
};
static volatile EmulatorKnobs emulator_knobs;

static int  effect_index = 0; // the screen: an effect, or SCREEN_OPTIONS
static int  screen_index = 0;
static int  focus_effect = EFFECT_DRIVE; // the last effect on the screen. The footswitches work it
static volatile int routing = ROUTING_INDIVIDUAL;
static bool bypass       = false;               // individual effects
static bool effect_on[EFFECT_FREEZE] = {true};  // effects in series
static float faded_in[EFFECT_LAST] = {1.f};     // how much of each is heard now

static Overdrive drive_l, drive_r;
static OnePole   hp_l, hp_r, tone_l, tone_r;
static Oscillator lfo;
static OnePole    lfo_smooth;
static duck::Ducker   ducker;
static ui::PressScene press_scene;

static fx::Delay  delay;
static fx::Reverb reverb;
// The codec may run slightly fast.
static float DSY_SDRAM_BSS delay_memory[fx::Delay::requiredFloats(48100.f)];
static float DSY_SDRAM_BSS reverb_memory[fx::Reverb::requiredFloats(48100.f)];

// Comes after the other effects.
static sl::Engine      freeze;
static BarClock        bar_clock;
static ui::FreezeScene freeze_scene;
static HeardTape       heard;
static bool            dry_in    = false;
static bool            tap_ready = false; // the hold that starts tapping has been let go
static volatile float  freeze_input = 0.f;
// Most of the SDRAM.
static constexpr size_t kFreezeFloats = sl::Engine::requiredMemoryFloats(48100.f);
static float DSY_SDRAM_BSS freeze_memory[kFreezeFloats];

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
static volatile float p_trem_mix   = 1.00f;
static volatile float p_trem_level = 0.80f;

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

static bool FreezeInUse()
{
    return dry_in || freeze.freezeState() != sl::FreezeState::Off;
}

// Whether an effect is part of the sound. Freeze has no bypass: it does nothing until used.
static bool EffectOn(int effect)
{
    if(routing == ROUTING_SERIES)
        return effect == EFFECT_FREEZE || effect_on[effect];
    return effect == focus_effect && (effect == EFFECT_FREEZE || !bypass);
}

static void ToggleFocusEffect()
{
    if(routing == ROUTING_SERIES)
        effect_on[focus_effect] = !effect_on[focus_effect];
    else
        bypass = !bypass;
}

static Param& ScreenParam(int knob)
{
    return effects[effect_index].param[screen_index * 4 + knob];
}

static sl::Transition FreezeFade(int param)
{
    const float value = effects[EFFECT_FREEZE].param[param].value;
    return static_cast<sl::Transition>(sl::choiceIndex(
        sl::ParamId::Transition, sl::fromNormalized(sl::ParamId::Transition, value)));
}

static void PublishParams()
{
    Param* d = effects[EFFECT_DRIVE].param;
    Param* t = effects[EFFECT_TREMOLO].param;

    p_drive  = d[0].value;
    p_tone   = d[1].value;
    p_mix    = d[2].value;
    p_level  = d[3].value;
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
    p_trem_mix   = t[2].value;
    p_trem_level = t[3].value;

    for(int i = 0; i < kParamsPerEffect; i++)
    {
        ducker.setParam(i, effects[EFFECT_DUCKER].param[i].value);
        delay.setParam(i, effects[EFFECT_DELAY].param[i].value);
        reverb.setParam(i, effects[EFFECT_REVERB].param[i].value);
    }
    ducker.setBypass(!EffectOn(EFFECT_DUCKER));
    delay.setTempo(bar_clock.bpm());

    const Param* f = effects[EFFECT_FREEZE].param;
    for(int i = 0; i < kFadeInParam; i++)
        freeze.setParam(kFreezeParams[i], sl::fromNormalized(kFreezeParams[i], f[i].value));
    // The engine has one setting for both fades and reads it when a fade starts, so give it the
    // one that comes next.
    const sl::FreezeState state = freeze.freezeState();
    const bool frozen = state == sl::FreezeState::Frozen || state == sl::FreezeState::ReleaseArmed;
    freeze.setParam(sl::ParamId::Transition,
                    static_cast<float>(FreezeFade(frozen ? kFadeOutParam : kFadeInParam)));
    freeze.setParam(sl::ParamId::OverdubDryIn, dry_in ? 1.f : 0.f);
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
    return Lerpf(in, wet, p_trem_mix) * p_trem_level;
}

// On the Freeze screen: a press feeds the overdub loop or stops feeding it. Holding
// starts tapping the tempo.
static void HandleDryInSwitch()
{
    static bool switched = false;
    if(bar_clock.tapping())
    {
        if(!hw.footswitch1.Pressed())
            tap_ready = true;
        if(tap_ready && hw.footswitch1.RisingEdge())
            bar_clock.tap();
        return;
    }
    if(hw.footswitch1.RisingEdge())
    {
        dry_in   = !dry_in;
        switched = true;
    }
    if(switched && !bar_clock.synced() && hw.footswitch1.TimeHeldMs() > kTapHoldMs)
    {
        dry_in    = !dry_in; // the press was not meant for this
        switched  = false;
        tap_ready = false;
        bar_clock.startTapping();
    }
    if(!hw.footswitch1.Pressed() && !hw.footswitch1.RisingEdge())
        switched = false;
}

static void SetParam(Param& slot, float value)
{
    const bool is_tempo = &slot == &effects[EFFECT_FREEZE].param[kTempoParam];
    if(is_tempo && bar_clock.synced())
        return;
    slot.value = Clampf(value, 0.f, 1.f);
    if(is_tempo)
        bar_clock.setFromKnob(slot.value);
}

// Runs in the audio callback, every millisecond: a switch needs eight readings to
// debounce, and drawing the screen takes far longer than that.
static void HandleControls()
{
    if(hw.button1.RisingEdge())
    {
        effect_index = (effect_index + SCREEN_LAST - 1) % SCREEN_LAST;
        screen_index = 0;
    }
    if(hw.button2.RisingEdge())
    {
        effect_index = (effect_index + 1) % SCREEN_LAST;
        screen_index = 0;
    }
    const int turn = (hw.button4.RisingEdge() ? 1 : 0) - (hw.button3.RisingEdge() ? 1 : 0);
    if(turn != 0 && effect_index == SCREEN_OPTIONS)
        routing = turn > 0 ? ROUTING_SERIES : ROUTING_INDIVIDUAL;
    else if(turn != 0)
        screen_index = (screen_index + kScreenCount + turn) % kScreenCount;
    // The Options screen leaves the sound as it was.
    if(effect_index != SCREEN_OPTIONS)
        focus_effect = effect_index;

    if(focus_effect == EFFECT_FREEZE || bar_clock.tapping())
        HandleDryInSwitch();
    else if(hw.footswitch1.RisingEdge())
        ToggleFocusEffect();
    if(hw.footswitch2.RisingEdge() && EffectOn(EFFECT_FREEZE))
        freeze.press(sl::ParamId::Freeze);

    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        // The parameter that a click sends back to its default, in some 50 ms: a jump would click.
        static Param* returning[Kickflasher::KNOB_LAST] = {};
        static float  home[Kickflasher::KNOB_LAST]      = {};
        const float   left_over = emulator_knobs.total[i] - emulator_knobs.taken[i];
        const float   from_emulator = fabsf(left_over) < 0.0005f ? left_over : left_over * 0.1f;
        const float   turned        = hw.knobs[i]->Delta() + from_emulator;
        emulator_knobs.taken[i]     = emulator_knobs.taken[i] + from_emulator;
        if(effect_index != SCREEN_OPTIONS && (turned != 0.f || hw.knobs[i]->Clicked()))
        {
            Param& slot = ScreenParam(i);
            if(returning[i] && returning[i] != &slot)
                SetParam(*returning[i], home[i]);
            returning[i] = nullptr;
            if(turned != 0.f)
                SetParam(slot, slot.value + turned);
            if(hw.knobs[i]->Clicked())
            {
                returning[i] = &slot;
                home[i]      = defaults[effect_index][screen_index * 4 + i];
            }
        }
        if(returning[i])
        {
            const float left = home[i] - returning[i]->value;
            const bool  near = fabsf(left) < 0.002f;
            SetParam(*returning[i], near ? home[i] : returning[i]->value + left * 0.1f);
            if(near)
                returning[i] = nullptr;
        }
        if(effect_index != SCREEN_OPTIONS)
            emulator_knobs.value[i] = ScreenParam(i).value;
    }

    PublishParams();
}

static void ProcessEffect(int effect, const float* const* in, float* const* out, size_t size)
{
    switch(effect)
    {
        case EFFECT_DRIVE:
            ApplyDriveControls();
            for(size_t i = 0; i < size; i++)
            {
                out[0][i] = ProcessDrive(drive_l, hp_l, tone_l, in[0][i]);
                out[1][i] = ProcessDrive(drive_r, hp_r, tone_r, in[1][i]);
            }
            break;
        case EFFECT_TREMOLO:
            ApplyTremoloControls();
            for(size_t i = 0; i < size; i++)
            {
                float raw   = lfo.Process();
                float mod   = lfo_smooth.Process(raw);
                float uni   = 0.5f + 0.5f * mod;
                float uni_r = 0.5f + 0.5f * Lerpf(mod, -mod, p_stereo);
                out[0][i]   = ProcessTremolo(in[0][i], uni);
                out[1][i]   = ProcessTremolo(in[1][i], uni_r);
            }
            break;
        case EFFECT_DUCKER:
        {
            float key[kMaxBlock];
            for(size_t i = 0; i < size; i++)
                key[i] = hw.GetSidechain(i);
            ducker.process(in[0], in[1], key, out[0], out[1], size);
            break;
        }
        case EFFECT_DELAY: delay.process(in[0], in[1], out[0], out[1], size); break;
        case EFFECT_REVERB: reverb.process(in[0], in[1], out[0], out[1], size); break;
        default: break;
    }
}

// Fades from what goes into an effect to what comes out, or back. Switching never clicks.
static void FadeEffect(int effect, float* const* io, const float* const* wet, size_t size)
{
    const float target = EffectOn(effect) ? 1.f : 0.f;
    const float step   = 1.f / (kFadeSeconds * sample_rate);
    float       mix    = faded_in[effect];
    for(size_t i = 0; i < size; i++)
    {
        mix      = Clampf(target, mix - step, mix + step);
        io[0][i] = Lerpf(io[0][i], wet[0][i], mix);
        io[1][i] = Lerpf(io[1][i], wet[1][i], mix);
    }
    faded_in[effect] = mix;
}

// Everything before the freeze.
static void ProcessChain(float* const* io, size_t size)
{
    float  wet_l[kMaxBlock], wet_r[kMaxBlock];
    float* wet[2] = {wet_l, wet_r};
    for(int effect = 0; effect < EFFECT_FREEZE; effect++)
    {
        if(faded_in[effect] == 0.f)
        {
            // The picture of the ducker moves in bypass, too.
            if(!EffectOn(effect) && !(effect == EFFECT_DUCKER && focus_effect == EFFECT_DUCKER))
                continue;
            // Repeats from the last time must not come back.
            if(effect == EFFECT_DELAY)
                delay.clear();
            else if(effect == EFFECT_REVERB)
                reverb.clear();
        }
        ProcessEffect(effect, io, wet, size);
        FadeEffect(effect, io, wet, size);
    }
}

static void HandleMidi()
{
    while(hw.midi_jack.HasEvents())
    {
        MidiEvent event = hw.midi_jack.PopEvent();
        if(event.type == SystemRealTime)
        {
            switch(event.srt_type)
            {
                case TimingClock: bar_clock.midiTick(); break;
                case Start: bar_clock.midiStart(); break;
                case Continue: bar_clock.midiContinue(); break;
                case Stop: bar_clock.midiStop(); break;
                default: break;
            }
        }
        else if(event.type == SystemCommon && event.sc_type == SongPositionPointer)
            bar_clock.midiPosition(event.AsSongPositionPointer().position);
    }
    // The Tempo knob goes on from here when the clock has gone.
    if(bar_clock.synced())
        effects[EFFECT_FREEZE].param[kTempoParam].value
            = Clampf(BarClock::valueOf(bar_clock.bpm()), 0.f, 1.f);
}

static void ProcessFreeze(float* const* io, size_t size)
{
    // Individual effects: off its screen, the freeze hears silence and is not heard. Leaving it
    // resets it. In series it always runs, so it holds the last bars on every screen.
    float        wet_l[kMaxBlock], wet_r[kMaxBlock];
    float*       wet[2] = {wet_l, wet_r};
    const bool   in_use = EffectOn(EFFECT_FREEZE) || faded_in[EFFECT_FREEZE] > 0.f;
    float        peak   = 0.f;
    for(size_t i = 0; i < size; i++)
    {
        wet_l[i] = in_use ? io[0][i] : 0.f;
        wet_r[i] = in_use ? io[1][i] : 0.f;
        peak     = fmaxf(peak, fmaxf(fabsf(wet_l[i]), fabsf(wet_r[i])));
        // The freeze has the same limiter.
        io[0][i] = sl::dsp::softLimit(io[0][i], sl::kLimiterKnee);
        io[1][i] = sl::dsp::softLimit(io[1][i], sl::kLimiterKnee);
    }
    freeze_input = fmaxf(peak, freeze_input * 0.99f);

    sl::ProcessContext time;
    if(bar_clock.advance(size, time))
        effects[EFFECT_FREEZE].param[kTempoParam].value = BarClock::valueOf(bar_clock.bpm());
    freeze.process(wet, wet, size, time);
    if(!in_use)
        return;
    if(time.playing) // as the engine does
        heard.add(wet_l, wet_r, size);
    FadeEffect(EFFECT_FREEZE, io, wet, size);
    if(faded_in[EFFECT_FREEZE] == 0.f)
    {
        dry_in = false;
        freeze.reset();
        heard.clear();
    }
}

void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    hw.ProcessAllControls();
    HandleMidi();
    HandleControls();
    for(size_t i = 0; i < size; i++)
    {
        out[0][i] = in[0][i];
        out[1][i] = in[1][i];
    }
    ProcessChain(out, size);
    ProcessFreeze(out, size);
}

static void FormatFreezeParam(int index, float value, char* text, size_t size)
{
    static const char* const kFades[] = {"1 BEAT", "1 BAR", "4 BARS", "8 BARS"};
    if(index == kTempoParam)
    {
        if(bar_clock.synced())
            snprintf(text, size, "MIDI");
        else
            snprintf(text, size, "%d", static_cast<int>(bar_clock.bpm() + 0.5f));
        return;
    }
    const sl::ParamId    id    = kFreezeParams[index];
    const sl::ParamInfo& info  = sl::paramInfo(id);
    const float          plain = sl::fromNormalized(id, value);
    if(id == sl::ParamId::Transition)
    {
        const int fade = sl::choiceIndex(id, plain);
        snprintf(text, size, "%s", fade == 0 && index == kFadeInParam ? "INSTANT" : kFades[fade]);
    }
    else if(id == sl::ParamId::OverdubLength)
        snprintf(text, size, "%s BAR", info.labels[sl::choiceIndex(id, plain)]);
    else if(info.kind == sl::ParamKind::Choice)
        snprintf(text, size, "%s", info.labels[sl::choiceIndex(id, plain)]);
    else if(id == sl::ParamId::OverdubHighPass)
    {
        if(plain <= sl::kOverdubHpOffHz)
            snprintf(text, size, "OFF");
        else
            snprintf(text, size, "%dHz", static_cast<int>(plain + 0.5f));
    }
    else
        snprintf(text, size, "%d%%", static_cast<int>(plain * 100.f + 0.5f));
}

// Effects in series: a line along the top of the screen shows which ones are on. The one on this
// screen is thicker.
static void DrawChain(int current)
{
    if(routing != ROUTING_SERIES)
        return;
    for(int i = 0; i < EFFECT_LAST; i++)
    {
        const bool on = i == EFFECT_FREEZE ? FreezeInUse() : EffectOn(i);
        hw.display.DrawRect(12 + i * 50, 1, 45, i == current ? 5 : 2, on ? kCyan : kDim, true);
    }
}

static void UpdateFreezeScene(float dt)
{
    ui::FreezePanel panel;
    panel.knobs.screen = screen_index;
    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        const int    index = panel.knobs.screen * 4 + i;
        const Param& slot  = effects[EFFECT_FREEZE].param[index];
        panel.names[i]     = slot.name;
        if(!slot.name)
            continue;
        panel.knobs.value[i]  = slot.value;
        panel.knobs.locked[i] = index == kTempoParam && bar_clock.synced();
        FormatFreezeParam(index, slot.value, panel.text[i], sizeof(panel.text[i]));
    }
    panel.dryIn      = dry_in;
    panel.tapping    = bar_clock.tapping();
    panel.taps       = bar_clock.taps();
    panel.bpm        = bar_clock.bpm();
    panel.synced     = bar_clock.synced();
    panel.stopped    = !bar_clock.playing();
    panel.input      = freeze_input;
    panel.fadeIn     = FreezeFade(kFadeInParam);
    panel.fadeOut    = FreezeFade(kFadeOutParam);
    freeze_scene.update(dt, freeze, heard, panel);
}

static void DrawFreeze()
{
    ui::Canvas canvas(hw.display.Framebuffer());
    freeze_scene.draw(canvas, freeze);
    DrawChain(EFFECT_FREEZE);
    hw.display.Update();
}

static void DrawDucker(float dt)
{
    ui::PanelState panel;
    panel.screen = screen_index;
    panel.bypass = !EffectOn(EFFECT_DUCKER);
    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        panel.value[i] = effects[EFFECT_DUCKER].param[panel.screen * 4 + i].value;
    }
    press_scene.update(dt, ducker, panel,
                       duck::thresholdDb(effects[EFFECT_DUCKER].param[duck::kThresh].value));
    ui::Canvas canvas(hw.display.Framebuffer());
    press_scene.draw(canvas);
    DrawChain(EFFECT_DUCKER);
    hw.display.Update();
}

static void DrawOptions()
{
    static const char* const kNames[ROUTING_LAST] = {"INDIVIDUAL", "SERIES"};
    static const char* const kText[ROUTING_LAST][2]
        = {{"Only the effect on the screen sounds.", "Moving to another one replaces it."},
           {"Effects stay on when you move to another.", "The sound goes through them in this order:"}};
    static const char* const kShort[EFFECT_LAST] = {"DRIVE", "TREM", "DELAY", "REVERB", "DUCK", "FREEZE"};
    const int  now    = routing;
    const bool series = now == ROUTING_SERIES;

    hw.display.Fill(kBg);
    hw.display.WriteString(12, 10, "OPTIONS", Font_11x18, kAmber, kBg);
    hw.display.WriteString(12, 46, "EFFECTS", Font_7x10, kFg, kBg);
    for(int i = 0; i < ROUTING_LAST; i++)
    {
        const int x = 12 + i * 152;
        hw.display.DrawRect(x, 62, 143, 32, i == now ? kCyan : kDim, i == now);
        hw.display.WriteString(x + 12, 69, kNames[i], Font_11x18, i == now ? kBg : kDim, i == now ? kCyan : kBg);
    }
    hw.display.WriteString(12, 108, kText[now][0], Font_7x10, kFg, kBg);
    hw.display.WriteString(12, 122, kText[now][1], Font_7x10, kFg, kBg);

    if(series)
        hw.display.DrawRect(12, 163, 296, 2, kDim, true);
    for(int i = 0; i < EFFECT_LAST; i++)
    {
        const bool     on    = series && i == EFFECT_FREEZE ? FreezeInUse() : EffectOn(i);
        const Color565 color = on ? kCyan : kDim;
        const int      x     = 12 + i * 50;
        const int      width = static_cast<int>(strlen(kShort[i])) * 6;
        hw.display.DrawRect(x, 152, 45, 24, kBg, true);
        hw.display.DrawRect(x, 152, 45, 24, color, on);
        hw.display.WriteString(x + (46 - width) / 2, 160, kShort[i], Font_6x8, on ? kBg : kDim, on ? color : kBg);
    }
    hw.display.Update();
}

static void DrawUi(float dt)
{
    // The controls can change at any moment. Draw one frame from one state.
    const int effect = effect_index;
    const int page   = screen_index;
    if(EffectOn(EFFECT_FREEZE))
        UpdateFreezeScene(dt);
    if(effect == EFFECT_DUCKER)
    {
        DrawDucker(dt);
        return;
    }
    if(effect == EFFECT_FREEZE)
    {
        DrawFreeze();
        return;
    }
    if(effect == SCREEN_OPTIONS)
    {
        DrawOptions();
        return;
    }
    const bool on = EffectOn(effect);

    char line[24];
    hw.display.Fill(kBg);

    hw.display.WriteString(12, 10, effects[effect].name, Font_11x18, kAmber, kBg);
    snprintf(line, sizeof(line), "%d/%d", page + 1, kScreenCount);
    hw.display.WriteString(250, 14, line, Font_7x10, kFg, kBg);
    hw.display.WriteString(12, 36, on ? "ON" : "BYPASS", Font_7x10, on ? kCyan : kDim, kBg);
    DrawChain(effect);

    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        Param& slot = effects[effect].param[page * 4 + i];
        int    x    = 12 + i * 76;
        int    bar  = static_cast<int>(slot.value * 80.f + 0.5f); // fills the frame but for its margin

        hw.display.WriteString(x, 64, slot.name, Font_7x10, kFg, kBg);
        hw.display.DrawRect(x, 84, 64, 88, kDim, false);
        hw.display.DrawRect(x + 4, 168 - bar, 56, bar, kCyan, true);

        if(effect == EFFECT_DELAY)
            fx::Delay::format(page * 4 + i, slot.value, effects[effect].param[fx::Delay::kSync].value, line, sizeof(line));
        else if(effect == EFFECT_REVERB)
            fx::Reverb::format(page * 4 + i, slot.value, line, sizeof(line));
        else
            snprintf(line, sizeof(line), "%d", static_cast<int>(slot.value * 100.f + 0.5f));
        hw.display.WriteString(x, 180, line, Font_7x10, kCyan, kBg);
    }

    hw.display.Update();
}

// Each side shows one color, so a meter is a brightness.
static void DrawMeter(Kickflasher::Ring ring, float level, ui::Rgb c)
{
    const float a = Clampf(level, 0.f, 1.f) * 0.6f;
    hw.SetRing(ring, c.r * a, c.g * a, c.b * a);
}

// The color of a ring that flashes each time a loop starts over. head is the
// position in the loop, 0..1, or negative when nothing plays.
static void DrawLoopRing(Kickflasher::Ring ring, float head, ui::Rgb base, ui::Rgb flash)
{
    const float a = head < 0.f ? 0.f : Clampf(1.f - head * 4.f, 0.f, 1.f);
    hw.SetRing(ring,
               base.r + (flash.r - base.r) * a,
               base.g + (flash.g - base.g) * a,
               base.b + (flash.b - base.b) * a);
}

// In series the right footswitch freezes on every screen, so its ring always tells.
static void DrawFreezeRing(const sl::EngineStatus& now)
{
    const float a = sl::freezeLed(now, System::GetNow() * 0.001) * 0.6f;
    const ui::Rgb base = {static_cast<uint8_t>(90 * a),
                          static_cast<uint8_t>(190 * a),
                          static_cast<uint8_t>(255 * a)};
    const bool frozen = now.freeze == sl::FreezeState::Frozen;
    DrawLoopRing(Kickflasher::RING_RIGHT, frozen ? now.freezeHeadFrac : -1.f, base, {200, 220, 255});
}

static void DrawRings()
{
    const sl::EngineStatus now = freeze.status();
    const int effect = focus_effect;
    hw.ClearLeds();
    if(effect == EFFECT_FREEZE)
    {
        if(dry_in)
            DrawLoopRing(Kickflasher::RING_LEFT, now.odHeadFrac, {60, 18, 4}, {255, 100, 30});
        else
            DrawLoopRing(Kickflasher::RING_LEFT, now.odHeadFrac, {0, 0, 0}, {30, 130, 130});
        DrawFreezeRing(now);
        hw.UpdateLeds();
        return;
    }
    if(EffectOn(effect))
    {
        static const ui::Rgb kColors[EFFECT_FREEZE]
            = {{180, 70, 10}, {10, 140, 160}, {110, 40, 170}, {30, 150, 50}, {}};
        if(effect == EFFECT_DUCKER)
        {
            // Level of IN 3, and gain reduction. Brightest at 24 dB.
            DrawMeter(Kickflasher::RING_LEFT, press_scene.key(), {48, 196, 196});
            DrawMeter(Kickflasher::RING_RIGHT, press_scene.reduction() / 24.f, {255, 84, 32});
        }
        else
        {
            const ui::Rgb c = kColors[effect];
            hw.SetRing(Kickflasher::RING_LEFT, c.r, c.g, c.b);
            hw.SetRing(Kickflasher::RING_RIGHT, c.r, c.g, c.b);
        }
    }
    if(now.freeze != sl::FreezeState::Off)
        DrawFreezeRing(now);
    hw.UpdateLeds();
}

// The options live in the first sector of the QSPI flash, which the bootloader and firmware
// updates leave alone.
static constexpr uint32_t kOptionsOffset = 0;
static constexpr uint32_t kOptionsMagic  = 0x4B464F31; // KFO1
static int saved_routing = ROUTING_INDIVIDUAL;

static void LoadOptions()
{
    const uint32_t* stored = static_cast<const uint32_t*>(hw.seed.qspi.GetData(kOptionsOffset));
    if(stored[0] == kOptionsMagic && stored[1] < ROUTING_LAST)
        routing = saved_routing = static_cast<int>(stored[1]);
}

// Main loop only: erasing takes a while. Waits until the choice has stood for a second, which
// spares the flash. Firmware built with BOOT_QSPI cannot write there and forgets the choice.
static void SaveOptions()
{
    static int      seen       = saved_routing;
    static uint32_t changed_at = 0;
    const int       now        = routing;
    if(now != seen)
    {
        seen       = now;
        changed_at = System::GetNow();
    }
    if(now == saved_routing || System::GetNow() - changed_at < 1000)
        return;
    saved_routing    = now; // also if it fails: do not try for ever
    uint32_t data[2] = {kOptionsMagic, static_cast<uint32_t>(now)};
    if(hw.seed.qspi.Erase(kOptionsOffset, kOptionsOffset + sizeof(data)) == QSPIHandle::Result::OK)
        hw.seed.qspi.Write(kOptionsOffset, sizeof(data), reinterpret_cast<uint8_t*>(data));
}

int main(void)
{
    hw.Init();
    LoadOptions();
    for(int e = 0; e < EFFECT_LAST; e++)
        for(int i = 0; i < kParamsPerEffect; i++)
            defaults[e][i] = effects[e].param[i].value;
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

    ducker.init(sample_rate);
    delay.init(sample_rate, delay_memory);
    reverb.init(sample_rate, reverb_memory);
    bar_clock.init(sample_rate);
    freeze.init(sample_rate, hw.AudioBlockSize(), freeze_memory, kFreezeFloats);

    PublishParams();

    hw.StartAudio(AudioCallback);

    uint32_t last = System::GetNow();
    while(1)
    {
        uint32_t now = System::GetNow();
        DrawUi((now - last) * 0.001f);
        last = now;
        DrawRings();
        SaveOptions();
        hw.DelayMs(16);
    }
}
