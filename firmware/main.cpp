// Stock Kickflasher firmware: Drive, Tremolo and Ducker, followed by Freeze.
// Knobs edit the four parameters on the current screen.
// Left two buttons change effect. Right two buttons change screen.
// The SDK turns holding both footswitches for 1.5 s into update mode.
#include <cmath>
#include <cstdio>
#include "daisysp.h"
#include "BarClock.h"
#include "Ducker.h"
#include "FreezeScene.h"
#include "PressScene.h"
#include "kickflasher.h"
#include "sl/FreezeLed.h"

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
    EFFECT_DUCKER,
    EFFECT_FREEZE,
    EFFECT_LAST
};

enum
{
    kParamsPerEffect = 8,
    kScreenCount     = 2
};

static constexpr float kCatchWindow = 0.03f;
static constexpr float kKnobMoved   = 0.01f;
static constexpr float kTapHoldMs   = 800.f;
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
      {"FADE OUT", 0.00f},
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

static int  effect_index = 0;
static int  screen_index = 0;
static bool bypass       = false;
static bool caught[Kickflasher::KNOB_LAST];
static float last_knob[Kickflasher::KNOB_LAST];
static float knob_at_change[Kickflasher::KNOB_LAST];

static Overdrive drive_l, drive_r;
static OnePole   hp_l, hp_r, tone_l, tone_r;
static Oscillator lfo;
static OnePole    lfo_smooth;
static duck::Ducker   ducker;
static ui::PressScene press_scene;

// Comes after the other effects and keeps running whichever is on the screen.
static sl::Engine      freeze;
static BarClock        bar_clock;
static ui::FreezeScene freeze_scene;
static HeardTape       heard;
static bool            dry_in    = false;
static bool            tap_ready = false; // the hold that starts tapping has been let go
static int             sound_effect = EFFECT_DRIVE; // the effect in front of the freeze
static volatile float  freeze_input = 0.f;
// Most of the SDRAM. The codec may run slightly fast.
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
    {
        caught[i]         = false;
        knob_at_change[i] = last_knob[i];
    }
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
    p_mix    = (sound_effect == EFFECT_DRIVE) ? d[2].value : t[2].value;
    p_level  = (sound_effect == EFFECT_DRIVE) ? d[3].value : t[3].value;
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
    p_effect = sound_effect;
    p_bypass = bypass;

    for(int i = 0; i < kParamsPerEffect; i++)
        ducker.setParam(i, effects[EFFECT_DUCKER].param[i].value);
    ducker.setBypass(bypass);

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
    return Lerpf(in, wet, p_mix) * p_level;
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

// Runs in the audio callback, every millisecond: a switch needs eight readings to
// debounce, and drawing the screen takes far longer than that.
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
    // The freeze screen shows the freeze, but the effect before it keeps sounding.
    if(effect_index != EFFECT_FREEZE)
        sound_effect = effect_index;

    if(effect_index == EFFECT_FREEZE || bar_clock.tapping())
        HandleDryInSwitch();
    else if(hw.footswitch1.RisingEdge())
        bypass = !bypass;
    if(hw.footswitch2.RisingEdge())
        freeze.press(sl::ParamId::Freeze);

    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        float knob  = hw.GetKnobValue(static_cast<Kickflasher::Knob>(i));
        Param& slot = ScreenParam(i);
        if(&slot == &effects[EFFECT_FREEZE].param[kTempoParam] && bar_clock.synced())
        {
            caught[i]    = false;
            last_knob[i] = knob;
            continue;
        }
        // Lengths and tempo must not change until somebody turns the knob.
        const bool untouched = effect_index == EFFECT_FREEZE && !caught[i]
                               && fabsf(knob - knob_at_change[i]) < kKnobMoved;
        // Take over when the knob comes near the stored value or jumps past it.
        if(!untouched
           && (fabsf(knob - slot.value) <= kCatchWindow
               || (knob - slot.value) * (last_knob[i] - slot.value) < 0.f))
            caught[i] = true;
        if(caught[i])
        {
            slot.value = knob;
            if(&slot == &effects[EFFECT_FREEZE].param[kTempoParam])
                bar_clock.setFromKnob(knob);
        }
        last_knob[i] = knob;
    }

    PublishParams();
}

static void ProcessEffect(AudioHandle::InputBuffer  in,
                          AudioHandle::OutputBuffer out,
                          size_t                    size)
{
    // The ducker fades its own bypass and keeps its picture moving.
    if(p_effect == EFFECT_DUCKER)
    {
        float key[48];
        for(size_t i = 0; i < size; i++)
            key[i] = hw.GetSidechain(i);
        ducker.process(in[0], in[1], key, out[0], out[1], size);
        return;
    }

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
    // The Tempo knob takes over from the last tempo when the clock has gone.
    static bool synced = false;
    if(bar_clock.synced())
        effects[EFFECT_FREEZE].param[kTempoParam].value
            = Clampf(BarClock::valueOf(bar_clock.bpm()), 0.f, 1.f);
    else if(synced)
        UncatchKnobs();
    synced = bar_clock.synced();
}

