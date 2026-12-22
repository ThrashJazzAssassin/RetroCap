#include "dsp/AudioRingBuffer.h"

#include "dsp/MusicalTime.h"

#include <algorithm>
#include <cmath>

namespace retrocap {

void AudioRingBuffer::allocate(double sampleRate, double bufferSeconds) {
    sampleRate_ = (sampleRate > 1.0) ? sampleRate : 48000.0;
    const double clampedSeconds = std::clamp(bufferSeconds, 1.0, kMaxBufferSeconds);
    capacity_ = std::max<int64_t>(2048, static_cast<int64_t>(std::llround(sampleRate_ * clampedSeconds)));
    coarseCap_ = (capacity_ + kCoarseStride - 1) / kCoarseStride;
    superCap_ = (capacity_ + kSuperStride - 1) / kSuperStride;

    left_.assign(static_cast<size_t>(capacity_), 0.0f);
    right_.assign(static_cast<size_t>(capacity_), 0.0f);
    coarsePeaks_.assign(static_cast<size_t>(coarseCap_), 0.0f);
    superPeaks_.assign(static_cast<size_t>(superCap_), 0.0f);

    resetMetadata(0);
}

void AudioRingBuffer::resetMetadata(int64_t startFrame) noexcept {
    startFrame_ = startFrame;
    writeFrame_ = startFrame;
    hasWritten_ = false;
    lastCoarseBucket_ = -1;
    lastSuperBucket_ = -1;
}

void AudioRingBuffer::writeSample(int64_t absFrame, float left, float right) noexcept {
    if (capacity_ <= 0) {
        return;
    }

    if (!hasWritten_) {
        startFrame_ = absFrame;
        hasWritten_ = true;
    }

    const int64_t idx = wrapIndex(absFrame, capacity_);
    left_[static_cast<size_t>(idx)] = left;
    right_[static_cast<size_t>(idx)] = right;

    const float mag = std::max(std::fabs(left), std::fabs(right));

    // Lazy bucket reset guarantees O(1) resetMetadata() without leaking stale peaks.
    const int64_t coarseBucket = idx / kCoarseStride;
    const int64_t absCoarseBucket = (absFrame >= 0) ? (absFrame / kCoarseStride) : -1;
    if (absCoarseBucket != lastCoarseBucket_) {
        coarsePeaks_[static_cast<size_t>(coarseBucket)] = mag;
        lastCoarseBucket_ = absCoarseBucket;
    } else if (mag > coarsePeaks_[static_cast<size_t>(coarseBucket)]) {
        coarsePeaks_[static_cast<size_t>(coarseBucket)] = mag;
    }

    const int64_t superBucket = idx / kSuperStride;
    const int64_t absSuperBucket = (absFrame >= 0) ? (absFrame / kSuperStride) : -1;
    if (absSuperBucket != lastSuperBucket_) {
        superPeaks_[static_cast<size_t>(superBucket)] = mag;
        lastSuperBucket_ = absSuperBucket;
    } else if (mag > superPeaks_[static_cast<size_t>(superBucket)]) {
        superPeaks_[static_cast<size_t>(superBucket)] = mag;
    }

    if (absFrame + 1 > writeFrame_) {
        writeFrame_ = absFrame + 1;
    }
}

void AudioRingBuffer::readSample(int64_t absFrame, float& left, float& right) const noexcept {
    if (!hasFrame(absFrame)) {
        left = 0.0f;
        right = 0.0f;
        return;
    }
    const int64_t idx = wrapIndex(absFrame, capacity_);
    left = left_[static_cast<size_t>(idx)];
    right = right_[static_cast<size_t>(idx)];
}

void AudioRingBuffer::readSampleLinear(double absFrame, float& left, float& right) const noexcept {
    const int64_t f0 = static_cast<int64_t>(std::floor(absFrame));
    const float frac = static_cast<float>(absFrame - static_cast<double>(f0));
    float l0 = 0.0f, r0 = 0.0f, l1 = 0.0f, r1 = 0.0f;
    readSample(f0, l0, r0);
    readSample(f0 + 1, l1, r1);
    left = l0 + (l1 - l0) * frac;
    right = r0 + (r1 - r0) * frac;
}

bool AudioRingBuffer::hasFrame(int64_t absFrame) const noexcept {
    if (!hasWritten_ || capacity_ <= 0) {
        return false;
    }
    return absFrame >= oldestFrame() && absFrame < writeFrame_;
}

int64_t AudioRingBuffer::oldestFrame() const noexcept {
    if (!hasWritten_ || capacity_ <= 0) {
        return writeFrame_;
    }
    const int64_t wrappedOldest = writeFrame_ - capacity_;
    return (wrappedOldest > startFrame_) ? wrappedOldest : startFrame_;
}

int64_t AudioRingBuffer::validFrames() const noexcept {
    if (!hasWritten_) {
        return 0;
    }
    return writeFrame_ - oldestFrame();
}

float AudioRingBuffer::peakInRange(int64_t startFrame, int64_t endFrame) const noexcept {
    if (!hasWritten_ || capacity_ <= 0 || endFrame <= startFrame) {
        return 0.0f;
    }
    const int64_t s = std::max(startFrame, oldestFrame());
    const int64_t e = std::min(endFrame, writeFrame_);
    if (e <= s) {
        return 0.0f;
    }

    float peak = 0.0f;
    const int64_t len = e - s;
    if (len >= kSuperStride * 2) {
        int64_t f = s;
        while (f < e) {
            const int64_t idx = wrapIndex(f, capacity_);
            const int64_t remInBucket = kSuperStride - (idx % kSuperStride);
            if ((idx % kSuperStride) == 0 && (f + kSuperStride) <= e) {
                peak = std::max(peak, superPeaks_[static_cast<size_t>(idx / kSuperStride)]);
                f += kSuperStride;
            } else {
                const int64_t stepEnd = std::min(e, f + remInBucket);
                for (; f < stepEnd; ++f) {
                    const int64_t si = wrapIndex(f, capacity_);
                    peak = std::max(peak, std::max(std::fabs(left_[static_cast<size_t>(si)]),
                                                   std::fabs(right_[static_cast<size_t>(si)])));
                }
            }
        }
        return peak;
    }

    if (len >= kCoarseStride * 2) {
        int64_t f = s;
        while (f < e) {
            const int64_t idx = wrapIndex(f, capacity_);
            const int64_t remInBucket = kCoarseStride - (idx % kCoarseStride);
            if ((idx % kCoarseStride) == 0 && (f + kCoarseStride) <= e) {
                peak = std::max(peak, coarsePeaks_[static_cast<size_t>(idx / kCoarseStride)]);
                f += kCoarseStride;
            } else {
                const int64_t stepEnd = std::min(e, f + remInBucket);
                for (; f < stepEnd; ++f) {
                    const int64_t si = wrapIndex(f, capacity_);
                    peak = std::max(peak, std::max(std::fabs(left_[static_cast<size_t>(si)]),
                                                   std::fabs(right_[static_cast<size_t>(si)])));
                }
            }
        }
        return peak;
    }

    for (int64_t f = s; f < e; ++f) {
        const int64_t idx = wrapIndex(f, capacity_);
        peak = std::max(peak, std::max(std::fabs(left_[static_cast<size_t>(idx)]),
                                       std::fabs(right_[static_cast<size_t>(idx)])));
    }
    return peak;
}

// ---- DualAudioRingBuffer ----

void DualAudioRingBuffer::allocate(double sampleRate, double bufferSeconds) {
    rings_[0].allocate(sampleRate, bufferSeconds);
    rings_[1].allocate(sampleRate, bufferSeconds);
    liveRingIdx_ = 0;
    captureRingIdx_ = 0;
    captureActive_ = false;
    captureFrozen_ = false;
    exportPinned_ = false;
    protectedStartFrame_ = 0;
    graceEndFrame_ = 0;
}

void DualAudioRingBuffer::resetMetadata(int64_t startFrame) noexcept {
    rings_[0].resetMetadata(startFrame);
    rings_[1].resetMetadata(startFrame);
    liveRingIdx_ = 0;
    captureRingIdx_ = 0;
    captureActive_ = false;
    captureFrozen_ = false;
    exportPinned_ = false;
    protectedStartFrame_ = startFrame;
    graceEndFrame_ = startFrame;
}

void DualAudioRingBuffer::freezeCaptureIfNeeded(int64_t absFrame) noexcept {
    if ((!captureActive_ && !exportPinned_) || captureFrozen_) {
        return;
    }
    const int64_t cap = rings_[captureRingIdx_].capacityFrames();
    const bool graceExpired = (absFrame >= graceEndFrame_);
    const bool headroomHit = (cap > 0) && ((absFrame - protectedStartFrame_) >= (cap - 1));
    if (graceExpired || headroomHit) {
        captureFrozen_ = true;
        liveRingIdx_ = 1 - captureRingIdx_;
    }
}

void DualAudioRingBuffer::writeSample(int64_t absFrame, float left, float right) noexcept {
    if (captureActive_ && !captureFrozen_) {
        freezeCaptureIfNeeded(absFrame);
    }

    if (captureFrozen_ || exportPinned_) {
        // Capture ring is frozen & protected; only the live ring keeps recording.
        rings_[liveRingIdx_].writeSample(absFrame, left, right);
    } else {
        // Idle OR inside grace period: dual-write to both rings (zero copy).
        rings_[0].writeSample(absFrame, left, right);
        rings_[1].writeSample(absFrame, left, right);
    }
}

void DualAudioRingBuffer::beginCapture(int64_t protectedStartFrame, int64_t graceEndFrame) noexcept {
    if (exportPinned_) {
        // An export is still reading the pinned capture ring; capture must use the live ring.
        captureRingIdx_ = liveRingIdx_;
        captureActive_ = true;
        captureFrozen_ = true;
        protectedStartFrame_ = protectedStartFrame;
        graceEndFrame_ = graceEndFrame;
        return;
    }

    captureRingIdx_ = liveRingIdx_;
    captureActive_ = true;
    captureFrozen_ = false;
    protectedStartFrame_ = protectedStartFrame;
    graceEndFrame_ = graceEndFrame;

    // Immediately clamp if already at capacity headroom.
    freezeCaptureIfNeeded(rings_[captureRingIdx_].writeFrame());
}

void DualAudioRingBuffer::updateCaptureBounds(int64_t newProtectedStartFrame, int64_t newGraceEndFrame) noexcept {
    if (!captureActive_) {
        return;
    }
    protectedStartFrame_ = newProtectedStartFrame;
    graceEndFrame_ = newGraceEndFrame;
    if (!captureFrozen_) {
        freezeCaptureIfNeeded(rings_[captureRingIdx_].writeFrame());
    }
}

void DualAudioRingBuffer::maybeResumeDualWrite(int64_t currentFrame) noexcept {
    if (captureActive_ || exportPinned_) {
        return;
    }
    if (captureFrozen_) {
        // Capture ring was frozen; O(1) reset so dual-writing refills it cleanly.
        rings_[captureRingIdx_].resetMetadata(currentFrame);
        captureFrozen_ = false;
    }
    captureRingIdx_ = liveRingIdx_;
}

void DualAudioRingBuffer::endCapture(int64_t currentFrame) noexcept {
    if (!captureActive_) {
        return;
    }
    captureActive_ = false;
    maybeResumeDualWrite(currentFrame);
}

const AudioRingBuffer& DualAudioRingBuffer::pinForExport(int64_t currentFrame) noexcept {
    (void)currentFrame;
    if (!exportPinned_) {
        if (!captureActive_) {
            captureRingIdx_ = liveRingIdx_;
        }
        if (!captureFrozen_) {
            captureFrozen_ = true;
            liveRingIdx_ = 1 - captureRingIdx_;
        }
        exportPinned_ = true;
    }
    return rings_[captureRingIdx_];
}

void DualAudioRingBuffer::unpinExport(int64_t currentFrame) noexcept {
    if (!exportPinned_) {
        return;
    }
    exportPinned_ = false;
    maybeResumeDualWrite(currentFrame);
}

const AudioRingBuffer& DualAudioRingBuffer::activeReadRing() const noexcept {
    if (captureActive_ || exportPinned_) {
        return rings_[captureRingIdx_];
    }
    return rings_[liveRingIdx_];
}

} // namespace retrocap
