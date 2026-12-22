#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>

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

// Pure power-of-2 geometric ladder across all 15 steps relative to barBeats (step 8 = 1 * barBeats).
inline double stepBaseBeats(int step, double barBeats) {
    const double safeBarBeats = (barBeats > 0.0) ? barBeats : static_cast<double>(kDefaultBeatsMultiplier);
    return std::ldexp(1.0, clampLadderStep(step) - kStep1Bar) * safeBarBeats;
}

inline double stepLengthBeats(int step, int beatsMultiplier, double barBeats) {
    (void)barBeats;
    return stepBaseBeats(step, static_cast<double>(clampBeatsMultiplier(beatsMultiplier)));
}

inline const char* stepLabel(int step) {
    static constexpr std::array<const char*, kNumLadderSteps> kLabels = {
        "1/64", "1/32", "1/16", "1/8", "1/4", "1/2", "1 bt", "2 bt",
        "1 bar", "2 bars", "4 bars", "8 bars", "16 bars", "32 bars", "64 bars"
    };
    return kLabels[static_cast<size_t>(clampLadderStep(step))];
}

inline void formatStepLabel(int step, int beatsMultiplier, char* buf, size_t cap) noexcept {
    if (!buf || cap == 0) {
        return;
    }
    const int s = clampLadderStep(step);
    const int beats = clampBeatsMultiplier(beatsMultiplier);
    if (beats == kDefaultBeatsMultiplier) {
        std::snprintf(buf, cap, "%s", stepLabel(s));
        return;
    }
    if (s >= kStep1Bar) {
        const int totalBeats = beats << (s - kStep1Bar);
        std::snprintf(buf, cap, "%d bt", totalBeats);
        return;
    }
    int num = beats;
    int den = 1 << (kStep1Bar - s);
    while ((num & 1) == 0 && den > 1) {
        num >>= 1;
        den >>= 1;
    }
    if (den == 1) {
        std::snprintf(buf, cap, "%d bt", num);
    } else {
        std::snprintf(buf, cap, "%d/%d bt", num, den);
    }
}

} // namespace retrocap