static void ProcessFreeze(AudioHandle::OutputBuffer io, size_t size)
{
    float peak = 0.f;
    for(size_t i = 0; i < size; i++)
        peak = fmaxf(peak, fmaxf(fabsf(io[0][i]), fabsf(io[1][i])));
    freeze_input = fmaxf(peak, freeze_input * 0.99f);

    sl::ProcessContext time;
    if(bar_clock.advance(size, time))
    {
        effects[EFFECT_FREEZE].param[kTempoParam].value = BarClock::valueOf(bar_clock.bpm());
        UncatchKnobs();
    }
    freeze.process(io, io, size, time);
    if(time.playing) // as the engine does
        heard.add(io[0], io[1], size);
}

void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    hw.ProcessAllControls();
    HandleMidi();
    HandleControls();
    ProcessEffect(in, out, size);
    ProcessFreeze(out, size);
}

static void FormatFreezeParam(int index, float value, char* text, size_t size)
{
    static const char* const kFades[] = {"1 BEAT", "4 BARS", "8 BARS"};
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

static void DrawFreeze(float dt)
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
        panel.knobs.knob[i]   = last_knob[i];
        panel.knobs.caught[i] = caught[i];
        FormatFreezeParam(index, slot.value, panel.text[i], sizeof(panel.text[i]));
    }
    panel.source     = bypass ? "CLEAN" : effects[sound_effect].name;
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
    ui::Canvas canvas(hw.display.Framebuffer());
    freeze_scene.draw(canvas, freeze);
    hw.display.Update();
}

static void DrawDucker(float dt)
{
    ui::PanelState panel;
    panel.screen = screen_index;
    panel.bypass = bypass;
    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        panel.value[i]  = effects[EFFECT_DUCKER].param[panel.screen * 4 + i].value;
        panel.knob[i]   = last_knob[i];
        panel.caught[i] = caught[i];
    }
    press_scene.update(dt, ducker, panel,
                       duck::thresholdDb(effects[EFFECT_DUCKER].param[duck::kThresh].value));
    ui::Canvas canvas(hw.display.Framebuffer());
    press_scene.draw(canvas);
    hw.display.Update();
}

static void DrawUi(float dt)
{
    // The controls can change at any moment. Draw one frame from one state.
    const int effect = effect_index;
    const int page   = screen_index;
    if(effect == EFFECT_DUCKER)
    {
        DrawDucker(dt);
        return;
    }
    if(effect == EFFECT_FREEZE)
    {
        DrawFreeze(dt);
        return;
    }

    char line[24];
    hw.display.Fill(kBg);

    hw.display.WriteString(12, 10, effects[effect].name, Font_11x18, kAmber, kBg);
    snprintf(line, sizeof(line), "%d/%d", page + 1, kScreenCount);
    hw.display.WriteString(250, 14, line, Font_7x10, kFg, kBg);
    hw.display.WriteString(12, 36, bypass ? "BYPASS" : "ON", Font_7x10, bypass ? kDim : kCyan, kBg);

    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
    {
        Param& slot = effects[effect].param[page * 4 + i];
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

// The right footswitch freezes on every screen, so its ring always tells.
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
    hw.ClearLeds();
    if(effect_index == EFFECT_FREEZE)
    {
        if(dry_in)
            DrawLoopRing(Kickflasher::RING_LEFT, now.odHeadFrac, {60, 18, 4}, {255, 100, 30});
        else
            DrawLoopRing(Kickflasher::RING_LEFT, now.odHeadFrac, {0, 0, 0}, {30, 130, 130});
        DrawFreezeRing(now);
        hw.UpdateLeds();
        return;
    }
    if(!bypass)
    {
        if(effect_index == EFFECT_DUCKER)
        {
            // Level of IN 3, and gain reduction. Brightest at 24 dB.
            DrawMeter(Kickflasher::RING_LEFT, press_scene.key(), {48, 196, 196});
            DrawMeter(Kickflasher::RING_RIGHT, press_scene.reduction() / 24.f, {255, 84, 32});
        }
        else if(effect_index == EFFECT_DRIVE)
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
    if(now.freeze != sl::FreezeState::Off)
        DrawFreezeRing(now);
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

    ducker.init(sample_rate);
    bar_clock.init(sample_rate);
    freeze.init(sample_rate, hw.AudioBlockSize(), freeze_memory, kFreezeFloats);

    // Read the knobs once first. Otherwise they seem to turn up from zero and
    // catch every value they pass.
    hw.DelayMs(5);
    hw.ProcessAnalogControls();
    for(int i = 0; i < Kickflasher::KNOB_LAST; i++)
        last_knob[i] = hw.GetKnobValue(static_cast<Kickflasher::Knob>(i));

    UncatchKnobs();
    PublishParams();

    hw.StartAudio(AudioCallback);

    uint32_t last = System::GetNow();
    while(1)
    {
        uint32_t now = System::GetNow();
        DrawUi((now - last) * 0.001f);
        last = now;
        DrawRings();
        hw.DelayMs(16);
    }
}
