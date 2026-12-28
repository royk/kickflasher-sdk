#pragma once
// Platform-agnostic Scrambled Freeze engine: an overdub looper plus a tempo-synced freeze.
//
// Rules for everything under core/ (enforced so it runs on the Daisy Seed):
//   * No heap allocation, no exceptions, no RTTI, no locks, no I/O.
//   * All large memory (loop buffers) is owned by the platform and injected via init().
//   * Audio is non-interleaved float, kNumChannels in / kNumChannels out. in and out may alias.
//   * setParam()/press() may be called from any thread; process() only from the audio thread.

#include <atomic>
#include <cstddef>

#include "sl/Config.h"
#include "sl/Freezer.h"
#include "sl/OverdubLooper.h"
#include "sl/Params.h"
#include "sl/ProcessContext.h"
#include "sl/dsp/Smoother.h"

namespace sl {

// Read-only snapshot for GUIs / LEDs, safe to take from any thread (updated once per block).
struct EngineStatus {
    bool running = false;   // transport running with valid tempo
    float bpm = 0.f;
    float barPos = 0.f;     // 0-based bars at the end of the last block

    // Overdub looper
    bool odActive = false;     // head running
    float odHeadFrac = -1.f;   // -1 when idle
    float odLenBars = 0.f;     // length currently looping
    float odPendingBars = 0.f; // length waiting for its boundary (0 = none)

    // Freeze
    FreezeState freeze = FreezeState::Off;
    bool freezeReleasing = false;  // a released tail is still fading out
    float freezeHeadFrac = -1.f;   // -1 when nothing is frozen
    float freezeBars = 0.f;        // length of the frozen loop (0 = none)
    float dryGain = 1.f;           // what is heard: the dry signal and the frozen loop, 0..1 each
    float frozenGain = 0.f;
    float freezeReady = 0.f;       // Freezer::readyFraction(): 1 = a Freeze Length heard since the last change
};

class Engine {
public:
    // Total floats the platform must allocate for a given sample rate.
    static constexpr std::size_t requiredMemoryFloats(float sampleRate) {
        return (OverdubLooper::requiredFramesPerChannel(sampleRate) +
                Freezer::requiredFramesPerChannel(sampleRate)) *
               kNumChannels;
    }

    Engine();

    // Not real-time safe (clears memory). Call before audio starts / on sample-rate change.
    void init(float sampleRate, std::size_t maxBlockSize, float* memory, std::size_t memoryFloats);

    // Clear runtime state (positions, states) without touching parameters.
    void reset();

    // Button parameters: any change of value registers one press.
    void setParam(ParamId id, float plainValue);
    float getParam(ParamId id) const;
    void press(ParamId button);

    FreezeState freezeState() const { return static_cast<FreezeState>(stFreeze_.load()); }

    void process(const float* const* in, float* const* out, std::size_t frames,
                 const ProcessContext& ctx);

    float sampleRate() const { return sampleRate_; }

    EngineStatus status() const;
    float overdubOverview(int bin) const { return overdub_.overview(bin); }  // any thread
    float freezeOverview(int bin) const { return freezer_.overview(bin); }   // any thread

private:
    void publishStatus();

    std::atomic<float> params_[kParamCount];
    std::atomic<bool> freezePress_{false};

    std::atomic<bool> stRunning_{false}, stOdActive_{false}, stFreezeReleasing_{false};
    std::atomic<uint8_t> stFreeze_{0};
    std::atomic<float> stBpm_{0.f}, stBarPos_{0.f}, stOdHead_{-1.f}, stOdLen_{0.f},
        stOdPending_{0.f}, stFreezeHead_{-1.f}, stFreezeBars_{0.f},
        stFreezeReady_{0.f}, stDryGain_{1.f}, stFrozenGain_{0.f};

    float sampleRate_ = 48000.f;
    OverdubLooper overdub_;
    Freezer freezer_;
    dsp::Smoother bufferBlend_;
    float dryInGain_ = 0.f;  // fades Dry In, so that switching it records no click

    bool wasRunning_ = false;
    double lastPos_ = 0.0;  // position of the last processed sample
    double lastInc_ = 0.0;
};

}  // namespace sl
