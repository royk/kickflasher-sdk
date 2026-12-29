#pragma once
// Parts shared by the delay and the reverb. No hardware access, so they can be tested on a desktop.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

namespace fx {

struct ParamInfo {
    const char* name;
    float value;  // default
};

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float expMap(float v, float lo, float hi) { return lo * std::pow(hi / lo, v); }
inline int rounded(float v) { return static_cast<int>(std::lround(v)); }

// The middle leaves the level alone, the right end adds 12 dB.
inline float levelGain(float v) { return 4.f * v * v; }

// Up to the middle, the dry sound stays as it is and the effect comes in. Then the dry sound goes.
inline float dryGain(float mix) { return std::min(1.f, 2.f - 2.f * mix); }
inline float wetGain(float mix) { return std::min(1.f, 2.f * mix); }

inline void formatPercent(float v, char* text, size_t size) {
    std::snprintf(text, size, "%d%%", rounded(v * 100.f));
}
inline void formatLevel(float v, char* text, size_t size) {
    if (v < 0.01f)
        std::snprintf(text, size, "OFF");
    else
        std::snprintf(text, size, "%+ddB", rounded(20.f * std::log10(levelGain(v))));
}

// A gain that moves to its new value over one block, so that a knob makes no steps.
class Ramp {
public:
    void aim(float target, size_t frames) { step_ = (target - now_) / static_cast<float>(frames); }
    void snap(float value) { now_ = value; step_ = 0.f; }
    float next() { return now_ += step_; }

private:
    float now_ = 0.f, step_ = 0.f;
};

// A slow sine and cosine, advanced once per block.
class Lfo {
public:
    void init(float hz, float sampleRate) {
        rate_ = 6.2831853f * hz / sampleRate;
        sin_ = 0.f;
        cos_ = 1.f;
    }
    void advance(size_t frames) {
        const float step = rate_ * static_cast<float>(frames);
        sin_ += step * cos_;
        cos_ -= step * sin_;
    }
    float sine() const { return sin_; }
    float cosine() const { return cos_; }

private:
    float rate_ = 0.f, sin_ = 0.f, cos_ = 1.f;
};

constexpr int kMaxFrames = 48;  // the longest run a DelayLine reads or writes at once

// Reads and writes whole blocks: short loops cost far less than going from line to line for every
// sample. The memory needs no clearing, neither at the start nor later: what was not written since
// clear() reads as silence. Clearing it for real would take longer than an audio block.
class DelayLine {
public:
    // How much memory a line needs that can look back this far: a power of two.
    static constexpr int sizeFor(float frames) {
        int size = 64;
        while (static_cast<float>(size) < frames + kMaxFrames + 2) size *= 2;
        return size;
    }
    void init(float* memory, int size) {
        memory_ = memory;
        mask_ = size - 1;
        clear();
    }
    void clear() { at_ = filled_ = 0; }
    void write(const float* in, int frames) {
        for (int k = 0; k < frames; ++k) memory_[(at_ + k) & mask_] = in[k];
        at_ = (at_ + frames) & mask_;
        filled_ = std::min(filled_ + frames, mask_ + 1);
    }
    // The next block as it was `from` frames ago, or `to` frames ago at its end. Both must be
    // more than the length of the block, as that has not been written yet.
    void read(float* out, float from, float to, int frames) const {
        const float step = (to - from) / static_cast<float>(frames);
        const int silent = silentFrames(std::max(from, to), frames);
        for (int k = 0; k < silent; ++k) out[k] = 0.f;
        // Whole frames and the rest are counted apart, which needs no conversion per sample.
        const float ago = from + step * static_cast<float>(silent);
        int whole = static_cast<int>(ago);
        float part = ago - static_cast<float>(whole);
        const float floored = std::floor(step);
        const int wholeStep = static_cast<int>(floored);
        const float partStep = step - floored;
        const float* const memory = memory_;
        const int mask = mask_;
        for (int k = silent; k < frames; ++k) {
            const int i = at_ + k - whole;
            const float a = memory[i & mask], b = memory[(i - 1) & mask];
            out[k] = a + (b - a) * part;
            whole += wholeStep;
            part += partStep;
            if (part >= 1.f) {
                part -= 1.f;
                ++whole;
            }
        }
    }
    void read(float* out, int ago, int frames) const {
        const int silent = silentFrames(static_cast<float>(ago), frames);
        for (int k = 0; k < silent; ++k) out[k] = 0.f;
        for (int k = silent; k < frames; ++k) out[k] = memory_[(at_ + k - ago) & mask_];
    }

private:
    // How many frames of a block still lie before the first one written.
    int silentFrames(float ago, int frames) const {
        return std::max(0, std::min(frames, static_cast<int>(ago) + 1 - filled_));
    }

    float* memory_ = nullptr;
    int mask_ = 0, at_ = 0, filled_ = 0;
};

}  // namespace fx
