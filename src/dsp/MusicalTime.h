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

// First bar downbeat inside [loopStartBeats, loopStartBeats + loopLengthBeats).
// Falls back to loopStartBeats if no bar downbeat lies inside the loop.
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
    return loopStartBeats;
}

inline double computeInternalBarPlayStartOffset(double loopStartBeats,
                                                double loopLengthBeats,
                                                double barBeats) {
    return computeInternalBarPlayStart(loopStartBeats, loopLengthBeats, barBeats) - loopStartBeats;
}

} // namespace retrocap
