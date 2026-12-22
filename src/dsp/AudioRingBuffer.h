#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace retrocap {

class AudioRingBuffer {
public:
    static constexpr double kDefaultBufferSeconds = 176.0; // 160 s (64 bars @ 96 BPM) + 16 s grace headroom
    static constexpr double kMaxBufferSeconds = 272.0;     // 256 s (64 bars @ 60 BPM) + 16 s grace headroom
    static constexpr int64_t kCoarseStride = 128;
    static constexpr int64_t kSuperStride = 2048;

    AudioRingBuffer() = default;

    void allocate(double sampleRate, double bufferSeconds = kDefaultBufferSeconds);

    // O(1) RT-safe metadata reset — performs zero memset of audio or peak arrays.
    void resetMetadata(int64_t startFrame = 0) noexcept;

    void writeSample(int64_t absFrame, float left, float right) noexcept;

    void readSample(int64_t absFrame, float& left, float& right) const noexcept;
    void readSampleLinear(double absFrame, float& left, float& right) const noexcept;

    bool hasFrame(int64_t absFrame) const noexcept;
    int64_t oldestFrame() const noexcept;
    int64_t writeFrame() const noexcept { return writeFrame_; }
    int64_t validFrames() const noexcept;
    int64_t capacityFrames() const noexcept { return capacity_; }
    double sampleRate() const noexcept { return sampleRate_; }

    float peakInRange(int64_t startFrame, int64_t endFrame) const noexcept;

private:
    std::vector<float> left_;
    std::vector<float> right_;
    std::vector<float> coarsePeaks_;
    std::vector<float> superPeaks_;

    double sampleRate_ = 48000.0;
    int64_t capacity_ = 0;
    int64_t coarseCap_ = 0;
    int64_t superCap_ = 0;

    int64_t startFrame_ = 0;
    int64_t writeFrame_ = 0;
    bool hasWritten_ = false;
    int64_t lastCoarseBucket_ = -1;
    int64_t lastSuperBucket_ = -1;
};

// Pure 2-ring zero-copy coordinator with grace-period freeze & export pinning.
// - Idle (!captureActive_ && !exportPinned_): dual-writes to both rings.
// - Trigger: beginCapture(protectedStartFrame, graceEndFrame). Both rings keep
//   recording until absFrame >= graceEndFrame OR absFrame - protectedStartFrame >= capacity - 1.
// - Short stutter cancel before freeze: keeps both rings 100% synced with zero history loss.
// - Post-grace freeze: capture ring stays frozen forever while live ring continues recording.
// - Cancel after freeze: O(1) resetMetadata on capture ring (if not export-pinned) and resume dual-write.
// - Commit: pinForExport() freezes immediately if needed and returns const ref for zero-copy reading.
class DualAudioRingBuffer {
public:
    DualAudioRingBuffer() = default;

    void allocate(double sampleRate, double bufferSeconds = AudioRingBuffer::kDefaultBufferSeconds);
    void resetMetadata(int64_t startFrame = 0) noexcept;

    void writeSample(int64_t absFrame, float left, float right) noexcept;

    void beginCapture(int64_t protectedStartFrame, int64_t graceEndFrame) noexcept;
    void updateCaptureBounds(int64_t newProtectedStartFrame, int64_t newGraceEndFrame) noexcept;
    void endCapture(int64_t currentFrame) noexcept;

    const AudioRingBuffer& pinForExport(int64_t currentFrame) noexcept;
    void unpinExport(int64_t currentFrame) noexcept;

    const AudioRingBuffer& activeReadRing() const noexcept;
    const AudioRingBuffer& liveRing() const noexcept { return rings_[liveRingIdx_]; }
    const AudioRingBuffer& captureRing() const noexcept { return rings_[captureRingIdx_]; }
    int liveRingIndex() const noexcept { return liveRingIdx_; }
    int captureRingIndex() const noexcept { return captureRingIdx_; }

    bool isCaptureActive() const noexcept { return captureActive_; }
    bool isCaptureFrozen() const noexcept { return captureFrozen_; }
    bool isExportPinned() const noexcept { return exportPinned_; }
    int64_t graceEndFrame() const noexcept { return graceEndFrame_; }
    int64_t protectedStartFrame() const noexcept { return protectedStartFrame_; }
    int64_t capacityFrames() const noexcept { return rings_[0].capacityFrames(); }

private:
    void freezeCaptureIfNeeded(int64_t absFrame) noexcept;
    void maybeResumeDualWrite(int64_t currentFrame) noexcept;

    std::array<AudioRingBuffer, 2> rings_{};
    int liveRingIdx_ = 0;
    int captureRingIdx_ = 0;
    bool captureActive_ = false;
    bool captureFrozen_ = false;
    bool exportPinned_ = false;
    int64_t protectedStartFrame_ = 0;
    int64_t graceEndFrame_ = 0;
};

} // namespace retrocap
