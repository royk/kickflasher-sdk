#include "Reverb.h"

namespace fx {

namespace {

float decaySeconds(float v) { return expMap(v, 0.3f, 20.f); }
float sizeOf(float v) { return lerp(0.25f, 1.f, v); }
float toneHz(float v) { return expMap(v, 800.f, 16000.f); }
float lowCutHz(float v) { return expMap(v, 20.f, 800.f); }

// Mixes the eight lines without changing their energy: a Hadamard matrix. Written out, so that
// everything stays in registers.
inline void mixLines(float* x) {
    const float a0 = x[0] + x[1], a1 = x[0] - x[1], a2 = x[2] + x[3], a3 = x[2] - x[3];
    const float a4 = x[4] + x[5], a5 = x[4] - x[5], a6 = x[6] + x[7], a7 = x[6] - x[7];
    const float b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3;
    const float b4 = a4 + a6, b5 = a5 + a7, b6 = a4 - a6, b7 = a5 - a7;
    constexpr float k = 0.35355339f;
    x[0] = k * (b0 + b4);
    x[1] = k * (b1 + b5);
    x[2] = k * (b2 + b6);
    x[3] = k * (b3 + b7);
    x[4] = k * (b0 - b4);
    x[5] = k * (b1 - b5);
    x[6] = k * (b2 - b6);
    x[7] = k * (b3 - b7);
}

}  // namespace

void Reverb::format(int param, float v, char* text, size_t size) {
    switch (param) {
        case kDecay: {
            const int tenths = rounded(decaySeconds(v) * 10.f);
            std::snprintf(text, size, "%d.%ds", tenths / 10, tenths % 10);
            break;
        }
        case kLevel: formatLevel(v, text, size); break;
        case kTone: std::snprintf(text, size, "%dHz", rounded(toneHz(v))); break;
        case kPreDelay: std::snprintf(text, size, "%dms", rounded(v * kMaxPreDelayMs)); break;
        case kLowCut: std::snprintf(text, size, "%dHz", rounded(lowCutHz(v))); break;
        default: formatPercent(v, text, size);
    }
}

void Reverb::init(float sampleRate, float* memory) {
    sampleRate_ = sampleRate;
    for (int i = 0; i < kParamCount; ++i) param_[i] = kParams[i].value;
    const auto give = [&](DelayLine& line, int size) {
        line.init(memory, size);
        memory += size;
    };
    for (int c = 0; c < 2; ++c) {
        give(pre_[c], preSize(sampleRate));
        for (int i = 0; i < kBlurs; ++i) {
            blurFrames_[c][i] = rounded(framesOf(kBlurMs[c][i], sampleRate));
            give(blur_[c][i], blurSize(kBlurMs[c][i], sampleRate));
        }
    }
    for (int i = 0; i < kLines; ++i) {
        length_[i] = std::round(framesOf(kLineMs[i], sampleRate));
        give(line_[i], lineSize(kLineMs[i], sampleRate));
    }
    slow_.init(0.53f, sampleRate);
    fast_.init(0.91f, sampleRate);
    clear();
}

void Reverb::clear() {
    for (int c = 0; c < 2; ++c) {
        pre_[c].clear();
        for (DelayLine& b : blur_[c]) b.clear();
        low_[c] = 0.f;
    }
    for (int i = 0; i < kLines; ++i) {
        line_[i].clear();
        damp_[i] = 0.f;
    }
    fresh_ = true;
}

void Reverb::process(const float* inL, const float* inR, float* outL, float* outR, size_t size) {
    for (size_t at = 0; at < size; at += kMaxFrames)
        run(inL + at, inR + at, outL + at, outR + at,
            static_cast<int>(std::min<size_t>(kMaxFrames, size - at)));
}

// Pre-delay, low cut and blur of one channel.
void Reverb::feed(int c, const float* in, float* out, float lowCut, float pre, int frames) {
    // Written first, so that it can be as short as nothing.
    pre_[c].write(in, frames);
    pre_[c].read(out, preFrames_ + frames, pre + frames, frames);
    float low = low_[c];
    for (int k = 0; k < frames; ++k) {
        low += lowCut * (out[k] - low);
        out[k] -= low;
    }
    low_[c] = low;
    float old[kMaxFrames], into[kMaxFrames];
    for (int i = 0; i < kBlurs; ++i) {
        blur_[c][i].read(old, blurFrames_[c][i], frames);
        for (int k = 0; k < frames; ++k) {
            const float x = out[k] + 0.6f * old[k];
            into[k] = x;
            out[k] = old[k] - 0.6f * x;
        }
        blur_[c][i].write(into, frames);
    }
}

void Reverb::run(const float* inL, const float* inR, float* outL, float* outR, int frames) {
    const float wantedSize = sizeOf(param_[kSize]);
    const float wantedPre = param_[kPreDelay] * framesOf(kMaxPreDelayMs, sampleRate_);
    const float level = levelGain(param_[kLevel]);
    const float dry = level * dryGain(param_[kMix]), wet = level * wetGain(param_[kMix]);
    const float wobble = param_[kMod] * framesOf(kWobbleMs, sampleRate_);
    const auto lookBack = [&](int i) {
        const float sway[4] = {slow_.sine(), fast_.sine(), slow_.cosine(), fast_.cosine()};
        return length_[i] * size_ + wobble * (1.f + (i < 4 ? sway[i] : -sway[i - 4]));
    };
    if (fresh_) {
        size_ = wantedSize;
        preFrames_ = wantedPre;
        for (int i = 0; i < kLines; ++i) ago_[i] = lookBack(i);
        dry_.snap(dry);
        wet_.snap(wet);
        fresh_ = false;
    }
    dry_.aim(dry, frames);
    wet_.aim(wet, frames);
    const float glide = 1.f - std::exp(-frames / (0.1f * sampleRate_));
    size_ += glide * (wantedSize - size_);
    slow_.advance(frames);
    fast_.advance(frames);

    float fed[2][kMaxFrames];
    const float lowCut = 1.f - std::exp(-6.2831853f * lowCutHz(param_[kLowCut]) / sampleRate_);
    const float pre = preFrames_ + glide * (wantedPre - preFrames_);
    feed(0, inL, fed[0], lowCut, pre, frames);
    feed(1, inR, fed[1], lowCut, pre, frames);
    preFrames_ = pre;

    // Even the shortest line is longer than a block, so all of them can be read before any of
    // them is written.
    float x[kMaxFrames][kLines], block[kMaxFrames];
    const float open = 1.f - std::exp(-6.2831853f * toneHz(param_[kTone]) / sampleRate_);
    // Every line loses 60 dB in the same time, so the longer ones lose more per pass.
    const float perFrame = -6.9077553f / (decaySeconds(param_[kDecay]) * sampleRate_);
    for (int i = 0; i < kLines; ++i) {
        const float ago = lookBack(i);
        line_[i].read(block, ago_[i], ago, frames);
        ago_[i] = ago;
        const float keep = std::exp(perFrame * length_[i] * size_);
        float damp = damp_[i];
        for (int k = 0; k < frames; ++k) {
            damp += open * (block[k] - damp);
            x[k][i] = damp * keep;
        }
        damp_[i] = damp;
    }
    for (int k = 0; k < frames; ++k) {
        // Even lines are heard on the left, odd ones on the right.
        float* const row = x[k];
        const float d = dry_.next(), w = wet_.next();
        outL[k] = d * inL[k] + w * (row[0] - row[2] + row[4] - row[6]);
        outR[k] = d * inR[k] + w * (row[1] - row[3] + row[5] - row[7]);
        mixLines(row);
    }
    for (int i = 0; i < kLines; ++i) {
        for (int k = 0; k < frames; ++k) block[k] = x[k][i] + 0.5f * fed[i & 1][k];
        line_[i].write(block, frames);
    }
}

}  // namespace fx
