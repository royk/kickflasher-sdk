#include "Ducker.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace duck {

namespace {

constexpr int kStep = 8;         // samples per gain computation; the gain is interpolated between
constexpr float kKnee = 6.f;     // dB
constexpr float kFall = 0.010f;  // seconds, bridges the gaps between the half waves of a low note

float expMap(float v, float lo, float hi) { return lo * std::pow(hi / lo, v); }

float attackMs(float v) { return expMap(v, 0.3f, 80.f); }
float releaseMs(float v) { return expMap(v, 20.f, 1500.f); }
float holdMs(float v) { return 250.f * v * v; }
float rangeDb(float v) { return 48.f * v; }
float ratio(float v) { return expMap(std::min(v / 0.97f, 1.f), 1.f, 20.f); }
bool limits(float v) { return v > 0.97f; }
float levelDb(float v) { return v >= 0.5f ? (v - 0.5f) * 24.f : (v - 0.5f) * 80.f; }

// KEY: the middle hears everything, to the left only the lows, to the right only the highs.
int keyMode(float v) { return v < 0.45f ? -1 : (v > 0.55f ? 1 : 0); }
float keyHz(float v) {
    return v < 0.5f ? expMap(v / 0.45f, 60.f, 5000.f) : expMap((v - 0.55f) / 0.45f, 60.f, 5000.f);
}

int rounded(float v) { return static_cast<int>(std::lround(v)); }

// "1.2ms" below ten, "12ms" above. Integers only: printing floats would cost 10 KB of flash.
void formatMs(float ms, char* text, size_t size) {
    const int tenths = rounded(ms * 10.f);
    if (tenths < 100)
        std::snprintf(text, size, "%d.%dms", tenths / 10, tenths % 10);
    else
        std::snprintf(text, size, "%dms", rounded(ms));
}

}  // namespace

float thresholdDb(float v) { return -60.f + 60.f * v; }

void format(int param, float v, char* text, size_t size) {
    switch (param) {
        case kThresh: std::snprintf(text, size, "%ddB", rounded(thresholdDb(v))); break;
        case kRatio: {
            const int tenths = rounded(ratio(v) * 10.f);
            if (limits(v))
                std::snprintf(text, size, "LIMIT");
            else
                std::snprintf(text, size, "%d.%d:1", tenths / 10, tenths % 10);
            break;
        }
        case kAttack: formatMs(attackMs(v), text, size); break;
        case kRelease: formatMs(releaseMs(v), text, size); break;
        case kRange: std::snprintf(text, size, "%ddB", -rounded(rangeDb(v))); break;
        case kHold: formatMs(holdMs(v), text, size); break;
        case kKey:
            if (keyMode(v) == 0)
                std::snprintf(text, size, "FULL");
            else
                std::snprintf(text, size, "%c%d", keyMode(v) < 0 ? '<' : '>', rounded(keyHz(v)));
            break;
        case kLevel:
            if (v <= 0.f)
                std::snprintf(text, size, "OFF");
            else
                std::snprintf(text, size, "%+ddB", rounded(levelDb(v)));
            break;
        default: text[0] = 0;
    }
}

void Ducker::init(float sampleRate) {
    sampleRate_ = sampleRate;
    for (int i = 0; i < kParamCount; ++i) param_[i] = kParams[i].value;
    dirty_ = true;
}

void Ducker::setParam(int param, float value) {
    value = std::clamp(value, 0.f, 1.f);
    if (param_[param] == value) return;
    param_[param] = value;
    dirty_ = true;
}

void Ducker::updateCoefficients() {
    dirty_ = false;
    const float steps = sampleRate_ / kStep;
    auto smoothing = [&](float ms) { return 1.f - std::exp(-1000.f / (ms * steps)); };
    threshold_ = thresholdDb(param_[kThresh]);
    slope_ = limits(param_[kRatio]) ? 1.f : 1.f - 1.f / ratio(param_[kRatio]);
    range_ = rangeDb(param_[kRange]);
    level_ = param_[kLevel] <= 0.f ? 0.f : std::pow(10.f, levelDb(param_[kLevel]) / 20.f);
    attack_ = smoothing(attackMs(param_[kAttack]));
    release_ = smoothing(releaseMs(param_[kRelease]));
    fall_ = smoothing(kFall * 1000.f);
    holdSamples_ = static_cast<int>(holdMs(param_[kHold]) * 0.001f * sampleRate_);
    keyMode_ = keyMode(param_[kKey]);
    if (keyMode_ != 0)
        keyCoef_ = 1.f - std::exp(-6.2831853f * keyHz(param_[kKey]) / sampleRate_);
}

// Two one-pole stages, 12 dB per octave.
float Ducker::filterKey(float x) {
    if (keyMode_ == 0) return x;
    lp1_ += keyCoef_ * (x - lp1_);
    if (keyMode_ < 0) {
        lp2_ += keyCoef_ * (lp1_ - lp2_);
        return lp2_;
    }
    const float high = x - lp1_;
    lp2_ += keyCoef_ * (high - lp2_);
    return high - lp2_;
}

float Ducker::targetReduction() const {
    if (bypass_) return 0.f;
    const float over = 20.f * std::log10(envelope_ + 1e-6f) - threshold_;
    float knee = 0.f;
    if (over >= kKnee / 2)
        knee = over;
    else if (over > -kKnee / 2)
        knee = (over + kKnee / 2) * (over + kKnee / 2) / (2.f * kKnee);
    return std::min(knee * slope_, range_);
}

void Ducker::process(const float* inL, const float* inR, const float* key, float* outL,
                     float* outR, size_t size) {
    if (dirty_) updateCoefficients();
    uint32_t clock = samples_.load(std::memory_order_relaxed);

    for (size_t at = 0; at < size; at += kStep) {
        const int n = static_cast<int>(std::min<size_t>(kStep, size - at));

        float peak = 0.f;
        for (int i = 0; i < n; ++i) peak = std::max(peak, std::fabs(filterKey(key[at + i])));
        if (peak > envelope_)
            envelope_ = peak;
        else
            envelope_ += fall_ * (peak - envelope_);

        const float target = targetReduction();
        if (target >= reduction_) {
            if (target > 0.f) holdLeft_ = holdSamples_;
            reduction_ += attack_ * (target - reduction_);
        } else if (holdLeft_ > 0 && !bypass_) {
            holdLeft_ -= n;
        } else {
            reduction_ += release_ * (target - reduction_);
        }

        // Bypass fades over a few ms instead of clicking.
        float goal = std::pow(10.f, -reduction_ / 20.f) * level_;
        if (bypass_) goal = gain_ + 0.05f * (1.f - gain_);
        const float slope = (goal - gain_) / n;
        for (int i = 0; i < n; ++i) {
            const float l = inL[at + i], r = inR[at + i];
            slicePeak_ = std::max(slicePeak_, std::max(std::fabs(l), std::fabs(r)));
            gain_ += slope;
            outL[at + i] = l * gain_;
            outR[at + i] = r * gain_;
        }
        gain_ = goal;

        const uint32_t slice = clock / kSliceSamples;
        slices_[slice % kSlices].store(slicePeak_, std::memory_order_relaxed);
        clock += n;
        if (clock / kSliceSamples != slice) slicePeak_ = 0.f;
    }
    samples_.store(clock, std::memory_order_release);
    keyDb_.store(20.f * std::log10(envelope_ + 1e-5f), std::memory_order_relaxed);
    shownReduction_.store(reduction_, std::memory_order_relaxed);
}

}  // namespace duck
