#include "sl/OverdubLooper.h"

#include <cmath>

#include "sl/Grid.h"
#include "sl/Params.h"
#include "sl/dsp/EqualPower.h"
#include "sl/dsp/SoftLimiter.h"

namespace sl {

void OverdubLooper::setSettings(const Settings& s) {
    settings_ = s;
    const bool on = s.highPassHz > kOverdubHpOffHz;
    if (on && (!hpOn_ || s.highPassHz != hpHz_)) {
        for (auto& f : hpOut_) f.setCutoff(s.highPassHz, sampleRate_);
    }
    if (on && !hpOn_)  // engaging: start from rest (output = input at first, no step)
        for (auto& f : hpOut_) f.reset();
    hpOn_ = on;
    hpHz_ = s.highPassHz;
}

void OverdubLooper::init(float sampleRate, float* mem, std::size_t framesPerChannel) {
    sampleRate_ = sampleRate;
    hpOn_ = false;
    capacity_ = mem ? framesPerChannel / 2 : 0;
    for (int ch = 0; ch < kNumChannels; ++ch)
        buf_[ch] = mem ? mem + ch * framesPerChannel : nullptr;
    const float inFrames = sampleRate * kFadeInMs * 0.001f;
    const float outFrames = sampleRate * kFadeOutMs * 0.001f;
    fadeInStep_ = inFrames > 1.f ? 1.f / inFrames : 1.f;
    fadeOutStep_ = outFrames > 1.f ? 1.f / outFrames : 1.f;
    reset();
}

void OverdubLooper::reset() {
    active_ = false;
    restartPending_ = true;
    lenBars_ = settings_.lenBars;
    lenFrames_ = 0;
    head_ = 0;
    half_ = 0;
    transition_ = false;
    srcStart_ = 0;
    taps_[0] = taps_[1] = Tap{};
    clearing_ = false;
    gate_ = 1.f;
    clearWritten_ = 0;
    for (auto& b : overview_) b.store(0.f, std::memory_order_relaxed);
    lastBin_ = -1;
}

float OverdubLooper::headFraction() const {
    if (!active_ || lenFrames_ == 0) return -1.f;
    return static_cast<float>(head_) / static_cast<float>(lenFrames_);
}

double OverdubLooper::pendingLengthBars() const {
    return settings_.lenBars != lenBars_ ? settings_.lenBars : 0.0;
}

std::size_t OverdubLooper::framesFor(double bars, double spb) const {
    const auto want = static_cast<std::size_t>(std::llround(bars * spb));
    return want < 1 ? 1 : (want < capacity_ ? want : capacity_);
}

void OverdubLooper::fadeOutCurrent() {
    if (!taps_[0].active) return;
    taps_[1] = taps_[0];
    taps_[1].step = -fadeOutStep_;
    taps_[0].active = false;
}

void OverdubLooper::restart(double spb) {
    // Hard (re)start at position 0 (transport start / jump): crossfaded, no transition. During a
    // transition the loop's position 0 is still heard from the source, so re-align that instead.
    lenBars_ = settings_.lenBars;
    lenFrames_ = framesFor(lenBars_, spb);
    head_ = 0;
    active_ = lenFrames_ > 0 && capacity_ > 0;
    restartPending_ = false;
    lastBin_ = -1;
    clearWritten_ = 0;  // a clear needs one full pass from the new position 0

    const Tap src = taps_[0];
    fadeOutCurrent();
    Tap t;
    t.active = active_;
    if (transition_ && src.active) {
        t.half = src.half;
        t.pos = srcStart_;
        t.len = src.len;
    } else {
        transition_ = false;
        t.half = half_;
        t.pos = 0;
        t.len = lenFrames_;
    }
    t.gain = 0.f;
    t.step = fadeInStep_;
    taps_[0] = t;
}

void OverdubLooper::changeLength(double spb) {
    // Seamless: keep reading exactly what is playing (taps_[0], unchanged) and write the new
    // loop into the other half. Mid-transition, the source stays the original previous loop.
    lenBars_ = settings_.lenBars;
    lenFrames_ = framesFor(lenBars_, spb);
    if (!transition_) {
        half_ = 1 - taps_[0].half;  // source half stays untouched while it is being read
        transition_ = true;
    }
    srcStart_ = taps_[0].pos;
    head_ = 0;
    clearWritten_ = 0;  // a clear needs one full pass of the new loop
    lastBin_ = -1;
    for (auto& b : overview_) b.store(0.f, std::memory_order_relaxed);
}

void OverdubLooper::render(float& outL, float& outR) {
    outL = outR = 0.f;
    for (Tap& t : taps_) {
        if (!t.active) continue;
        const float sL = chan(t.half, 0)[t.pos], sR = chan(t.half, 1)[t.pos];
        if (++t.pos >= t.len) t.pos = 0;
        t.gain += t.step;
        if (t.gain >= 1.f) {
            t.gain = 1.f;
        } else if (t.gain <= 0.f) {
            t.active = false;
            continue;
        }
        const float g = t.gain * t.gain * (3.f - 2.f * t.gain);  // smoothstep
        outL += sL * g;
        outR += sR * g;
    }
}

void OverdubLooper::tick(bool running, double prev, double pos, double spb, float inL, float inR,
                         float& outL, float& outR) {
    if (capacity_ == 0) {
        outL = outR = 0.f;
        return;
    }
    if (running) {
        // (Re)start or change length on the grid of the length that will be looping.
        double b = 0.0;
        const bool lengthChange = settings_.lenBars != lenBars_;
        if ((restartPending_ || !active_ || lengthChange) &&
            grid::crossed(prev, pos, settings_.lenBars, b)) {
            if (restartPending_ || !active_ || !taps_[0].active) restart(spb);
            else changeLength(spb);
        }
    }

    // What the loop holds at this position (unfaded): the source of the feedback. During a
    // transition that is the previous loop, otherwise the current loop at the head.
    float curL = 0.f, curR = 0.f;
    if (taps_[0].active) {
        curL = chan(taps_[0].half, 0)[taps_[0].pos];
        curR = chan(taps_[0].half, 1)[taps_[0].pos];
    }

    // Clear: the output gate closes, then reopens once the clear pass is written.
    if (clearing_) {
        gate_ -= gateDown_;
        if (gate_ < 0.f) gate_ = 0.f;
    } else if (gate_ < 1.f) {
        gate_ += gateUp_;
        if (gate_ > 1.f) gate_ = 1.f;
    }
    const float cg = dsp::equalPower(gate_);

    // Read (previous passes) before writing.
    render(outL, outR);
    outL *= cg;
    outR *= cg;
    if (hpOn_) {  // heard only: the feedback below uses the unfiltered loop
        outL = hpOut_[0].process(outL);
        outR = hpOut_[1].process(outR);
    }

    if (running && active_) {
        // Amount always applies, so with no input the buffer fades out (amount 1 holds it).
        // The write is soft-limited to 0 dBFS, but only where new input pushes past what the
        // buffer already holds: existing material is never re-squashed pass after pass.
        // Clearing: nothing is fed back for one pass.
        const float addL = settings_.writing ? inL : 0.f;
        const float addR = settings_.writing ? inR : 0.f;
        const float fb = clearing_ ? 0.f : settings_.amount;
        const float fbL = curL * fb;
        const float fbR = curR * fb;
        float* dL = chan(half_, 0);
        float* dR = chan(half_, 1);
        dL[head_] = dsp::softLimitAdded(fbL, fbL + addL, kLimiterKnee);
        dR[head_] = dsp::softLimitAdded(fbR, fbR + addR, kLimiterKnee);

        const int bin = static_cast<int>(static_cast<uint32_t>(head_) * kOverviewBins / static_cast<uint32_t>(lenFrames_));
        if (bin != lastBin_) {
            overview_[bin].store(0.f, std::memory_order_relaxed);
            lastBin_ = bin;
        }
        const float l = std::fabs(dL[head_]), r = std::fabs(dR[head_]);
        const float peak = l > r ? l : r;
        if (peak > overview_[bin].load(std::memory_order_relaxed))
            overview_[bin].store(peak, std::memory_order_relaxed);

        // Clear pass done once every frame has been written with nothing fed back (and the
        // fade-out is complete): from here the gate reopens.
        if (clearing_ && ++clearWritten_ >= lenFrames_ && !transition_ && gate_ <= 0.f)
            clearing_ = false;

        if (++head_ >= lenFrames_) {
            head_ = 0;
            if (transition_) {
                // First pass of the new length is complete: read it from here on. Same seam as
                // any pass wrap (consecutive writes), so no crossfade.
                transition_ = false;
                taps_[0].half = half_;
                taps_[0].pos = 0;
                taps_[0].len = lenFrames_;
            }
        }
    }
}

void OverdubLooper::transportStopped() {
    fadeOutCurrent();
    active_ = false;
    restartPending_ = true;
    transition_ = false;  // the source tap is gone; restart reads the current half
}

void OverdubLooper::clear(std::size_t fadeOutFrames, std::size_t fadeInFrames) {
    // Starts from wherever the gate is (a clear during a reopen continues smoothly).
    clearing_ = true;
    clearWritten_ = 0;
    gateDown_ = fadeOutFrames > 1 ? 1.f / static_cast<float>(fadeOutFrames) : 1.f;
    gateUp_ = fadeInFrames > 1 ? 1.f / static_cast<float>(fadeInFrames) : 1.f;
}

void OverdubLooper::relocate() {
    // Keep playing until the restart lands on the next boundary of the length.
    restartPending_ = true;
}

}  // namespace sl
