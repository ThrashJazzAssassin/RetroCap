#pragma once

#include <cmath>
#include <cstdint>

namespace retrocap {

inline double wrapPositive(double value, double period) {
    if (period <= 0.0) {
        return 0.0;
    }
    double r = std::fmod(value, period);
    if (r < 0.0) {
        r += period;
    }
    if (r >= period) {
        r = 0.0;
    }
    return r;
}

inline int64_t wrapIndex(int64_t index, int64_t capacity) {
    if (capacity <= 0) {
        return 0;
    }
    int64_t r = index % capacity;
    if (r < 0) {
        r += capacity;
    }
    return r;
}

inline double barLengthBeats(int timeSigNum, int timeSigDen) {
    const int num = (timeSigNum > 0) ? timeSigNum : 4;
    const int den = (timeSigDen > 0) ? timeSigDen : 4;
    return static_cast<double>(num) * (4.0 / static_cast<double>(den));
}

inline double beatsToSamples(double beats, double bpm, double sampleRate) {
    const double safeBpm = (bpm > 1.0) ? bpm : 120.0;
    const double safeSr = (sampleRate > 1.0) ? sampleRate : 48000.0;
    return beats * (60.0 / safeBpm) * safeSr;
}

inline double samplesToBeats(double samples, double bpm, double sampleRate) {
    const double safeBpm = (bpm > 1.0) ? bpm : 120.0;
    const double safeSr = (sampleRate > 1.0) ? sampleRate : 48000.0;
    return samples * (safeBpm / (60.0 * safeSr));
}

// First aligned downbeat inside [loopStartBeats, loopStartBeats + loopLengthBeats).
// For bar-or-longer loops (and sub-bar loops that cross a bar line), aligns to barBeats.
// For sub-bar loops with no internal bar downbeat, aligns to the loop length if it evenly
// divides barBeats, or otherwise to the quarter-note beat grid.
// Falls back to loopStartBeats if no grid line lies inside the loop.
inline double computeInternalBarPlayStart(double loopStartBeats,
                                          double loopLengthBeats,
                                          double barBeats) {
    constexpr double kEps = 1e-9;
    if (barBeats <= 0.0 || loopLengthBeats <= 0.0) {
        return loopStartBeats;
    }
    const double candidate = std::ceil((loopStartBeats - kEps) / barBeats) * barBeats;
    if (candidate >= loopStartBeats - kEps &&
        candidate < loopStartBeats + loopLengthBeats - kEps) {
        return candidate;
    }
    // Step 2: sub-bar alignment when no bar downbeat lies inside the loop.
    const double ratio = barBeats / loopLengthBeats;
    const double rounded = std::round(ratio);
    if (rounded >= 2.0 && std::fabs(ratio - rounded) < 1e-4) {
        const double subCand = std::ceil((loopStartBeats - kEps) / loopLengthBeats) * loopLengthBeats;
        if (subCand >= loopStartBeats - kEps &&
            subCand < loopStartBeats + loopLengthBeats - kEps) {
            return subCand;
        }
    } else {
        const double beatCand = std::ceil(loopStartBeats - kEps);
        if (beatCand >= loopStartBeats - kEps &&
            beatCand < loopStartBeats + loopLengthBeats - kEps) {
            return beatCand;
        }
    }
    return loopStartBeats;
}

inline double computeInternalBarPlayStartOffset(double loopStartBeats,
                                                double loopLengthBeats,
                                                double barBeats) {
    return computeInternalBarPlayStart(loopStartBeats, loopLengthBeats, barBeats) - loopStartBeats;
}

} // namespace retrocap
