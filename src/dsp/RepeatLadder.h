#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace retrocap {

constexpr int kNumLadderSteps = 15;
constexpr int kDefaultBeatsMultiplier = 4;
constexpr int kStep1Bar = 8;
constexpr int kStep2Bars = 9;
constexpr int kStep4Bars = 10;
constexpr int kStep64Bars = 14;

inline int clampLadderStep(int step) {
    return std::clamp(step, 0, kNumLadderSteps - 1);
}

inline int clampBeatsMultiplier(int beats) {
    return std::clamp(beats, 1, 8);
}

// Steps 0..7: 1/64, 1/32, 1/16, 1/8, 1/4, 1/2, 1, 2 beats
// Steps 8..14: 1, 2, 4, 8, 16, 32, 64 bars (scaled by barBeats)
inline double stepBaseBeats(int step, double barBeats) {
    static constexpr std::array<double, 8> kBeatValues = {
        1.0 / 64.0, 1.0 / 32.0, 1.0 / 16.0, 1.0 / 8.0,
        1.0 / 4.0,  1.0 / 2.0,  1.0,        2.0
    };
    const int s = clampLadderStep(step);
    if (s < 8) {
        return kBeatValues[static_cast<size_t>(s)];
    }
    const double safeBarBeats = (barBeats > 0.0) ? barBeats : 4.0;
    const int barPow = 1 << (s - 8); // 1, 2, 4, 8, 16, 32, 64
    return static_cast<double>(barPow) * safeBarBeats;
}

inline double stepLengthBeats(int step, int beatsMultiplier, double barBeats) {
    (void)barBeats;
    return std::ldexp(1.0, clampLadderStep(step) - kStep1Bar) *
           static_cast<double>(clampBeatsMultiplier(beatsMultiplier));
}

inline const char* stepLabel(int step) {
    static constexpr std::array<const char*, kNumLadderSteps> kLabels = {
        "1/64", "1/32", "1/16", "1/8", "1/4", "1/2", "1 bt", "2 bt",
        "1 bar", "2 bars", "4 bars", "8 bars", "16 bars", "32 bars", "64 bars"
    };
    return kLabels[static_cast<size_t>(clampLadderStep(step))];
}

} // namespace retrocap
