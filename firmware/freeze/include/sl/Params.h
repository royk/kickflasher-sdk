#pragma once
// Single source of truth for every user-facing parameter.
// Both the plugin adapter (DPF) and the Daisy adapter enumerate this table,
// so adding a parameter here exposes it on every platform.

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sl {

enum class ParamKind : uint8_t {
    Continuous,  // plain float in [min, max]
    Choice,      // integer index in [0, max]; labels[] has max+1 entries
    Button,      // momentary press; any change of value counts as one press
    Toggle,      // on/off, 0 or 1
};

enum class ParamId : uint32_t {
    Freeze = 0,
    FreezeLength,
    Transition,
    OverdubLength,
    OverdubDryIn,
    OverdubAmount,
    BufferBlend,
    OverdubHighPass,
    Limiter,
    // Add new parameters above this line. Index == host automation id.
    Count
};

constexpr std::size_t kParamCount = static_cast<std::size_t>(ParamId::Count);

struct ParamInfo {
    const char* symbol;  // stable machine id (no spaces), used for state/automation
    const char* name;    // display name
    const char* unit;
    ParamKind kind;
    float min;
    float max;
    float def;
    const char* const* labels;  // Choice only
    bool logScale = false;      // Continuous only: knobs/automation move logarithmically (min > 0)
};

// --- Choice tables (values in bars) -------------------------------------------
// Freeze captures the last N bars heard. Capacity is kMaxLoopSeconds (8 bars down to 60 BPM).
inline constexpr const char* kFreezeLengthLabels[] = {"1 bar", "2 bars", "4 bars", "8 bars"};
inline constexpr double kFreezeLengthBars[] = {1.0, 2.0, 4.0, 8.0};
constexpr int kNumFreezeLengths = 4;

// How freeze transitions sound (the Hothouse's 3-way toggle):
//   Dancefloor: everything switches on the bar; a release fades the freeze over one beat.
//   Ambient: freeze in/out crossfades with the dry signal over 1, 4 or 8 bars.
enum class Transition : uint8_t { Dancefloor = 0, Ambient1Bar, Ambient4Bars, Ambient8Bars };
inline constexpr const char* kTransitionLabels[] = {"Dancefloor", "Ambient 1 bar", "Ambient 4 bars",
                                                     "Ambient 8 bars"};
constexpr int kNumTransitions = 4;

// Overdub looper length (bars).
inline constexpr const char* kOverdubLengthLabels[] = {"1/32", "1/16", "1/8", "1/4", "1/3",
                                                       "1/2",  "3/4",  "1",   "2",   "4"};
inline constexpr double kOverdubLengthBars[] = {1.0 / 32, 1.0 / 16, 1.0 / 8, 1.0 / 4, 1.0 / 3,
                                                1.0 / 2,  3.0 / 4,  1.0,     2.0,     4.0};
constexpr int kNumOverdubLengths = 10;

// Order MUST match ParamId.
inline constexpr ParamInfo kParamInfo[kParamCount] = {
    // Freeze: press to capture the last Freeze Length bars (engages on the next bar), press again
    // to release it (on the next bar). While frozen the dry signal is muted from the output (it
    // still feeds the overdub); Transition sets how both changes sound.
    {"freeze", "Freeze", "", ParamKind::Button, 0.f, 1.f, 0.f, nullptr},
    {"freeze_length", "Freeze Length", "", ParamKind::Choice, 0.f, kNumFreezeLengths - 1, 2.f,
     kFreezeLengthLabels},
    {"transition", "Transition", "", ParamKind::Choice, 0.f, kNumTransitions - 1, 0.f, kTransitionLabels},
    // Overdub looper. Dry In defaults off so inserting the plugin never adds an echo.
    {"overdub_length", "Overdub Length", "", ParamKind::Choice, 0.f, kNumOverdubLengths - 1, 7.f,
     kOverdubLengthLabels},
    {"overdub_dry_in", "Overdub Dry In", "", ParamKind::Toggle, 0.f, 1.f, 0.f, nullptr},
    {"overdub_amount", "Overdub Amount", "", ParamKind::Continuous, 0.f, 1.f, 0.5f, nullptr},
    {"buffer_blend", "Buffer Blend", "", ParamKind::Continuous, 0.f, 1.f, 1.f, nullptr},
    // High-pass on the overdub output (what is heard). Non-destructive: the buffer keeps its
    // lows, so turning it down brings them back. The minimum is "off": bypassed, bit-exact.
    {"overdub_hp", "Overdub HP", "Hz", ParamKind::Continuous, 20.f, 2000.f, 20.f, nullptr, true},
    // 0 dB soft limiter on the final sum (dry + overdub + freeze).
    {"limiter", "Limiter", "", ParamKind::Toggle, 0.f, 1.f, 1.f, nullptr},
};
constexpr float kOverdubHpOffHz = 20.5f;  // at or below: bypassed

constexpr const ParamInfo& paramInfo(ParamId id) { return kParamInfo[static_cast<std::size_t>(id)]; }

constexpr float clampParam(ParamId id, float v) {
    const ParamInfo& p = paramInfo(id);
    return v < p.min ? p.min : (v > p.max ? p.max : v);
}

// Map a 0..1 control (Daisy knob, GUI knob, normalized automation) to the plain range.
// Choice parameters are rounded to the nearest index; log-scaled ones move exponentially.
inline float fromNormalized(ParamId id, float n) {
    const ParamInfo& p = paramInfo(id);
    const float c = n < 0.f ? 0.f : (n > 1.f ? 1.f : n);
    if (p.logScale) return p.min * std::pow(p.max / p.min, c);
    const float v = p.min + c * (p.max - p.min);
    return p.kind == ParamKind::Continuous ? v : static_cast<float>(static_cast<int>(v + 0.5f));
}

inline float toNormalized(ParamId id, float v) {
    const ParamInfo& p = paramInfo(id);
    const float c = clampParam(id, v);
    if (p.logScale) return std::log(c / p.min) / std::log(p.max / p.min);
    return (c - p.min) / (p.max - p.min);
}

constexpr int choiceIndex(ParamId id, float v) {
    const int i = static_cast<int>(clampParam(id, v) + 0.5f);
    return i;
}

}  // namespace sl
