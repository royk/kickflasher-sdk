#pragma once
// One-pole parameter smoother to avoid zipper noise. Header-only, allocation-free.

#include <cmath>

namespace sl::dsp {

class Smoother {
public:
    void prepare(float sampleRate, float timeMs) {
        const float samples = sampleRate * timeMs * 0.001f;
        coeff_ = samples > 1.f ? 1.f - std::exp(-1.f / samples) : 1.f;
    }
    void setTarget(float t) { target_ = t; }
    void snap(float v) { target_ = current_ = v; }
    float next() {
        const float diff = target_ - current_;
        // In float, coeff*diff rounds to zero once diff ~ ulp/coeff, so the one-pole would
        // stall just short of the target. Snap instead.
        if (std::fabs(diff) < 1e-5f) current_ = target_;
        else current_ += coeff_ * diff;
        return current_;
    }
    float current() const { return current_; }

private:
    float coeff_ = 1.f;
    float target_ = 0.f;
    float current_ = 0.f;
};

}  // namespace sl::dsp
