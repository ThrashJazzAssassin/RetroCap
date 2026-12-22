#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace retrocap {

struct MidiEvent {
    int64_t absFrame = 0;
    double absBeat = 0.0;
    uint8_t status = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;

    uint8_t messageType() const noexcept { return status & 0xF0u; }
    uint8_t channel() const noexcept { return status & 0x0Fu; }
    bool isNoteOn() const noexcept { return (status & 0xF0u) == 0x90u && data2 > 0; }
    bool isNoteOff() const noexcept {
        return (status & 0xF0u) == 0x80u || ((status & 0xF0u) == 0x90u && data2 == 0);
    }
};

class MidiRingBuffer {
public:
    static constexpr size_t kDefaultCapacity = 65536;

    MidiRingBuffer() = default;
    explicit MidiRingBuffer(size_t capacity);

    void allocate(size_t capacity = kDefaultCapacity);
    void resetMetadata() noexcept;

    void push(const MidiEvent& ev) noexcept;

    bool hasEventsInFrameRange(int64_t startFrame, int64_t endFrame) const noexcept;

    template <typename Callback>
    void forEachInFrameRange(int64_t startFrame, int64_t endFrame, Callback&& cb) const {
        if (count_ == 0 || endFrame <= startFrame) {
            return;
        }
        const size_t cap = events_.size();
        const size_t oldest = (count_ == cap) ? writeIdx_ : 0;

        // Binary search for first event with absFrame >= startFrame.
        size_t lo = 0;
        size_t hi = count_;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            const MidiEvent& ev = events_[(oldest + mid) % cap];
            if (ev.absFrame < startFrame) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }

        for (size_t i = lo; i < count_; ++i) {
            const MidiEvent& ev = events_[(oldest + i) % cap];
            if (ev.absFrame >= endFrame) {
                break;
            }
            cb(ev);
        }
    }

    bool isNoteHeld(uint8_t channel, uint8_t key) const noexcept {
        return heldNotes_[channel & 0x0Fu][key & 0x7Fu] > 0;
    }

    size_t size() const noexcept { return count_; }
    size_t capacity() const noexcept { return events_.size(); }

private:
    std::vector<MidiEvent> events_;
    size_t writeIdx_ = 0;
    size_t count_ = 0;
    uint16_t heldNotes_[16][128]{};
};

// Pure 2-ring zero-copy MIDI coordinator mirroring DualAudioRingBuffer's state machine.
class DualMidiRingBuffer {
public:
    DualMidiRingBuffer() = default;

    void allocate(size_t capacity = MidiRingBuffer::kDefaultCapacity,
                  int64_t audioCapacityFrames = 0);
    void setAudioCapacityFrames(int64_t audioCapacityFrames) noexcept {
        audioCapacityFrames_ = audioCapacityFrames;
    }
    void resetMetadata() noexcept;

    void advanceFrame(int64_t absFrame) noexcept;
    void push(const MidiEvent& ev) noexcept;

    void beginCapture(int64_t protectedStartFrame, int64_t graceEndFrame, int64_t currentFrame) noexcept;
    void updateCaptureBounds(int64_t newProtectedStartFrame, int64_t newGraceEndFrame, int64_t currentFrame) noexcept;
    void endCapture() noexcept;

    const MidiRingBuffer& pinForExport() noexcept;
    void unpinExport() noexcept;

    const MidiRingBuffer& activeReadRing() const noexcept;
    const MidiRingBuffer& liveRing() const noexcept { return rings_[liveRingIdx_]; }
    const MidiRingBuffer& captureRing() const noexcept { return rings_[captureRingIdx_]; }

    bool isCaptureActive() const noexcept { return captureActive_; }
    bool isCaptureFrozen() const noexcept { return captureFrozen_; }
    bool isExportPinned() const noexcept { return exportPinned_; }

private:
    void freezeCaptureIfNeeded(int64_t absFrame) noexcept;
    void maybeResumeDualWrite() noexcept;

    std::array<MidiRingBuffer, 2> rings_{};
    int liveRingIdx_ = 0;
    int captureRingIdx_ = 0;
    bool captureActive_ = false;
    bool captureFrozen_ = false;
    bool exportPinned_ = false;
    int64_t protectedStartFrame_ = 0;
    int64_t graceEndFrame_ = 0;
    int64_t audioCapacityFrames_ = 0;
};

} // namespace retrocap
