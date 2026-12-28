#pragma once
// 2-pole state-variable high-pass (Butterworth, Q = 1/sqrt(2)), topology-preserving transform
// (Zavalishin): stable and click-free when the cutoff moves. 12 dB/oct, no resonant peak.

#include <cmath>

namespace sl::dsp {

class HighPass {
public:
    void setCutoff(float hz, float sampleRate) {
        const float nyq = 0.49f * sampleRate;
        const float f = hz < 1.f ? 1.f : (hz > nyq ? nyq : hz);
        const float g = std::tan(3.14159265f * f / sampleRate);
        a1_ = 1.f / (1.f + g * (g + kK));
        a2_ = g * a1_;
        a3_ = g * a2_;
    }
    void reset() { ic1_ = ic2_ = 0.f; }
    float process(float x) {
        const float v3 = x - ic2_;
        const float v1 = a1_ * ic1_ + a2_ * v3;
        const float v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
        ic1_ = 2.f * v1 - ic1_;
        ic2_ = 2.f * v2 - ic2_;
        return x - kK * v1 - v2;
    }

private:
    static constexpr float kK = 1.41421356f;  // 1/Q
    float a1_ = 1.f, a2_ = 0.f, a3_ = 0.f;
    float ic1_ = 0.f, ic2_ = 0.f;
};

}  // namespace sl::dsp
