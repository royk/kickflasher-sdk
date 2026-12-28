#pragma once
// Ducking compressor: the level of a key signal (IN 3) turns the main signal down. No hardware
// access, so it can be tested on a desktop.

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace duck {

// Two screens of four, in the order of the stock firmware's Effect::param. Values are 0..1.
enum ParamId { kThresh, kRatio, kAttack, kRelease, kRange, kHold, kKey, kLevel, kParamCount };

struct ParamInfo {
    const char* name;
    float value;  // default
};
constexpr ParamInfo kParams[kParamCount] = {
    {"THRESH", 0.50f}, {"RATIO", 0.70f}, {"ATTACK", 0.35f}, {"RELEASE", 0.50f},
    {"RANGE", 0.50f},  {"HOLD", 0.10f},  {"KEY", 0.50f},    {"LEVEL", 0.50f},
};

// Writes a parameter's value in real units, such as "-30dB" or "180ms".
void format(int param, float value, char* text, size_t size);

float thresholdDb(float value);

class Ducker {
public:
    // What passed through in one 25 ms slice of time, for the picture.
    static constexpr int kSlices = 128;
    static constexpr int kSliceSamples = 1200;

    void init(float sampleRate);

    // Audio callback only.
    void setParam(int param, float value);
    void setBypass(bool on) { bypass_ = on; }
    void process(const float* inL, const float* inR, const float* key, float* outL, float* outR,
                 size_t size);

    // Any thread.
    float keyDb() const { return keyDb_.load(std::memory_order_relaxed); }
    float reductionDb() const { return shownReduction_.load(std::memory_order_relaxed); }
    uint32_t samples() const { return samples_.load(std::memory_order_acquire); }
    // Peak input level of slice n. Slices are numbered by samples() / kSliceSamples.
    float slice(uint32_t n) const { return slices_[n % kSlices].load(std::memory_order_relaxed); }

private:
    void updateCoefficients();
    float filterKey(float x);
    float targetReduction() const;

    float sampleRate_ = 48000.f;
    float param_[kParamCount] = {};
    bool dirty_ = true;
    bool bypass_ = false;

    float threshold_ = 0.f, slope_ = 0.f, range_ = 0.f, level_ = 1.f;
    float attack_ = 1.f, release_ = 1.f, fall_ = 0.f;
    int holdSamples_ = 0;
    int keyMode_ = 0;  // -1 low-pass, 0 full, 1 high-pass
    float keyCoef_ = 0.f;

    float lp1_ = 0.f, lp2_ = 0.f;
    float envelope_ = 0.f;
    float reduction_ = 0.f;  // dB, positive
    int holdLeft_ = 0;
    float gain_ = 1.f;
    float slicePeak_ = 0.f;

    std::atomic<float> keyDb_{-100.f};
    std::atomic<float> shownReduction_{0.f};
    std::atomic<uint32_t> samples_{0};
    std::atomic<float> slices_[kSlices] = {};
};

}  // namespace duck
