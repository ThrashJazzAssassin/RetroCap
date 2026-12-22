#include "dsp/MidiRingBuffer.h"

#include <cstring>

namespace retrocap {

MidiRingBuffer::MidiRingBuffer(size_t capacity) {
    allocate(capacity);
}

void MidiRingBuffer::allocate(size_t capacity) {
    const size_t safeCap = (capacity >= 16) ? capacity : kDefaultCapacity;
    events_.assign(safeCap, MidiEvent{});
    resetMetadata();
}

void MidiRingBuffer::resetMetadata() noexcept {
    writeIdx_ = 0;
    count_ = 0;
    std::memset(heldNotes_, 0, sizeof(heldNotes_));
}

void MidiRingBuffer::push(const MidiEvent& ev) noexcept {
    if (events_.empty()) {
        return;
    }
    events_[writeIdx_] = ev;
    writeIdx_ = (writeIdx_ + 1) % events_.size();
    if (count_ < events_.size()) {
        ++count_;
    }

    if (ev.isNoteOn()) {
        uint16_t& c = heldNotes_[ev.channel()][ev.data1 & 0x7Fu];
        if (c < UINT16_MAX) {
            ++c;
        }
    } else if (ev.isNoteOff()) {
        uint16_t& c = heldNotes_[ev.channel()][ev.data1 & 0x7Fu];
        if (c > 0) {
            --c;
        }
    }
}

bool MidiRingBuffer::hasEventsInFrameRange(int64_t startFrame, int64_t endFrame) const noexcept {
    bool found = false;
    forEachInFrameRange(startFrame, endFrame, [&](const MidiEvent&) {
        found = true;
    });
    return found;
}

// ---- DualMidiRingBuffer ----

void DualMidiRingBuffer::allocate(size_t capacity, int64_t audioCapacityFrames) {
    rings_[0].allocate(capacity);
    rings_[1].allocate(capacity);
    audioCapacityFrames_ = audioCapacityFrames;
    liveRingIdx_ = 0;
    captureRingIdx_ = 0;
    captureActive_ = false;
    captureFrozen_ = false;
    exportPinned_ = false;
    protectedStartFrame_ = 0;
    graceEndFrame_ = 0;
}

void DualMidiRingBuffer::resetMetadata() noexcept {
    rings_[0].resetMetadata();
    rings_[1].resetMetadata();
    liveRingIdx_ = 0;
    captureRingIdx_ = 0;
    captureActive_ = false;
    captureFrozen_ = false;
    exportPinned_ = false;
    protectedStartFrame_ = 0;
    graceEndFrame_ = 0;
}

void DualMidiRingBuffer::freezeCaptureIfNeeded(int64_t absFrame) noexcept {
    if ((!captureActive_ && !exportPinned_) || captureFrozen_) {
        return;
    }
    const bool graceExpired = (absFrame >= graceEndFrame_);
    const bool headroomHit = (audioCapacityFrames_ > 0) &&
                             ((absFrame - protectedStartFrame_) >= (audioCapacityFrames_ - 1));
    if (graceExpired || headroomHit) {
        captureFrozen_ = true;
        liveRingIdx_ = 1 - captureRingIdx_;
    }
}

void DualMidiRingBuffer::advanceFrame(int64_t absFrame) noexcept {
    if (captureActive_ && !captureFrozen_) {
        freezeCaptureIfNeeded(absFrame);
    }
}

void DualMidiRingBuffer::push(const MidiEvent& ev) noexcept {
    if (captureActive_ && !captureFrozen_) {
        freezeCaptureIfNeeded(ev.absFrame);
    }

    if (captureFrozen_ || exportPinned_) {
        rings_[liveRingIdx_].push(ev);
    } else {
        rings_[0].push(ev);
        rings_[1].push(ev);
    }
}

void DualMidiRingBuffer::beginCapture(int64_t protectedStartFrame,
                                      int64_t graceEndFrame,
                                      int64_t currentFrame) noexcept {
    if (exportPinned_) {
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
    freezeCaptureIfNeeded(currentFrame);
}

void DualMidiRingBuffer::updateCaptureBounds(int64_t newProtectedStartFrame,
                                             int64_t newGraceEndFrame,
                                             int64_t currentFrame) noexcept {
    if (!captureActive_) {
        return;
    }
    protectedStartFrame_ = newProtectedStartFrame;
    graceEndFrame_ = newGraceEndFrame;
    if (!captureFrozen_) {
        freezeCaptureIfNeeded(currentFrame);
    }
}

void DualMidiRingBuffer::maybeResumeDualWrite() noexcept {
    if (captureActive_ || exportPinned_) {
        return;
    }
    if (captureFrozen_) {
        rings_[captureRingIdx_].resetMetadata();
        captureFrozen_ = false;
    }
    captureRingIdx_ = liveRingIdx_;
}

void DualMidiRingBuffer::endCapture() noexcept {
    if (!captureActive_) {
        return;
    }
    captureActive_ = false;
    maybeResumeDualWrite();
}

const MidiRingBuffer& DualMidiRingBuffer::pinForExport() noexcept {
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

void DualMidiRingBuffer::unpinExport() noexcept {
    if (!exportPinned_) {
        return;
    }
    exportPinned_ = false;
    maybeResumeDualWrite();
}

const MidiRingBuffer& DualMidiRingBuffer::activeReadRing() const noexcept {
    if (captureActive_ || exportPinned_) {
        return rings_[captureRingIdx_];
    }
    return rings_[liveRingIdx_];
}

} // namespace retrocap
