#pragma once
// Bar-aligned grid helpers. Positions and lengths are in bars.

#include <cmath>

namespace sl::grid {

// Tolerance for floating-point positions landing just short of a boundary.
constexpr double kEps = 1e-9;

inline double cell(double pos, double len) { return std::floor(pos / len + kEps); }

// True if a multiple of `len` lies in (prev, cur]; `boundary` receives it.
inline bool crossed(double prev, double cur, double len, double& boundary) {
    const double k = cell(cur, len);
    if (k > cell(prev, len)) {
        boundary = k * len;
        return true;
    }
    return false;
}

// Smallest multiple of `len` strictly after `pos`.
inline double nextBoundaryAfter(double pos, double len) { return (cell(pos, len) + 1.0) * len; }

// Largest multiple of `len` at or before `pos`.
inline double boundaryAtOrBefore(double pos, double len) { return cell(pos, len) * len; }

}  // namespace sl::grid
