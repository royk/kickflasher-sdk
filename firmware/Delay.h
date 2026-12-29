#pragma once
// Stereo delay with filtered repeats, a wobble like that of a tape, ping-pong, and a time that can
// follow the tempo. No hardware access, so it can be tested on a desktop.

#include "DelayLine.h"

namespace fx {

class Delay {
public:
    // Two screens of four, in the order of the stock firmware's Effect::param. Values are 0..1.
    enum ParamId { kTime, kRepeats, kMix, kLevel, kTone, kSync, kMod, kPing, kParamCount };
    static constexpr ParamInfo kParams[kParamCount] = {
        {"TIME", 0.70f}, {"REPEATS", 0.35f}, {"MIX", 0.35f}, {"LEVEL", 0.50f},
        {"TONE", 0.60f}, {"SYNC", 0.00f},    {"MOD", 0.15f}, {"PING", 0.00f},
    };

    // Writes a parameter's value in real units, such as "380ms" or "1/8". TIME needs to know SYNC.
    static void format(int param, float value, float sync, char* text, size_t size);

    static constexpr size_t requiredFloats(float sampleRate) { return 2 * framesFor(sampleRate); }

    void init(float sampleRate, float* memory);

    // Audio callback only.
    void setParam(int param, float value) { param_[param] = value; }
    void setTempo(float bpm) { bpm_ = bpm; }
    void clear();  // forget the repeats
    // in and out may be the same.
    void process(const float* inL, const float* inR, float* outL, float* outR, size_t size);

private:
    static constexpr float kMaxSeconds = 2.f;
    static constexpr float kMaxWobble = 0.003f;  // seconds
    static constexpr size_t framesFor(float sampleRate) {
        return DelayLine::sizeFor(sampleRate * (kMaxSeconds + 2.f * kMaxWobble));
    }
    float wantedFrames() const;
    void run(const float* inL, const float* inR, float* outL, float* outR, int frames);

    float sampleRate_ = 48000.f;
    float param_[kParamCount] = {};
    float bpm_ = 120.f;
    DelayLine line_[2];
    Lfo wobble_;
    Ramp dry_, wet_;
    float target_ = 0.f, time_ = 0.f, ago_ = 0.f;  // frames
    float lowCut_ = 0.f;
    float tone_[2] = {}, low_[2] = {};
    bool fresh_ = true;
};

}  // namespace fx
