#pragma once
// Freeze: capture the last N bars of what is heard and loop them, locked to the bar grid.
//
// A history ring always records what is heard (the engine's mix before the limiter). Pressing
// Freeze arms it; on the next bar boundary the last N bars of history become a frozen loop that
// plays from that boundary on, so the freeze sounds at once (no N-bar wait). While frozen the
// dry signal is muted from the output (the engine still feeds it to the overdub), so playing on
// does not double the frozen part. Pressing again arms the release, which happens on the next
// bar. Pressing while armed cancels. Pressing during a release arms a new freeze, which captures
// the tail too.
//
// Transition (read on the bar where a change happens):
//   Dancefloor: freeze in and dry out switch on the bar (declick fades). A release brings the dry
//     back on the bar and fades the freeze over one beat (kDanceTailBars).
//   Ambient (1 / 4 / 8 bars): equal-power crossfade between dry and freeze over that time, in both
//     directions. A released tail lingers longer when the overdub Amount would keep it (Amount
//     per overdub pass, at least kFreezeMinDecayDb per Freeze Length), never shorter. After 1 bar
//     it is over.
// The dry gain always moves from where it is, so changing your mind mid-transition never jumps.
//
// Real-time copy: the history keeps recording while frozen, so the capture is copied out of the
// ring into its own slot. Copying it all at once would stall the audio thread, so each block
// copies two frames per sample. The ring overwrites the capture's oldest frame first, one frame per sample,
// starting no earlier than right after the capture (ring capacity >= capture), so the copy
// (twice as fast, oldest first) always stays ahead of it. Until a frame is copied, playback reads
// it straight from the ring, where it is still intact for the same reason.
//
// Seam: the capture holds kFreezeSeamMs of pre-roll before the loop start. The loop's last
// kFreezeSeamMs crossfade into that pre-roll, which leads continuously into the loop start.
//
// Two slots: a new freeze copies into one while the previous loop (or its tail) fades out of the
// other.
//
// Ready: a capture is the last Freeze Length heard, so for that long after a change (a freeze or
// release happening, the transport starting or jumping, the tempo moving by more than
// kFreezeTempoChangeBpm) it would still hold what came before.
// readyFraction() tells the performer when the history is all new. It only informs: presses are
// never held back.

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "sl/Config.h"
#include "sl/Params.h"

namespace sl {

enum class FreezeState : uint8_t {
    Off = 0,
    Armed,         // freeze engages on the next bar
    Frozen,
    ReleaseArmed,  // release starts on the next bar
};

class Freezer {
public:
    struct Settings {
        double lenBars = 4.0;      // capture length for the next freeze
        Transition transition = Transition::Dancefloor;
        float amount = 0.5f;       // overdub Amount: an Ambient release decays like overdub material
        double odLenBars = 1.0;    // overdub length: one Amount step per overdub pass
        double bpm = 0.0;          // host tempo, 0 = unknown / stopped
    };

    static constexpr std::size_t seamFrames(float sampleRate) {
        return static_cast<std::size_t>(sampleRate * kFreezeSeamMs * 0.001f) + 1;
    }
    // Longest capture (frames), and the frames of a ring / slot (capture + seam pre-roll).
    static constexpr std::size_t maxLoopFrames(float sampleRate) {
        return static_cast<std::size_t>(sampleRate * kMaxLoopSeconds);
    }
    static constexpr std::size_t bufferFrames(float sampleRate) {
        return maxLoopFrames(sampleRate) + seamFrames(sampleRate);
    }
    // History ring + two slots.
    static constexpr std::size_t requiredFramesPerChannel(float sampleRate) {
        return 3 * bufferFrames(sampleRate);
    }

    void init(float sampleRate, float* mem, std::size_t framesPerChannel);
    void reset();

    void setSettings(const Settings& s, double spb);
    void press();
    void prepareBlock(std::size_t frames);  // before the first render() of every block

    // Per sample, before record(). dryGain = how much of the dry signal is heard. Returns true on
    // the sample a freeze engages: the engine then clears the overdub buffer (it is part of the
    // capture) with clearFadeOutFrames() / clearFadeInFrames().
    bool render(bool running, double prev, double pos, float& outL, float& outR, float& dryGain);
    // Per sample: what is heard (recorded into the history while running).
    void record(bool running, float l, float r);

