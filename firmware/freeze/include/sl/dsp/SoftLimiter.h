#pragma once
// Output safety stage: memoryless soft-knee clipper with a 0 dBFS ceiling.
//   |x| <= knee : y = x                                   (bit-exact)
//   |x| >  knee : y = sign(x) * (knee + (1-knee) * tanh((|x|-knee) / (1-knee)))
// Slope is exactly 1 at the knee (no corner) and the output approaches but never exceeds 1.

#include <cmath>

namespace sl::dsp {

inline float softLimit(float x, float knee) {
    const float a = std::fabs(x);
    if (a <= knee) return x;
    const float room = 1.f - knee;
    const float y = knee + room * std::tanh((a - knee) / room);
    return x < 0.f ? -y : y;
}

// Feedback-safe variant for writing into a loop buffer: sum = base + added, where base is what
// the buffer already holds (after feedback). Only the part of the sum that the new input pushes
// beyond |base| is limited, so material that is already in the buffer passes through unchanged on
// every pass (no cumulative squashing at Amount 1), while new input can never take the buffer
// past 0 dBFS. Requires |base| <= 1, which holds when every write goes through this function.
inline float softLimitAdded(float base, float sum, float knee) {
    const float a = std::fabs(sum);
    const float b = std::fabs(base);
    if (a <= knee || a <= b) return sum;
    float y = softLimit(a, knee);
    if (y < b) y = b;  // never below what was already there: continuous at a == b
    return sum < 0.f ? -y : y;
}

}  // namespace sl::dsp
