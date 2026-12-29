#pragma once

namespace sl::dsp {

// sin(x * pi / 2) for a fade position 0..1, to within 4e-6. Runs for every sample of a fade, where
// the library's sine takes too long.
inline float equalPower(float x) {
    if (x >= 1.f) return 1.f;
    if (x <= 0.f) return 0.f;
    const float s = x * x;
    return x * (1.57079633f +
                s * (-0.64596410f + s * (0.07969263f + s * (-0.00468175f + s * 0.00016044f))));
}

}  // namespace sl::dsp