    std::size_t clearFadeOutFrames() const { return clearOut_; }
    std::size_t clearFadeInFrames() const { return clearIn_; }

    void transportStopped();
    void relocate();  // transport jumped: frozen loops re-align to the new song position

    FreezeState state() const { return state_; }
    bool releasing() const;      // a released tail is still sounding
    float headFraction() const;  // frozen loop position 0..1, -1 when nothing is frozen
    double frozenBars() const;   // length of the frozen loop, 0 when nothing is frozen
    float dryGain() const { return dryHeard_; }     // how much of the dry signal is heard, 0..1
    float frozenGain() const { return wetHeard_; }  // how much of the frozen loop or its tail
    // How much of a Freeze Length has been heard since the last change, 0..1 (1 = ready).
    float readyFraction() const;

    static constexpr int kOverviewBins = 256;
    float overview(int bin) const { return overview_[bin].load(std::memory_order_relaxed); }

private:
    struct Voice {
        bool active = false;
        int slot = 0;
        std::size_t src = 0;     // ring index of the capture's first frame (pre-roll start)
        std::size_t len = 1;     // loop frames (pre-roll not included)
        std::size_t blank = 0;   // first capture frames, from before a reset: silence
        std::size_t copied = 0;  // capture frames already in the slot (pre-roll included)
        std::size_t pos = 0;     // loop position
        double originBar = 0.0;  // bar the loop's position 0 played on
        double lenBars = 1.0;
        // Fade position 0..1 and its per-sample step. Double: an Ambient fade adds up to 4 bars
        // of tiny steps, which in float would drift and end the fade early.
        double fade = 0.0, fadeStep = 0.0;
        bool equalPower = false; // fade shape: equal-power (Ambient crossfades) or smoothstep
        float gain = 1.f;        // release decay
        double rel = 0.0, relStep = 0.0;  // Ambient release crossfade, 1 -> 0 (tail >= its shape)
        float decay = 0.f;       // per-sample decay factor once released (0 = follow Amount)
        bool decaying = false;
        bool retire = false;     // drop when the fade-out completes
        bool resync = false;     // when faded out: wait for the transport, then jump to the grid
    };

    void engage(double boundary);
    void release();
    std::size_t transitionFrames() const;  // 0 = Dancefloor
    void copyAhead(Voice& v, std::size_t frames);
    void followGrid(Voice& v, double songPos) const;
    std::size_t ringIndex(const Voice& v, std::size_t j) const;  // of capture frame j
    float raw(const Voice& v, std::size_t j, int ch) const;  // capture frame j (pre-roll first)
    float loopSample(const Voice& v, std::size_t p, int ch) const;
    void fadeOut(Voice& v, bool retire);
    std::size_t gridPos(const Voice& v, double songPos) const;
    void publishOverview(const Voice& v, std::size_t from, std::size_t to);
    bool holdingDry() const;  // a freeze is (or is about to be) sounding instead of the dry

    float* ring_[kNumChannels] = {};
    float* slot_[2][kNumChannels] = {};
    std::size_t cap_ = 0;   // frames per ring / slot
    std::size_t seam_ = 1;
    std::size_t write_ = 0; // next ring index
    std::size_t blockFrames_ = 0;
    std::size_t recorded_ = 0;  // frames in the ring since the last reset, up to all of it
    float sampleRate_ = 48000.f;
    float fadeInStep_ = 1.f, fadeOutStep_ = 1.f;
    std::size_t fadeInFrames_ = 1, fadeOutFrames_ = 1;

    Settings settings_;
    double spb_ = 0.0;
    float decay_ = 1.f;     // per-sample decay factor of an Ambient release (follows Amount)
    FreezeState state_ = FreezeState::Off;
    Voice voices_[2];
    int current_ = -1;      // voice of the frozen loop (or of the newest tail), -1 = none

    // Dry gain: position 0 (muted) .. 1 (full), equal-power shaped, moving by dryStep_.
    double dry_ = 1.0, dryStep_ = 0.0;  // double: see Voice::fade
    std::size_t clearOut_ = 1, clearIn_ = 1;
    float dryHeard_ = 1.f, wetHeard_ = 0.f;
    double sinceChange_ = 0.0;  // frames heard (transport running) since the last change
    double readyBpm_ = 0.0;     // tempo of the last tempo change (0 = none seen yet)

    std::atomic<float> overview_[kOverviewBins];
};

}  // namespace sl
