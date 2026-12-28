#pragma once
// Compile-time constants shared across the core.

namespace sl {

constexpr int kNumChannels = 2;

// Loop buffer capacity: 8 bars of 4/4 down to 60 BPM (4 bars down to 30 BPM). Longer loops are
// truncated.
constexpr float kMaxLoopSeconds = 32.0f;

// Declick fades at starts, stops and jumps, shaped with smoothstep (no slope corners). The
// incoming voice fades in quickly to keep onsets tight; the outgoing tail fades out more gently.
constexpr float kFadeInMs = 3.0f;
constexpr float kFadeOutMs = 5.0f;

// Output soft limiter: untouched below this level, smoothly saturating to a 0 dBFS ceiling above.
constexpr float kLimiterKnee = 0.7079458f;  // -3 dBFS

// --- Freeze ---------------------------------------------------------------------
// Loop seam of a frozen capture: its last kFreezeSeamMs crossfade into the audio heard just
// before its first sample, so the wrap back to the start is continuous (no click on any material).
constexpr float kFreezeSeamMs = 10.0f;

// Released freeze tail, Ambient: fades out over the transition time as the dry swells back, and
// lingers longer when the overdub Amount would keep it (Amount per overdub pass), but at least
// kFreezeMinDecayDb per Freeze Length, so a release ends even at Amount 1.
constexpr float kFreezeMinDecayDb = 6.0f;
// Freeze readiness restarts on a tempo change of more than this (host tempo may wobble slightly).
constexpr double kFreezeTempoChangeBpm = 1.0;
// Released freeze tail, Dancefloor: gone (exponentially, to kFreezeSilence) within one beat.
constexpr double kDanceTailBars = 0.25;
constexpr float kFreezeSilence = 1e-4f;  // -80 dB: a tail is dropped below this gain

}  // namespace sl
