#pragma once
// Freeze LED brightness for hardware with a single-colour LED (Hothouse), 0..1.
//
//   Armed / Release armed: fast blink (waiting for the bar).
//   Ready:                 on while frozen, off otherwise.
//   Not ready (a Freeze Length has not been heard since the last change, transport running, not
//                          frozen): slow dim pulse. Not shown while frozen, where the next
//                          press only releases.

#include <cmath>

#include "sl/Engine.h"

namespace sl {

constexpr double kFreezeLedBlinkHz = 6.0;
constexpr double kFreezeLedPulseHz = 1.0;

inline float freezeLed(const EngineStatus& s, double seconds) {
    const bool frozen = s.freeze == FreezeState::Frozen;
    if (s.freeze == FreezeState::Armed || s.freeze == FreezeState::ReleaseArmed) {
        const double ph = seconds * kFreezeLedBlinkHz;
        return ph - std::floor(ph) < 0.5 ? 1.f : 0.f;
    }
    if (!frozen && s.running && s.freezeReady < 1.f) {
        const double ph = seconds * kFreezeLedPulseHz;
        const float tri = static_cast<float>(1.0 - std::fabs(2.0 * (ph - std::floor(ph)) - 1.0));  // 0..1..0
        return 0.05f + 0.35f * tri;
    }
    return frozen ? 1.f : 0.f;
}

}  // namespace sl
