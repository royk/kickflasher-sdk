#pragma once
// Overdub looper: an ongoing loop recorded additively over itself.
//
//   out    = loop[head]                       (previous pass(es), read before writing)
//   loop   = loop * amount + input            (input = 0 when no input is enabled)
//
// amount 0 erases the old material each pass, 1 keeps it forever. Amount applies every pass, so
// with no input enabled the buffer fades out (or holds at 1). The head loops on its own (not
// locked to song position), but (re)starts at position 0 on a grid boundary after the transport
// starts or jumps (crossfaded). Length is independent of the synced looper.
//
// Length changes are seamless. A new length applies on the next boundary of the *new* length,
// and its first pass continues the old loop instead of jumping: short -> long repeats the short
// loop until the longer one is filled (1/4 -> 1 bar = four repeats), long -> short keeps playing
// the long loop for one new length, which then repeats (a beat repeat of what was playing). From
// there amount and input evolve it as usual. To read the old loop while the new one is being
// written, memory holds two loop-sized halves: a change writes into the other half. A further
// change during that first pass keeps reading the same source, so it is seamless too.

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "sl/Config.h"
#include "sl/dsp/Svf.h"

namespace sl {

class OverdubLooper {
public:
    struct Settings {
        double lenBars = 1.0;
        bool writing = false;  // Dry In or Looper In enabled (input is ignored otherwise)
        float amount = 0.5f;   // retention of existing material per pass (always applied)
        float highPassHz = 0.f;  // output high-pass cutoff; <= kOverdubHpOffHz bypasses
    };

    static constexpr std::size_t framesPerHalf(float sampleRate) {
        return static_cast<std::size_t>(sampleRate * kMaxLoopSeconds) + 1;
    }
    static constexpr std::size_t requiredFramesPerChannel(float sampleRate) {
        return 2 * framesPerHalf(sampleRate);
    }

    void init(float sampleRate, float* mem, std::size_t framesPerChannel);
    void reset();

    void setSettings(const Settings& s);

    // Per sample. input = what to overdub (already selected/mixed by the engine).
    void tick(bool running, double prev, double pos, double spb, float inL, float inR,
              float& outL, float& outR);

    void transportStopped();
    void relocate();  // transport jumped: restart on the next boundary

    // Empty the buffer smoothly (a freeze took over its content). What is heard fades out over
    // fadeOutFrames (equal-power). For one pass nothing is fed back, so that pass overwrites every
    // frame with input only (no memory sweep). Once the pass is written and the fade-out done,
    // the output fades back in over fadeInFrames: what it reads then is only input recorded since
    // the clear.
    void clear(std::size_t fadeOutFrames, std::size_t fadeInFrames);
    bool clearing() const { return clearing_; }

    bool active() const { return active_; }
    double lengthBars() const { return lenBars_; }
    float headFraction() const;  // -1 when idle
    // Length waiting to apply (0 = none).
    double pendingLengthBars() const;
    // True during the first pass after a length change (still reading the previous loop).
    bool transitioning() const { return transition_; }

    static constexpr int kOverviewBins = 256;
    float overview(int bin) const { return overview_[bin].load(std::memory_order_relaxed); }

private:
    struct Tap {
        bool active = false;
        int half = 0;         // which half of memory it reads
        std::size_t pos = 0;  // frame
        std::size_t len = 1;  // loop length it wraps at
        float gain = 0.f;     // linear fade position, smoothstep-shaped when applied
        float step = 0.f;
    };

    void restart(double spb);
    void changeLength(double spb);
    void fadeOutCurrent();
    void render(float& outL, float& outR);
    std::size_t framesFor(double bars, double spb) const;
    float* chan(int half, int ch) const { return buf_[ch] + static_cast<std::size_t>(half) * capacity_; }

    float* buf_[kNumChannels] = {};
    std::size_t capacity_ = 0;  // frames per half
    float fadeInStep_ = 1.f, fadeOutStep_ = 1.f;

    Settings settings_;
    bool active_ = false;          // head running
    bool restartPending_ = true;   // waiting for a boundary to (re)start at 0
    double lenBars_ = 1.0;         // length currently looping
    std::size_t lenFrames_ = 0;
    std::size_t head_ = 0;         // write position in the current loop
    int half_ = 0;                 // half the current loop is written into

    // First pass after a length change: taps_[0] reads the previous loop (source) while the
    // head writes the new one. srcStart_ = source position heard at the new loop's position 0.
    bool transition_ = false;
    std::size_t srcStart_ = 0;

    Tap taps_[2];  // [0] current read, [1] fading out after a restart

    bool clearing_ = false;
    float gate_ = 1.f;  // output gate position 0..1 (equal-power shaped when applied)
    float gateDown_ = 1.f, gateUp_ = 1.f;  // per-sample steps of the current clear
    std::size_t clearWritten_ = 0;         // frames written in the clear pass

    // Output high-pass: filters only what is heard. The buffer (and its feedback) keeps the full
    // spectrum, so nothing erodes over passes and turning the knob down brings the lows back.
    float sampleRate_ = 48000.f;
    float hpHz_ = 0.f;
    bool hpOn_ = false;
    dsp::HighPass hpOut_[kNumChannels];

    std::atomic<float> overview_[kOverviewBins];
    int lastBin_ = -1;
};

}  // namespace sl
