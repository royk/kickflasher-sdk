#include "Delay.h"

#include "sl/dsp/SoftLimiter.h"

namespace fx {

namespace {

constexpr float kKnee = 0.7079458f;  // -3 dB

struct Division {
    const char* name;
    float beats;
};
constexpr Division kDivisions[] = {{"1/16", 0.25f}, {"1/8T", 1.f / 3.f}, {"1/8", 0.5f},
                                   {"1/8.", 0.75f}, {"1/4", 1.f},        {"1/4.", 1.5f},
                                   {"1/2", 2.f}};
constexpr int kDivisionCount = sizeof(kDivisions) / sizeof(kDivisions[0]);

const Division& division(float v) {
    return kDivisions[std::min(kDivisionCount - 1, static_cast<int>(v * kDivisionCount))];
}
bool synced(float v) { return v > 0.5f; }
float timeMs(float v) { return expMap(v, 20.f, 1500.f); }
float toneHz(float v) { return expMap(v, 500.f, 14000.f); }

}  // namespace

void Delay::format(int param, float v, float sync, char* text, size_t size) {
    switch (param) {
        case kTime:
            if (synced(sync))
                std::snprintf(text, size, "%s", division(v).name);
            else
                std::snprintf(text, size, "%dms", rounded(timeMs(v)));
            break;
        case kLevel: formatLevel(v, text, size); break;
        case kTone: std::snprintf(text, size, "%dHz", rounded(toneHz(v))); break;
        case kSync: std::snprintf(text, size, "%s", synced(v) ? "TEMPO" : "FREE"); break;
        default: formatPercent(v, text, size);
    }
}

void Delay::init(float sampleRate, float* memory) {
    sampleRate_ = sampleRate;
    for (int i = 0; i < kParamCount; ++i) param_[i] = kParams[i].value;
    const size_t frames = framesFor(sampleRate);
    for (int c = 0; c < 2; ++c) line_[c].init(memory + c * frames, static_cast<int>(frames));
    wobble_.init(0.7f, sampleRate);
    lowCut_ = 1.f - std::exp(-6.2831853f * 60.f / sampleRate);
    clear();
}

void Delay::clear() {
    for (int c = 0; c < 2; ++c) {
        line_[c].clear();
        tone_[c] = low_[c] = 0.f;
    }
    fresh_ = true;
}

float Delay::wantedFrames() const {
    float seconds = timeMs(param_[kTime]) * 0.001f;
    if (synced(param_[kSync])) {
        seconds = division(param_[kTime]).beats * 60.f / std::max(bpm_, 1.f);
        while (seconds > kMaxSeconds) seconds *= 0.5f;  // stays on the beat
    }
    return seconds * sampleRate_;
}

void Delay::process(const float* inL, const float* inR, float* outL, float* outR, size_t size) {
    for (size_t at = 0; at < size; at += kMaxFrames)
        run(inL + at, inR + at, outL + at, outR + at,
            static_cast<int>(std::min<size_t>(kMaxFrames, size - at)));
}

void Delay::run(const float* inL, const float* inR, float* outL, float* outR, int frames) {
    // A noisy knob must not bend the repeats.
    const float wanted = wantedFrames();
    if (std::fabs(wanted - target_) > 0.004f * target_ || synced(param_[kSync])) target_ = wanted;
    const float level = levelGain(param_[kLevel]);
    const float dry = level * dryGain(param_[kMix]), wet = level * wetGain(param_[kMix]);
    const float wobble = param_[kMod] * param_[kMod] * kMaxWobble * sampleRate_;
    if (fresh_) {
        time_ = target_ = wanted;
        ago_ = time_ + wobble * (1.f + wobble_.sine());
        dry_.snap(dry);
        wet_.snap(wet);
        fresh_ = false;
    }
    dry_.aim(dry, frames);
    wet_.aim(wet, frames);
    time_ += (1.f - std::exp(-frames / (0.08f * sampleRate_))) * (target_ - time_);
    wobble_.advance(frames);
    const float ago = time_ + wobble * (1.f + wobble_.sine());

    const float toneCoef = 1.f - std::exp(-6.2831853f * toneHz(param_[kTone]) / sampleRate_);
    float echo[2][kMaxFrames];
    for (int c = 0; c < 2; ++c) {
        line_[c].read(echo[c], ago_, ago, frames);
        float tone = tone_[c], low = low_[c];
        for (int k = 0; k < frames; ++k) {
            tone += toneCoef * (echo[c][k] - tone);
            low += lowCut_ * (tone - low);
            echo[c][k] = tone - low;
        }
        tone_[c] = tone;
        low_[c] = low;
    }
    ago_ = ago;

    // Ping-pong: everything goes in on the left, and each repeat changes sides.
    const float ping = param_[kPing];
    const float stay = param_[kRepeats] * (1.f - ping), cross = param_[kRepeats] * ping;
    float to[2][kMaxFrames];
    for (int k = 0; k < frames; ++k) {
        const float l = inL[k], r = inR[k], a = echo[0][k], b = echo[1][k];
        to[0][k] = sl::dsp::softLimit(lerp(l, 0.5f * (l + r), ping) + stay * a + cross * b, kKnee);
        to[1][k] = sl::dsp::softLimit(r * (1.f - ping) + stay * b + cross * a, kKnee);
        const float d = dry_.next(), w = wet_.next();
        outL[k] = d * l + w * a;
        outR[k] = d * r + w * b;
    }
    for (int c = 0; c < 2; ++c) line_[c].write(to[c], frames);
}

}  // namespace fx
