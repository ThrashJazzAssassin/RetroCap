#pragma once

#include "dsp/MidiRingBuffer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace retrocap {

struct MidiWriteParams {
    std::string filePath;
    double sampleRate = 48000.0;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    int64_t exportStartFrame = 0;
    int64_t exportNumFrames = 0;
    uint16_t ppqn = 960;
    int64_t rotationOffsetFrames = 0;
};

bool writeMidiFromRing(const MidiWriteParams& params,
                       const MidiRingBuffer& ring,
                       std::string* errorOut = nullptr);

bool writeMidiFromEvents(const MidiWriteParams& params,
                         const std::vector<MidiEvent>& events,
                         std::string* errorOut = nullptr);

} // namespace retrocap
