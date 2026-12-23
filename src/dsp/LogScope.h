#pragma once

#include "dsp/RepeatLadder.h"

#include <atomic>
#include <cstdint>

namespace retrocap {

class PreviewEngine;

struct ScopeNote {
    float startNormX = 0.0f;
    float endNormX = 0.0f;
    uint8_t pitch = 60;
    uint8_t velocity = 100;
};

struct LogScopeSnapshot {
    static constexpr int kNumBins = 512;
    static constexpr int kMaxNotes = 2048;

    float peakBins[kNumBins]{}; // bin 0 = left edge (64 bars), bin 511 = right edge (NOW)
    ScopeNote notes[kMaxNotes]{};
    int noteCount = 0;
    uint8_t minPitch = 48;
    uint8_t maxPitch = 84;

    double barBeats = 4.0;
    double bpm = 120.0;
    double recordedAgeBeats = 0.0;
    double loopStartAgeBeats = 0.0;
    double loopEndAgeBeats = 0.0;
    double playheadAgeBeats = 0.0;
    double shiftBeats = 0.0;
    double crossfadeMs = 15.0;

    bool previewActive = false;
    bool loopPlaying = false;
    bool hostPlaying = false;
    bool captureFrozen = false;
    bool previewingAudio = false;
    bool previewingMidi = false;
    bool thru = false;
    bool latchMode = true;
    bool bitwigBridgeEnabled = false;
    bool bridgeLinked = false;
    bool committing = false;
    int activeStep = -1;
    int beatsMultiplier = kDefaultBeatsMultiplier;
    int previewMode = 0;
};

// Wait-free triple buffer: audio thread writes to an unused slot and atomically
// publishes (slotIdx | dirtyBit); GUI thread atomically swaps with its read slot.
class LogScopeTripleBuffer {
public:
    LogScopeTripleBuffer() = default;

    LogScopeSnapshot& writeBuffer() noexcept { return slots_[writeIdx_]; }

    void publish() noexcept {
        const uint32_t nextShared = static_cast<uint32_t>(writeIdx_) | kDirtyBit;
        const uint32_t prev = shared_.exchange(nextShared, std::memory_order_acq_rel);
        writeIdx_ = static_cast<int>(prev & kIdxMask);
    }

    bool consume(LogScopeSnapshot& out) noexcept {
        const uint32_t cur = shared_.load(std::memory_order_acquire);
        if ((cur & kDirtyBit) == 0) {
            return false;
        }
        const uint32_t nextShared = static_cast<uint32_t>(readIdx_);
        const uint32_t prev = shared_.exchange(nextShared, std::memory_order_acq_rel);
        readIdx_ = static_cast<int>(prev & kIdxMask);
        out = slots_[readIdx_];
        return true;
    }

    const LogScopeSnapshot& latestRead() const noexcept { return slots_[readIdx_]; }

private:
    static constexpr uint32_t kIdxMask = 0x3u;
    static constexpr uint32_t kDirtyBit = 0x4u;

    LogScopeSnapshot slots_[3]{};
    int writeIdx_ = 0;
    int readIdx_ = 2;
    std::atomic<uint32_t> shared_{1u}; // middle slot starts free
};

void buildLogScopeSnapshot(const PreviewEngine& engine,
                           bool latchMode,
                           LogScopeSnapshot& out) noexcept;

} // namespace retrocap
