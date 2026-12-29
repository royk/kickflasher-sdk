#pragma once
// Stereo reverb: a pre-delay, allpass filters that blur the attack, and eight delay lines that feed
// each other. No hardware access, so it can be tested on a desktop.

#include "DelayLine.h"

namespace fx {

class Reverb {
public:
    // Two screens of four, in the order of the stock firmware's Effect::param. Values are 0..1.
    enum ParamId { kDecay, kSize, kMix, kLevel, kTone, kPreDelay, kLowCut, kMod, kParamCount };
    static constexpr ParamInfo kParams[kParamCount] = {
        {"DECAY", 0.50f}, {"SIZE", 0.60f},   {"MIX", 0.35f},    {"LEVEL", 0.50f},
        {"TONE", 0.60f},  {"PREDLY", 0.10f}, {"LOW CUT", 0.30f}, {"MOD", 0.30f},
    };

    // Writes a parameter's value in real units, such as "2.4s".
    static void format(int param, float value, char* text, size_t size);

    static constexpr size_t requiredFloats(float sampleRate) {
        size_t total = 2 * preSize(sampleRate);
        for (int c = 0; c < 2; ++c)
            for (float ms : kBlurMs[c]) total += blurSize(ms, sampleRate);
        for (float ms : kLineMs) total += lineSize(ms, sampleRate);
        return total;
    }

    void init(float sampleRate, float* memory);

    // Audio callback only.
    void setParam(int param, float value) { param_[param] = value; }
    void clear();  // forget the tail
    // in and out may be the same.
    void process(const float* inL, const float* inR, float* outL, float* outR, size_t size);

private:
    static constexpr int kLines = 8, kBlurs = 3;
    // At full size. No two share a common factor in samples at 48 kHz.
    static constexpr float kLineMs[kLines] = {31.73f, 37.15f, 43.35f, 47.98f,
                                              54.02f, 61.23f, 71.85f, 83.10f};
    static constexpr float kBlurMs[2][kBlurs] = {{4.77f, 7.23f, 11.60f}, {5.02f, 7.90f, 10.85f}};
    static constexpr float kMaxPreDelayMs = 200.f;
    static constexpr float kWobbleMs = 0.35f;

    static constexpr float framesOf(float ms, float sampleRate) { return ms * 0.001f * sampleRate; }
    static constexpr int blurSize(float ms, float sampleRate) {
        return DelayLine::sizeFor(framesOf(ms, sampleRate) + 1.f);
    }
    static constexpr int lineSize(float ms, float sampleRate) {
        return DelayLine::sizeFor(framesOf(ms + 2.f * kWobbleMs, sampleRate) + 1.f);
    }
    static constexpr int preSize(float sampleRate) {
        return DelayLine::sizeFor(framesOf(kMaxPreDelayMs, sampleRate) + kMaxFrames);
    }
    void run(const float* inL, const float* inR, float* outL, float* outR, int frames);
    void feed(int channel, const float* in, float* out, float lowCut, float pre, int frames);

    float sampleRate_ = 48000.f;
    float param_[kParamCount] = {};
    DelayLine pre_[2], blur_[2][kBlurs], line_[kLines];
    int blurFrames_[2][kBlurs] = {};
    float length_[kLines] = {};  // frames at full size
    float ago_[kLines] = {};     // frames each line looks back now
    float damp_[kLines] = {};
    float low_[2] = {};
    Lfo slow_, fast_;
    Ramp dry_, wet_;
    float size_ = 1.f, preFrames_ = 0.f;
    bool fresh_ = true;
};

}  // namespace fx
