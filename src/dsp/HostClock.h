#pragma once

#include "dsp/MusicalTime.h"

#include <cmath>
#include <cstdint>

namespace retrocap {

struct TransportInfo {
    double sampleRate = 48000.0;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    bool isPlaying = false;
    bool hasBeatPos = false;
    double songPosBeats = 0.0;
};

class HostClock {
public:
    static constexpr double kSeekThresholdBeats = 0.0625;

    void reset(double sampleRate = 48000.0) {
        sampleRate_ = (sampleRate > 1.0) ? sampleRate : 48000.0;
        bpm_ = 120.0;
        timeSigNum_ = 4;
        timeSigDen_ = 4;
        barBeats_ = 4.0;
        beatsPerSample_ = samplesToBeats(1.0, bpm_, sampleRate_);
        isPlaying_ = false;
        prevIsPlaying_ = false;
        transportStarted_ = false;
        transportStopped_ = false;
        hasBeatPos_ = false;
        seekDetected_ = false;
        totalFrames_ = 0;
        continuousBeats_ = 0.0;
        blockStartHostBeat_ = 0.0;
        expectedNextHostBeat_ = 0.0;
        hasExpectedHostBeat_ = false;
        hasLastPlayingPos_ = false;
        lastPlayingFrame_ = 0;
        lastPlayingHostBeat_ = 0.0;
    }

    void beginBlock(const TransportInfo& info, int numSamples) {
        sampleRate_ = (info.sampleRate > 1.0) ? info.sampleRate : sampleRate_;
        bpm_ = (info.bpm > 1.0) ? info.bpm : bpm_;
        timeSigNum_ = (info.timeSigNum > 0) ? info.timeSigNum : 4;
        timeSigDen_ = (info.timeSigDen > 0) ? info.timeSigDen : 4;
        barBeats_ = barLengthBeats(timeSigNum_, timeSigDen_);
        beatsPerSample_ = samplesToBeats(1.0, bpm_, sampleRate_);
        prevIsPlaying_ = isPlaying_;
        isPlaying_ = info.isPlaying;
        transportStarted_ = (!prevIsPlaying_ && isPlaying_);
        transportStopped_ = (prevIsPlaying_ && !isPlaying_);
        hasBeatPos_ = info.hasBeatPos;
        seekDetected_ = false;

        if (info.hasBeatPos) {
            if (hasExpectedHostBeat_ && info.isPlaying) {
                const double diff = std::fabs(info.songPosBeats - expectedNextHostBeat_);
                if (diff > kSeekThresholdBeats) {
                    seekDetected_ = true;
                }
            }
            blockStartHostBeat_ = info.songPosBeats;
        } else {
            blockStartHostBeat_ = continuousBeats_;
        }

        (void)numSamples;
    }

    void endBlock(int numSamples) {
        if (numSamples < 0) {
            return;
        }
        const double deltaBeats = static_cast<double>(numSamples) * beatsPerSample_;
        totalFrames_ += static_cast<int64_t>(numSamples);
        continuousBeats_ += deltaBeats;

        if (hasBeatPos_) {
            if (isPlaying_) {
                expectedNextHostBeat_ = blockStartHostBeat_ + deltaBeats;
                hasLastPlayingPos_ = true;
                lastPlayingFrame_ = totalFrames_;
                lastPlayingHostBeat_ = expectedNextHostBeat_;
            } else {
                expectedNextHostBeat_ = blockStartHostBeat_;
            }
            blockStartHostBeat_ = expectedNextHostBeat_;
            hasExpectedHostBeat_ = true;
        }
    }

    int64_t totalFrames() const { return totalFrames_; }
    int64_t frameAtSample(int sampleIndex) const { return totalFrames_ + sampleIndex; }

    double continuousBeats() const { return continuousBeats_; }
    double continuousBeatAtSample(int sampleIndex) const {
        return continuousBeats_ + static_cast<double>(sampleIndex) * beatsPerSample_;
    }

    double hostBeatAtSample(int sampleIndex) const {
        if (hasBeatPos_) {
            return blockStartHostBeat_ + (isPlaying_ ? static_cast<double>(sampleIndex) * beatsPerSample_ : 0.0);
        }
        return continuousBeatAtSample(sampleIndex);
    }

    double beatsPerSample() const { return beatsPerSample_; }
    double barBeats() const { return barBeats_; }
    double bpm() const { return bpm_; }
    double sampleRate() const { return sampleRate_; }
    int timeSigNum() const { return timeSigNum_; }
    int timeSigDen() const { return timeSigDen_; }
    bool isPlaying() const { return isPlaying_; }
    bool transportStarted() const { return transportStarted_; }
    bool transportStopped() const { return transportStopped_; }
    bool hasLastPlayingPos() const { return hasLastPlayingPos_; }
    int64_t lastPlayingFrame() const { return lastPlayingFrame_; }
    double lastPlayingHostBeat() const { return lastPlayingHostBeat_; }
    bool hasBeatPos() const { return hasBeatPos_; }
    bool seekDetected() const { return seekDetected_; }

private:
    double sampleRate_ = 48000.0;
    double bpm_ = 120.0;
    int timeSigNum_ = 4;
    int timeSigDen_ = 4;
    double barBeats_ = 4.0;
    double beatsPerSample_ = 120.0 / (60.0 * 48000.0);
    bool isPlaying_ = false;
    bool prevIsPlaying_ = false;
    bool transportStarted_ = false;
    bool transportStopped_ = false;
    bool hasBeatPos_ = false;
    bool seekDetected_ = false;
    int64_t totalFrames_ = 0;
    double continuousBeats_ = 0.0;
    double blockStartHostBeat_ = 0.0;
    double expectedNextHostBeat_ = 0.0;
    bool hasExpectedHostBeat_ = false;
    bool hasLastPlayingPos_ = false;
    int64_t lastPlayingFrame_ = 0;
    double lastPlayingHostBeat_ = 0.0;
};

} // namespace retrocap
