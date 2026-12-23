#pragma once

#include "dsp/AudioRingBuffer.h"

#include <cstdint>
#include <string>

namespace retrocap {

enum class WavFormat : int {
    Pcm24 = 0,
    Float32 = 1
};

struct WavWriteParams {
    std::string filePath;
    double sampleRate = 48000.0;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    WavFormat format = WavFormat::Float32;
    int64_t exportStartFrame = 0;
    int64_t exportNumFrames = 0;
    int64_t loopStartOffsetFrames = 0;
    int64_t loopLengthFrames = 0;
    int64_t seamCrossfadeFrames = 0;
    bool writeAcidChunk = true;
    int64_t rotationOffsetFrames = 0;
    bool writeBextChunk = false;
    uint64_t bextTimeReference = 0;
    bool writeDownbeatCue = false;
};

bool writeWavFromRing(const WavWriteParams& params,
                      const AudioRingBuffer& ring,
                      std::string* errorOut = nullptr);

bool writeWavFromBuffers(const WavWriteParams& params,
                         const float* left,
                         const float* right,
                         std::string* errorOut = nullptr);

} // namespace retrocap
