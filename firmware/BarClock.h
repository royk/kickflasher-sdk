#pragma once
// Musical time for the freeze and the overdub loop: tempo, and the position in bars. It runs on
// its own, with the tempo from a knob or from tapping, until a MIDI clock arrives. Then it follows
// that, and its start and stop.
//
// Ticks arrive with jitter, and the sender's clock is never quite the pedal's. So the tempo is an
// average over eight beats, and the position is steered towards the ticks by at most one sample per
// block: the loops never hear a jump, except where the sender starts or moves.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "sl/ProcessContext.h"

class BarClock {
public:
    static constexpr float kMinBpm = 60.f, kMaxBpm = 180.f;
    static constexpr double kBeatsPerBar = 4.0;

    static float bpmOf(float value) { return kMinBpm + value * (kMaxBpm - kMinBpm); }
    static float valueOf(float bpm) { return (bpm - kMinBpm) / (kMaxBpm - kMinBpm); }

    void init(float sampleRate) { sampleRate_ = sampleRate; }

    // Whole BPM only, with some reluctance to move: a trembling hand must not bend the loops.
    void setFromKnob(float value) {
        if (synced_) return;
        const float bpm = bpmOf(value);
        if (std::fabs(bpm - bpm_) <= 0.75f) return;
        bpm_ = std::round(bpm);
        playing_ = true;  // after a MIDI stop, this takes over again
    }

    void startTapping() {
        tapping_ = true;
        taps_ = 0;
        sinceTap_ = 0.0;
    }
    void tap() {
        // A pause starts over.
        if (taps_ > 0 && sinceTap_ > kLongestBeat * sampleRate_) taps_ = 0;
        if (taps_ == 0) sinceFirst_ = 0.0;
        ++taps_;
        sinceTap_ = 0.0;
        if (taps_ > 1) tapped_ = 60.0 * sampleRate_ * (taps_ - 1) / sinceFirst_;
    }
    bool tapping() const { return tapping_; }
    int taps() const { return taps_; }
    float bpm() const { return tapping_ && taps_ > 1 ? limit(tapped_) : bpm_; }

    // MIDI clock. Call these for what arrived since the last block, before advance().
    void midiTick() {
        if (!synced_) {
            synced_ = true;
            tapping_ = false;
            ticks_ = 0;
            late_ = 0.0;
            // Joining a clock that already runs: its next tick is the nearest one here.
            if (playing_ && !starting_) next_ = std::llround(bars_ * kTicksPerBar);
        }
        times_[ticks_ % kTimes] = now_;
        ++ticks_;
        sinceTick_ = 0.0;
        measureTempo();
        if (starting_) {
            starting_ = false;
            playing_ = true;
            bars_ = next_ / kTicksPerBar;
            late_ = 0.0;
        }
        if (!playing_) return;
        const double late = (next_ / kTicksPerBar - bars_) / barsPerFrame();
        ++next_;
        if (std::fabs(late) > kJumpTicks * framesPerTick()) {
            bars_ += late * barsPerFrame();
            late_ = 0.0;
        } else {
            late_ += (late - late_) * 0.1;
        }
    }
    void midiStart() {
        next_ = 0;
        starting_ = true;
    }
    void midiContinue() { starting_ = !playing_; }
    void midiStop() {
        playing_ = false;
        starting_ = false;
    }
    void midiPosition(int sixteenths) {
        next_ = sixteenths * 6;
        if (playing_) starting_ = true;
    }
    bool synced() const { return synced_; }
    bool playing() const { return playing_; }

