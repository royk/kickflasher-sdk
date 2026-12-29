#include "sl/Freezer.h"

#include <cmath>

#include "sl/Grid.h"
#include "sl/dsp/EqualPower.h"

namespace sl {

namespace {
inline float smoothstep(float x) { return x * x * (3.f - 2.f * x); }
inline float equalPower(double x) { return dsp::equalPower(static_cast<float>(x)); }
}  // namespace

void Freezer::init(float sampleRate, float* mem, std::size_t framesPerChannel) {
    sampleRate_ = sampleRate;
    seam_ = seamFrames(sampleRate);
    cap_ = mem ? framesPerChannel / 3 : 0;
    if (cap_ < 2 * seam_ + 1) cap_ = 0;  // too small to hold any loop: stay silent
    for (int ch = 0; ch < kNumChannels; ++ch) {
        float* base = cap_ ? mem + ch * framesPerChannel : nullptr;
        ring_[ch] = base;
        slot_[0][ch] = base ? base + cap_ : nullptr;
        slot_[1][ch] = base ? base + 2 * cap_ : nullptr;
    }
    const float inFrames = sampleRate * kFadeInMs * 0.001f;
    const float outFrames = sampleRate * kFadeOutMs * 0.001f;
    fadeInStep_ = inFrames > 1.f ? 1.f / inFrames : 1.f;
    fadeOutStep_ = outFrames > 1.f ? 1.f / outFrames : 1.f;
    fadeInFrames_ = inFrames > 1.f ? static_cast<std::size_t>(inFrames) : 1;
    fadeOutFrames_ = outFrames > 1.f ? static_cast<std::size_t>(outFrames) : 1;
    reset();
}

void Freezer::reset() {
    write_ = 0;
    recorded_ = 0;
    state_ = FreezeState::Off;
    voices_[0] = voices_[1] = Voice{};
    voices_[1].slot = 1;
    current_ = -1;
    decay_ = 0.f;
    dry_ = 1.f;
    dryStep_ = 0.f;
    sinceChange_ = 0.0;
    readyBpm_ = 0.0;
    for (auto& b : overview_) b.store(0.f, std::memory_order_relaxed);
}

void Freezer::setSettings(const Settings& s, double spb) {
    settings_ = s;
    // A real tempo change makes the history before it sound wrong at the new tempo. Compared
    // with the tempo at the last change, so slight wobble never counts but a slow drift does.
    if (s.bpm > 0.0) {
        if (readyBpm_ > 0.0 && std::fabs(s.bpm - readyBpm_) > kFreezeTempoChangeBpm) sinceChange_ = 0.0;
        if (readyBpm_ <= 0.0 || std::fabs(s.bpm - readyBpm_) > kFreezeTempoChangeBpm) readyBpm_ = s.bpm;
    }
    if (spb <= 0.0) return;  // no tempo: keep the last decay rate
    spb_ = spb;

    // Ambient release decay per sample: Amount per overdub pass, like overdub material (the tail
    // never ends before its crossfade, see render())...
    const double odFrames = s.odLenBars * spb;
    double d = s.amount > 0.f ? std::pow(static_cast<double>(s.amount), 1.0 / odFrames) : 0.0;
    // ...but at least kFreezeMinDecayDb per frozen loop, so a release ends even at Amount 1.
    const Voice* v = current_ >= 0 && voices_[current_].active ? &voices_[current_] : nullptr;
    const double loopFrames = v ? static_cast<double>(v->len) : s.lenBars * spb;
    const double cap = std::pow(10.0, -kFreezeMinDecayDb / 20.0 / loopFrames);
    if (d > cap) d = cap;
    decay_ = static_cast<float>(d);
}

void Freezer::press() {
    switch (state_) {
        case FreezeState::Off: state_ = FreezeState::Armed; break;
        case FreezeState::Armed: state_ = FreezeState::Off; break;
        case FreezeState::Frozen: state_ = FreezeState::ReleaseArmed; break;
        case FreezeState::ReleaseArmed: state_ = FreezeState::Frozen; break;
    }
}

// Instead of a division, which this is too often used for.
std::size_t Freezer::ringIndex(const Voice& v, std::size_t j) const {
    const std::size_t i = v.src + j;
    return i < cap_ ? i : i - cap_;
}

float Freezer::raw(const Voice& v, std::size_t j, int ch) const {
    if (j < v.blank) return 0.f;
    return j < v.copied ? slot_[v.slot][ch][j] : ring_[ch][ringIndex(v, j)];
}

float Freezer::loopSample(const Voice& v, std::size_t p, int ch) const {
    float x = raw(v, seam_ + p, ch);
    const std::size_t seamStart = v.len - seam_;
    if (p >= seamStart) {
        // Crossfade into the pre-roll, reaching it fully on the loop's last frame, so the wrap
        // to position 0 continues exactly where the recording did.
        const std::size_t k = p - seamStart;
        const float a = smoothstep(static_cast<float>(k + 1) / static_cast<float>(seam_));
        x += (raw(v, k, ch) - x) * a;
    }
    return x;
}

// The peaks of capture frames from..to, for the screen.
void Freezer::publishOverview(const Voice& v, std::size_t from, std::size_t to) {
    static_assert(maxLoopFrames(96000.f) < UINT32_MAX / kOverviewBins, "32 bits are enough");
    const auto len = static_cast<uint32_t>(v.len);
    std::size_t j = from > seam_ ? from : seam_;
    while (j < to) {
        const uint32_t bin = static_cast<uint32_t>(j - seam_) * kOverviewBins / len;
        if (bin >= static_cast<uint32_t>(kOverviewBins)) return;
        const std::size_t binEnd = seam_ + ((bin + 1) * len + kOverviewBins - 1) / kOverviewBins;
        const std::size_t end = binEnd < to ? binEnd : to;
        float peak = overview_[bin].load(std::memory_order_relaxed);
        for (; j < end; ++j) {
            const float l = std::fabs(slot_[v.slot][0][j]), r = std::fabs(slot_[v.slot][1][j]);
            if (l > peak) peak = l;
            if (r > peak) peak = r;
        }
        overview_[bin].store(peak, std::memory_order_relaxed);
    }
}

void Freezer::copyAhead(Voice& v, std::size_t frames) {
    const std::size_t from = v.copied, total = v.len + seam_;
    const std::size_t to = from + frames < total ? from + frames : total;
    if (from >= to) return;
    for (int ch = 0; ch < kNumChannels; ++ch) {
        const float* const ring = ring_[ch];
        float* const slot = slot_[v.slot][ch];
        std::size_t i = ringIndex(v, from);
        for (std::size_t j = from; j < to; ++j) {
            slot[j] = j < v.blank ? 0.f : ring[i];
            if (++i == cap_) i = 0;
        }
    }
    v.copied = to;
    if (current_ >= 0 && &v == &voices_[current_]) publishOverview(v, from, to);
}

void Freezer::prepareBlock(std::size_t frames) {
    // Two frames per sample: stays ahead of the ring overwriting the capture (see header).
    blockFrames_ = frames;
    for (Voice& v : voices_)
        if (v.active) copyAhead(v, 2 * frames);
}

void Freezer::fadeOut(Voice& v, bool retire) {
    v.fadeStep = -fadeOutStep_;
    v.retire = retire;
    v.resync = !retire;
}

std::size_t Freezer::gridPos(const Voice& v, double songPos) const {
    double ph = (songPos - v.originBar) / v.lenBars;
    ph -= std::floor(ph);
    auto p = static_cast<std::size_t>(ph * static_cast<double>(v.len));
    return p < v.len ? p : 0;
}

// A loop is a whole number of frames long, but an external clock never runs at exactly our rate, so
// it would drift away. Skip or repeat single frames to stay with it. A tempo that has really
// changed is left alone.
void Freezer::followGrid(Voice& v, double songPos) const {
    const double len = static_cast<double>(v.len);
    if (std::fabs(v.lenBars * spb_ / len - 1.0) > 0.002) return;
    double ph = (songPos - v.originBar) / v.lenBars;
    double off = (ph - std::floor(ph)) * len - static_cast<double>(v.pos);
    if (off > len * 0.5) off -= len;
    if (off < -len * 0.5) off += len;
    if (std::fabs(off) < 2.0 || std::fabs(off) > sampleRate_ * 0.05) return;
    if (off > 0.0) v.pos = v.pos + 1 < v.len ? v.pos + 1 : 0;
    else v.pos = v.pos > 0 ? v.pos - 1 : v.len - 1;
}

std::size_t Freezer::transitionFrames() const {
    double bars = 0.0;
    switch (settings_.transition) {
        case Transition::Dancefloor: return 0;
        case Transition::Ambient1Bar: bars = 1.0; break;
        case Transition::Ambient4Bars: bars = 4.0; break;
        case Transition::Ambient8Bars: bars = 8.0; break;
    }
    const auto f = static_cast<std::size_t>(std::llround(bars * spb_));
    return f > 1 ? f : 1;
}

bool Freezer::holdingDry() const {
    return state_ == FreezeState::Frozen || state_ == FreezeState::ReleaseArmed;
}

void Freezer::engage(double boundary) {
    const std::size_t xf = transitionFrames();

    // The loop heard so far (frozen or a releasing tail) gives way to the new capture: it is
    // part of what was just captured, so it fades out like the dry signal does.
    if (current_ >= 0 && voices_[current_].active) {
        Voice& old = voices_[current_];
        fadeOut(old, true);
        if (xf) old.fadeStep = -1.0 / static_cast<double>(xf);
    }
    const int n = current_ == 0 ? 1 : 0;

    Voice& v = voices_[n];
    v = Voice{};
    v.slot = n;
    v.active = true;
    auto len = static_cast<std::size_t>(std::llround(settings_.lenBars * spb_));
    const std::size_t maxLen = cap_ - seam_;
    if (len > maxLen) len = maxLen;  // below 30 BPM: truncated to the capacity
    if (len < 2 * seam_) len = 2 * seam_;
    v.len = len;
    // The capture is the last len + seam frames recorded, ending just before this sample.
    v.src = (write_ + cap_ - (len + seam_)) % cap_;
    v.blank = len + seam_ > recorded_ ? len + seam_ - recorded_ : 0;
    v.originBar = boundary;
    v.lenBars = settings_.lenBars;

    // Freeze in, dry (and the overdub, cleared by the engine) out.
    if (xf) {
        v.fadeStep = 1.0 / static_cast<double>(xf);
        v.equalPower = true;
        dryStep_ = -1.0 / static_cast<double>(xf);
        clearOut_ = clearIn_ = xf;
    } else {
        v.fadeStep = fadeInStep_;
        dryStep_ = -fadeOutStep_;
        clearOut_ = fadeOutFrames_;
        clearIn_ = fadeInFrames_;
    }

    current_ = n;
    state_ = FreezeState::Frozen;
    sinceChange_ = 0.0;
    for (auto& b : overview_) b.store(0.f, std::memory_order_relaxed);
    // The rest of this block may already overwrite the oldest frames.
    copyAhead(v, 2 * blockFrames_);
}

void Freezer::release() {
    Voice& v = voices_[current_];
    const std::size_t xf = transitionFrames();
    v.decaying = true;
    v.rel = 1.0;
    if (xf) {
        // Ambient: the tail crossfades out as the dry swells in, and lingers longer at the
        // Amount rate when that is slower. Not after 1 bar, which would then last for many.
        v.decay = settings_.transition == Transition::Ambient1Bar
                      ? static_cast<float>(std::pow(static_cast<double>(kFreezeSilence), 1.0 / static_cast<double>(xf)))
                      : 0.f;
        v.relStep = 1.0 / static_cast<double>(xf);
        dryStep_ = 1.0 / static_cast<double>(xf);
    } else {
        // Dancefloor: the tail takes a beat to go, the dry is back on the bar.
        const double beat = kDanceTailBars * spb_;
        v.decay = static_cast<float>(std::pow(static_cast<double>(kFreezeSilence), 1.0 / (beat > 1.0 ? beat : 1.0)));
        v.relStep = 1.0 / (beat > 1.0 ? beat : 1.0);
        dryStep_ = fadeInStep_;
    }
    state_ = FreezeState::Off;
    sinceChange_ = 0.0;
}

bool Freezer::render(bool running, double prev, double pos, float& outL, float& outR, float& dryGain) {
    outL = outR = 0.f;
    if (cap_ == 0) {
        dryGain = 1.f;
        return false;
    }

    bool engaged = false;
    double b = 0.0;
    if (running && (state_ == FreezeState::Armed || state_ == FreezeState::ReleaseArmed) &&
        grid::crossed(prev, pos, 1.0, b)) {
        if (state_ == FreezeState::Armed) {
            engage(b);
            engaged = true;
        } else {
            release();
        }
    }

    if (running) sinceChange_ += 1.0;

    dry_ += dryStep_;
    if (dry_ >= 1.0) dry_ = 1.0;
    else if (dry_ <= 0.0) dry_ = 0.0;
    dryGain = equalPower(dry_);
    dryHeard_ = dryGain;
    wetHeard_ = 0.f;

    for (Voice& v : voices_) {
        if (!v.active) continue;
        if (v.resync && v.fade <= 0.0) {
            if (!running) continue;  // parked until the transport runs again
            v.pos = gridPos(v, pos);
            v.resync = false;
            v.fadeStep = fadeInStep_;
            if (current_ >= 0 && &v == &voices_[current_] && holdingDry()) dryStep_ = -fadeOutStep_;
        }
        v.fade += v.fadeStep;
        if (v.fade >= 1.0) {
            v.fade = 1.0;
        } else if (v.fade <= 0.0) {
            v.fade = 0.0;
            if (v.retire) v.active = false;
            continue;  // retired, or parked for a resync
        }
        float tail = 1.f;
        if (v.decaying) {
            v.gain *= v.decay > 0.f ? v.decay : decay_;
            v.rel -= v.relStep;
            if (v.rel < 0.0) v.rel = 0.0;
            const float shape = v.rel > 0.0 ? equalPower(v.rel) : 0.f;  // cos of the crossfade
            tail = shape > v.gain ? shape : v.gain;
            if (tail < kFreezeSilence) {
                v.active = false;
                continue;
            }
        }
        const float g = (v.equalPower ? equalPower(v.fade) : smoothstep(static_cast<float>(v.fade))) * tail;
        if (g > wetHeard_) wetHeard_ = g;
        if (running && (static_cast<uint32_t>(v.pos) & 63u) == 0) followGrid(v, pos);
        outL += loopSample(v, v.pos, 0) * g;
        outR += loopSample(v, v.pos, 1) * g;
        if (++v.pos >= v.len) v.pos = 0;
    }
    return engaged;
}

void Freezer::record(bool running, float l, float r) {
    if (!running || cap_ == 0) return;
    if (recorded_ < cap_) {
        if (recorded_ < fadeInFrames_) {  // comes in from silence, without a click
            const float g = smoothstep(static_cast<float>(recorded_) * fadeInStep_);
            l *= g;
            r *= g;
        }
        ++recorded_;
    }
    ring_[0][write_] = l;
    ring_[1][write_] = r;
    if (++write_ >= cap_) write_ = 0;
}

void Freezer::transportStopped() {
    // Frozen loops park and re-align when the transport starts; released tails end. With the
    // freeze silent, the dry comes back (and is muted again when the frozen loop resumes).
    for (Voice& v : voices_)
        if (v.active && !v.retire) fadeOut(v, v.decaying);
    dryStep_ = fadeInStep_;
    sinceChange_ = 0.0;  // the history before the stop no longer belongs to what plays next
}

void Freezer::relocate() {
    for (Voice& v : voices_)
        if (v.active && !v.retire) fadeOut(v, false);
    sinceChange_ = 0.0;
}

float Freezer::readyFraction() const {
    const double need = settings_.lenBars * spb_;
    if (need <= 0.0) return 0.f;
    return sinceChange_ >= need ? 1.f : static_cast<float>(sinceChange_ / need);
}

bool Freezer::releasing() const {
    return current_ >= 0 && voices_[current_].active && voices_[current_].decaying;
}

float Freezer::headFraction() const {
    if (current_ < 0 || !voices_[current_].active || voices_[current_].retire) return -1.f;
    const Voice& v = voices_[current_];
    return static_cast<float>(v.pos) / static_cast<float>(v.len);
}

double Freezer::frozenBars() const {
    if (current_ < 0 || !voices_[current_].active || voices_[current_].retire) return 0.0;
    return voices_[current_].lenBars;
}

}  // namespace sl
