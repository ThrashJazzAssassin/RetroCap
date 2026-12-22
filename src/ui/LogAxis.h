#pragma once

#include "dsp/RepeatLadder.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace retrocap {

constexpr double kLogAxisMinBeats = 1.0 / 64.0;
// Bar-proportional knee calibrated so 1 bar occupies ~25% of the strip width
// (and bars 1..2, 2..4, 4..8, 8..16, 16..32, 32..64 each span ~11–13%).
constexpr double kLogAxisKneeBars = 0.385;

inline double logAxisMaxBeats(double barBeats) noexcept {
    const double safeBar = (barBeats > 0.0) ? barBeats : 4.0;
    return 64.0 * safeBar;
}

// Smooth, strictly monotonic, analytically invertible right-to-left log transform:
// - ageBeats == 0        -> normX == 1.0 (right edge: NOW)
// - ageBeats == 1 bar    -> normX ~= 0.75 (~25% from right edge)
// - ageBeats == 64 bars  -> normX == 0.0 (left edge: 64 bars ago)
inline double ageToNormX(double ageBeats, double barBeats) noexcept {
    const double safeBar = (barBeats > 0.0) ? barBeats : 4.0;
    const double kneeBeats = kLogAxisKneeBars * safeBar;
    const double maxBeats = 64.0 * safeBar;
    const double clampedAge = std::clamp(ageBeats, 0.0, maxBeats);
    const double denom = std::log2(1.0 + maxBeats / kneeBeats);
    if (denom <= 0.0) {
        return 1.0;
    }
    return 1.0 - (std::log2(1.0 + clampedAge / kneeBeats) / denom);
}

inline double normXToAge(double normX, double barBeats) noexcept {
    const double safeBar = (barBeats > 0.0) ? barBeats : 4.0;
    const double kneeBeats = kLogAxisKneeBars * safeBar;
    const double maxBeats = 64.0 * safeBar;
    const double u = std::clamp(normX, 0.0, 1.0);
    const double denom = std::log2(1.0 + maxBeats / kneeBeats);
    return kneeBeats * (std::exp2((1.0 - u) * denom) - 1.0);
}

inline float ageToPixelX(double ageBeats, double barBeats, float leftPx, float widthPx) noexcept {
    return leftPx + static_cast<float>(ageToNormX(ageBeats, barBeats)) * widthPx;
}

inline double pixelXToAge(float px, double barBeats, float leftPx, float widthPx) noexcept {
    if (widthPx <= 0.0f) {
        return 0.0;
    }
    const double u = (static_cast<double>(px) - static_cast<double>(leftPx)) / static_cast<double>(widthPx);
    return normXToAge(u, barBeats);
}

inline int ageToNearestStep(double ageBeats, double barBeats) noexcept {
    const double safeAge = std::max(stepBaseBeats(0, barBeats) * 0.5, ageBeats);
    const double logAge = std::log2(safeAge);
    int bestStep = 0;
    double bestDist = std::numeric_limits<double>::infinity();
    for (int s = 0; s < kNumLadderSteps; ++s) {
        const double b = stepBaseBeats(s, barBeats);
        const double dist = std::fabs(logAge - std::log2(b));
        if (dist < bestDist) {
            bestDist = dist;
            bestStep = s;
        }
    }
    return bestStep;
}

} // namespace retrocap
