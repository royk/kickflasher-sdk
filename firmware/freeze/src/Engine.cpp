#include "sl/Engine.h"

#include <cmath>
#include <cstring>

#include "sl/dsp/SoftLimiter.h"

namespace sl {

Engine::Engine() {
    for (std::size_t i = 0; i < kParamCount; ++i)
        params_[i].store(kParamInfo[i].def, std::memory_order_relaxed);
}

void Engine::init(float sampleRate, std::size_t maxBlockSize, float* memory,
                  std::size_t memoryFloats) {
    (void)maxBlockSize;
    sampleRate_ = sampleRate;
    const bool ok = memory && memoryFloats >= requiredMemoryFloats(sampleRate);
    const std::size_t od = ok ? OverdubLooper::requiredFramesPerChannel(sampleRate) : 0;
    const std::size_t fz = ok ? Freezer::requiredFramesPerChannel(sampleRate) : 0;
    if (memory) {
        // The pedal's memset works byte by byte, which is slow for 61 MB. The empty asm keeps the
        // compiler from turning this back into one.
        for (std::size_t i = 0; i < memoryFloats; ++i) {
            memory[i] = 0.f;
            if (i % 16 == 0) __asm__ volatile("");
        }
    }
    overdub_.init(sampleRate, ok ? memory : nullptr, od);
    freezer_.init(sampleRate, ok ? memory + od * kNumChannels : nullptr, fz);

    bufferBlend_.prepare(sampleRate, 20.f);
    reset();
}

void Engine::reset() {
    overdub_.reset();
    freezer_.reset();
    bufferBlend_.snap(getParam(ParamId::BufferBlend));
    wasRunning_ = false;
    lastPos_ = lastInc_ = 0.0;
    freezePress_.store(false);
    stRunning_.store(false);
    publishStatus();
}

void Engine::setParam(ParamId id, float plainValue) {
    const float v = clampParam(id, plainValue);
    const float old = params_[static_cast<std::size_t>(id)].exchange(v, std::memory_order_relaxed);
    if (paramInfo(id).kind == ParamKind::Button && v != old) press(id);
}

float Engine::getParam(ParamId id) const {
    return params_[static_cast<std::size_t>(id)].load(std::memory_order_relaxed);
}

void Engine::press(ParamId button) {
    if (button == ParamId::Freeze) freezePress_.store(true);
}

void Engine::process(const float* const* in, float* const* out, std::size_t frames,
                     const ProcessContext& ctx) {
    if (frames == 0) return;

    // --- transport -----------------------------------------------------------------
    const bool running = ctx.playing && ctx.bpm > 0.0 && ctx.quartersPerBar > 0.0;
    const double spb = running ? sampleRate_ * ctx.quartersPerBar * 60.0 / ctx.bpm : 0.0;
    const double inc = running ? 1.0 / spb : 0.0;
    double pos = ctx.barPos;
    double prev = pos - inc;  // a boundary exactly at the start position counts

    // --- block-rate control ------------------------------------------------------
    const bool odDryIn = getParam(ParamId::OverdubDryIn) > 0.5f;
    OverdubLooper::Settings od;
    od.lenBars = kOverdubLengthBars[choiceIndex(ParamId::OverdubLength, getParam(ParamId::OverdubLength))];
    const float dryInTarget = odDryIn ? 1.f : 0.f;
    const float dryInStep = 1000.f / (kFadeOutMs * sampleRate_);
    if (!running || !wasRunning_) dryInGain_ = dryInTarget;
    od.writing = odDryIn || dryInGain_ > 0.f;
    od.amount = getParam(ParamId::OverdubAmount);
    od.highPassHz = getParam(ParamId::OverdubHighPass);
    overdub_.setSettings(od);

    Freezer::Settings fz;
    fz.lenBars = kFreezeLengthBars[choiceIndex(ParamId::FreezeLength, getParam(ParamId::FreezeLength))];
    fz.transition = static_cast<Transition>(choiceIndex(ParamId::Transition, getParam(ParamId::Transition)));
    fz.amount = od.amount;
    fz.odLenBars = od.lenBars;
    fz.bpm = running ? ctx.bpm : 0.0;
    freezer_.setSettings(fz, spb);
    if (freezePress_.exchange(false)) freezer_.press();

    bufferBlend_.setTarget(getParam(ParamId::BufferBlend));
    const bool limit = getParam(ParamId::Limiter) > 0.5f;

    if (running) {
        if (wasRunning_) {
            const double expected = lastPos_ + lastInc_;
            const double tol = inc * 2.0 > 1e-7 ? inc * 2.0 : 1e-7;
            if (std::fabs(pos - expected) > tol) {
                overdub_.relocate();
                freezer_.relocate();
            } else {
                prev = lastPos_;
            }
        }
    } else if (wasRunning_) {
        overdub_.transportStopped();
        freezer_.transportStopped();
    }

    freezer_.prepareBlock(frames);

    // --- audio ---------------------------------------------------------------------
    for (std::size_t i = 0; i < frames; ++i) {
        const float inL = in[0][i];
        const float inR = in[1][i];

        // The overdub buffer is part of what a freeze captures, so it empties when one engages.
        float fzL, fzR, dry;
        if (freezer_.render(running, prev, pos, fzL, fzR, dry))
            overdub_.clear(freezer_.clearFadeOutFrames(), freezer_.clearFadeInFrames());

        // The overdub always records the dry input, even while a freeze mutes it from the output.
        float odL, odR;
        if (dryInGain_ < dryInTarget) dryInGain_ = std::fmin(dryInTarget, dryInGain_ + dryInStep);
        else if (dryInGain_ > dryInTarget) dryInGain_ = std::fmax(dryInTarget, dryInGain_ - dryInStep);
        overdub_.tick(running, prev, pos, spb, inL * dryInGain_, inR * dryInGain_, odL, odR);
        const float bb = bufferBlend_.next();

        float sumL = dry * inL + bb * odL + fzL;
        float sumR = dry * inR + bb * odR + fzR;
        freezer_.record(running, sumL, sumR);  // what is heard (before the safety limiter)
        if (limit) {
            sumL = dsp::softLimit(sumL, kLimiterKnee);
            sumR = dsp::softLimit(sumR, kLimiterKnee);
        }
        out[0][i] = sumL;
        out[1][i] = sumR;

        prev = pos;
        pos += inc;
    }

    lastPos_ = prev;
    lastInc_ = inc;
    wasRunning_ = running;
    stRunning_.store(running, std::memory_order_relaxed);
    stBpm_.store(running ? static_cast<float>(ctx.bpm) : 0.f, std::memory_order_relaxed);
    stBarPos_.store(static_cast<float>(lastPos_), std::memory_order_relaxed);
    publishStatus();
}

void Engine::publishStatus() {
    constexpr auto r = std::memory_order_relaxed;
    stOdActive_.store(overdub_.active(), r);
    stOdHead_.store(overdub_.headFraction(), r);
    stOdLen_.store(static_cast<float>(overdub_.lengthBars()), r);
    stOdPending_.store(static_cast<float>(overdub_.pendingLengthBars()), r);
    stFreeze_.store(static_cast<uint8_t>(freezer_.state()), r);
    stFreezeReleasing_.store(freezer_.releasing(), r);
    stFreezeHead_.store(freezer_.headFraction(), r);
    stFreezeBars_.store(static_cast<float>(freezer_.frozenBars()), r);
    stDryGain_.store(freezer_.dryGain(), std::memory_order_relaxed);
    stFrozenGain_.store(freezer_.frozenGain(), std::memory_order_relaxed);
    stFreezeReady_.store(freezer_.readyFraction(), r);
}

EngineStatus Engine::status() const {
    constexpr auto r = std::memory_order_relaxed;
    EngineStatus s;
    s.running = stRunning_.load(r);
    s.bpm = stBpm_.load(r);
    s.barPos = stBarPos_.load(r);
    s.odActive = stOdActive_.load(r);
    s.odHeadFrac = stOdHead_.load(r);
    s.odLenBars = stOdLen_.load(r);
    s.odPendingBars = stOdPending_.load(r);
    s.freeze = static_cast<FreezeState>(stFreeze_.load(r));
    s.freezeReleasing = stFreezeReleasing_.load(r);
    s.freezeHeadFrac = stFreezeHead_.load(r);
    s.freezeBars = stFreezeBars_.load(r);
    s.dryGain = stDryGain_.load(std::memory_order_relaxed);
    s.frozenGain = stFrozenGain_.load(std::memory_order_relaxed);
    s.freezeReady = stFreezeReady_.load(r);
    return s;
}

}  // namespace sl