    // The time of the next block. Returns true when tapping has just set a new tempo.
    bool advance(std::size_t frames, sl::ProcessContext& ctx) {
        bool changed = false;
        if (tapping_) {
            const double wait = taps_ ? kLongestBeat + 0.2 : 4.0;
            if (sinceTap_ > wait * sampleRate_) {
                tapping_ = false;
                if (taps_ > 1) {
                    bpm_ = limit(tapped_);
                    playing_ = true;
                    // The first tap was beat one.
                    bars_ = sinceFirst_ * barsPerFrame();
                    changed = true;
                }
            }
            sinceTap_ += static_cast<double>(frames);
            sinceFirst_ += static_cast<double>(frames);
        }
        now_ += static_cast<double>(frames);
        sinceTick_ += static_cast<double>(frames);
        // Without a stop, the clock just went missing: go on alone at its tempo.
        if (synced_ && sinceTick_ > kLostAfter * sampleRate_) synced_ = false;
        ctx.playing = playing_;
        ctx.bpm = bpm_;
        ctx.quartersPerBar = kBeatsPerBar;
        ctx.barPos = bars_;
        if (playing_) {
            double steps = static_cast<double>(frames);
            if (synced_) {
                const double steer = std::max(-1.0, std::min(1.0, late_ * 0.003));
                steps += steer;
                late_ -= steer;
            }
            bars_ += steps * barsPerFrame();
        }
        return changed;
    }

private:
    static constexpr double kLongestBeat = 1.3;  // seconds
    static float limit(double bpm) {
        return static_cast<float>(bpm < kMinBpm ? kMinBpm : (bpm > kMaxBpm ? kMaxBpm : bpm));
    }
    double barsPerFrame() const { return bpm_ / (60.0 * kBeatsPerBar * sampleRate_); }

    static constexpr double kTicksPerBar = 96.0;
    static constexpr int kTimes = 192;            // ticks, eight beats
    static constexpr double kJumpTicks = 3.0;
    static constexpr double kLostAfter = 0.5;     // seconds
    static constexpr double kSlowestMidi = 30.0, kFastestMidi = 300.0;

    double framesPerTick() const { return 60.0 * sampleRate_ / (bpm_ * 24.0); }

    // Frames per tick over the last n ticks: the mean time of the newer half against the older.
    double tickLength(int n) const {
        const int half = n / 2;
        double older = 0.0, newer = 0.0;
        for (int i = 0; i < half; ++i) {
            newer += times_[(ticks_ - 1 - i) % kTimes] - now_;
            older += times_[(ticks_ - 1 - i - (n - half)) % kTimes] - now_;
        }
        return (newer - older) / half / (n - half);
    }
    void measureTempo() {
        // Two ticks tell little. A beat tells the tempo to about 1%.
        if (ticks_ < 6) return;
        int n = static_cast<int>(std::min<uint32_t>(ticks_, kTimes));
        double length = tickLength(n);
        if (n > 48) {
            const double recent = tickLength(48);
            if (std::fabs(recent / length - 1.0) > 0.006) {  // a new tempo: forget the old one
                for (uint32_t i = 0; i < 48; ++i) kept_[i] = times_[(ticks_ - 48 + i) % kTimes];
                std::copy(kept_, kept_ + 48, times_);
                ticks_ = n = 48;
                length = recent;
            }
        }
        if (length <= 0.0) return;
        double bpm = 60.0 * sampleRate_ / (length * 24.0);
        // Most songs have a whole tempo. A loop cut with the exact one needs no correction.
        const double whole = std::round(bpm);
        if (std::fabs(bpm - whole) < (n < kTimes ? 0.4 * 24.0 / n + 0.03 : 0.04)) bpm = whole;
        bpm = std::max(kSlowestMidi, std::min(kFastestMidi, bpm));
        if (std::fabs(bpm - bpm_) > 0.03) bpm_ = static_cast<float>(bpm);
    }

    double sampleRate_ = 48000.0;
    float bpm_ = 120.f;
    double bars_ = 0.0;

    bool playing_ = true;
    bool synced_ = false;    // ticks are arriving
    bool starting_ = false;  // the next tick starts the clock, at tick next_
    double now_ = 0.0, sinceTick_ = 0.0;  // frames
    double times_[kTimes] = {}, kept_[48] = {};
    uint32_t ticks_ = 0;
    int64_t next_ = 0;       // number of the next tick
    double late_ = 0.0;      // frames the position is behind the ticks

    bool tapping_ = false;
    int taps_ = 0;
    double sinceTap_ = 0.0, sinceFirst_ = 0.0;  // frames
    double tapped_ = 120.0;
};
