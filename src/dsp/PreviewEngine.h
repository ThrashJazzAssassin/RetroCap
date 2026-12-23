#pragma once

#include "dsp/AudioRingBuffer.h"
#include "dsp/HostClock.h"
#include "dsp/MidiRingBuffer.h"
#include "dsp/RepeatLadder.h"

#include <cstdint>

namespace retrocap {

enum class PreviewMode : int {
    Auto = 0,
    Audio = 1,
    Midi = 2,
    Both = 3
};

enum class LengthMode : int {
    Sync = 0,
    Grid = 1,
    End = 2,
    Now = 3
};

enum class SnapMode : int {
    Off = 0,
    Beat = 1,
    Bar = 2
};

struct PreviewParams {
    PreviewMode previewMode = PreviewMode::Auto;
    LengthMode lengthMode = LengthMode::Sync;
    SnapMode snapMode = SnapMode::Off;
    int beatsMultiplier = kDefaultBeatsMultiplier;
    double shiftBeats = 0.0;
    double crossfadeMs = 15.0;
    bool thru = false;
    double bufferSeconds = AudioRingBuffer::kDefaultBufferSeconds;
};

struct CaptureExportBounds {
    int64_t loopStartFrame = 0;
    int64_t loopLengthFrames = 0;
    double loopStartBeats = 0.0;
    double loopLengthBeats = 0.0;
    double hostLoopStartBeat = 0.0;
    double playStartBeats = 0.0;
    double playStartOffsetBeats = 0.0;
    int step = kStep4Bars;
    bool valid = false;
};

class PreviewEngine {
public:
    static constexpr double kDeclickMs = 20.0;
    static constexpr double kMinGraceSeconds = 0.5;
    static constexpr int kGraceBars = 4;

    PreviewEngine() = default;

    void prepare(double sampleRate, double bufferSeconds = AudioRingBuffer::kDefaultBufferSeconds);
    void reset();

    void setParams(const PreviewParams& params);
    const PreviewParams& params() const noexcept { return params_; }
    void setShiftBeats(double shiftBeats);

    // Unified power-of-2 ladder API (steps 0..14).
    // Calling triggerStep with the currently active step toggles preview OFF.
    // Calling with a different step live-resizes according to LengthMode.
    void triggerStep(int step);
    // Starts preview when idle, resizes when active on a different step,
    // and is a no-op when active on the same step (never cancels).
    void selectStep(int step);
    void stepDelta(int delta);
    void toggleLastStep();
    void cancelPreview();
    void setLoopPlaying(bool playing);
    void toggleLoopPlaying();

    // Schedule quantized release back to live passthrough at the given host beat.
    void scheduleReleaseAtBeat(double launchHostBeat);
    void clearScheduledRelease();

    // Zero-copy commit pin/unpin helpers.
    CaptureExportBounds currentCaptureBounds() const noexcept;
    CaptureExportBounds idleCaptureBounds(int step) const noexcept;
    const AudioRingBuffer& pinAudioForExport() noexcept;
    const MidiRingBuffer& pinMidiForExport() noexcept;
    void unpinExport() noexcept;

    void processBlock(const TransportInfo& info,
                      const float* inL,
                      const float* inR,
                      float* outL,
                      float* outR,
                      int numSamples,
                      const MidiEvent* inMidi,
                      int numInMidi,
                      MidiEvent* outMidi,
                      int maxOutMidi,
                      int& outMidiCount);

    // State inspection for UI and tests.
    bool isActive() const noexcept { return active_; }
    bool isLoopPlaying() const noexcept { return active_ && loopPlaying_; }
    bool isLoopPaused() const noexcept { return active_ && !loopPlaying_; }
    int activeStep() const noexcept { return activeStep_; }
    int lastStep() const noexcept { return lastStep_; }
    double loopStartFrame() const noexcept { return static_cast<double>(loopStartFrame_); }
    double loopEndFrame() const noexcept { return static_cast<double>(loopStartFrame_ + loopLengthFrames_); }
    double loopLengthFrames() const noexcept { return static_cast<double>(loopLengthFrames_); }
    double playheadFrame() const noexcept { return static_cast<double>(playheadFrame_); }
    int64_t anchorLoopEndFrame() const noexcept { return anchorLoopEndFrame_; }
    double appliedShiftBeats() const noexcept { return appliedShiftBeats_; }
    double loopStartBeats() const noexcept { return loopStartBeats_; }
    double loopLengthBeats() const noexcept { return loopLengthBeats_; }
    double playStartBeats() const noexcept;
    bool hasScheduledRelease() const noexcept { return releaseScheduled_; }
    double scheduledReleaseBeat() const noexcept { return releaseHostBeat_; }
    bool isPreviewingAudio() const noexcept { return previewingAudio_; }
    bool isPreviewingMidi() const noexcept { return previewingMidi_; }

    const HostClock& clock() const noexcept { return clock_; }
    const DualAudioRingBuffer& audioRings() const noexcept { return audioRings_; }
    const DualMidiRingBuffer& midiRings() const noexcept { return midiRings_; }

private:
    enum class PendingAction : int {
        None = 0,
        Trigger = 1,
        Select = 2,
        Cancel = 3
    };

    enum class PendingPlayAction : int {
        None = 0,
        Play = 1,
        Pause = 2,
        Toggle = 3
    };

    double computeAnchorHostBeat(int64_t endFrame,
                                 int64_t startFrame,
                                 int64_t currentFrame,
                                 double currentContBeat) const noexcept;
    double hostLoopStartBeat() const noexcept;
    double hostSyncCycleBeats() const noexcept;
    int64_t hostSyncedOffsetFrames(double hostBeat) const noexcept;
    void syncPlayheadToHostBeat(double hostBeat,
                                bool onlyIfOutOfSync,
                                bool flushAndFade,
                                int64_t absFrame,
                                double absContBeat,
                                MidiEvent* outMidi,
                                int maxOutMidi,
                                int& outMidiCount);

    void applyTriggerNow(int step, int64_t currentFrame, double currentContBeat);
    void applyResizeNow(int step, int64_t currentFrame, double currentContBeat);
    void applyCancelNow(int64_t currentFrame, MidiEvent* outMidi, int maxOutMidi, int& outMidiCount, int sampleOffset);
    void updateShiftedWindow();
    void updateSignalRouting(bool detectFromCapture);
    int64_t computeGraceEndFrame(int64_t loopEndFrame) const noexcept;
    int64_t snapFrame(int64_t frame) const noexcept;

    void startDeclickFade(float lastL, float lastR);
    void flushNotes(bool noteMap[16][128],
                    int64_t absFrame,
                    double absBeat,
                    MidiEvent* outMidi,
                    int maxOutMidi,
                    int& outMidiCount);
    void emitMidiEvent(const MidiEvent& ev,
                       MidiEvent* outMidi,
                       int maxOutMidi,
                       int& outMidiCount);

    PreviewParams params_{};
    HostClock clock_{};
    DualAudioRingBuffer audioRings_{};
    DualMidiRingBuffer midiRings_{};

    double sampleRate_ = 48000.0;
    bool prepared_ = false;

    // Pending command latched from UI/bridge/test (applied at sample 0 of next block).
    PendingAction pendingAction_ = PendingAction::None;
    PendingPlayAction pendingPlayAction_ = PendingPlayAction::None;
    int pendingStep_ = kStep4Bars;
    bool pendingMidiFlush_ = false;

    // Active preview state.
    bool active_ = false;
    bool loopPlaying_ = false;
    bool userPaused_ = false;
    int activeStep_ = -1;
    int lastStep_ = kStep4Bars;

    int64_t anchorLoopEndFrame_ = 0;
    double anchorHostBeat_ = 0.0;
    int64_t loopStartFrame_ = 0;
    int64_t loopLengthFrames_ = 0;
    double loopStartBeats_ = 0.0;
    double loopLengthBeats_ = 0.0;
    double appliedShiftBeats_ = 0.0;

    int64_t playheadOffsetFrames_ = 0;
    int64_t playheadFrame_ = 0;
    int64_t passIndex_ = 0;

    bool releaseScheduled_ = false;
    double releaseHostBeat_ = 0.0;

    bool previewingAudio_ = false;
    bool previewingMidi_ = false;

    // Click-free engage/resize/shift/release crossfade state.
    int fadeTotalSamples_ = 960;
    int fadeRemaining_ = 0;
    float fadeFromL_ = 0.0f;
    float fadeFromR_ = 0.0f;
    float lastOutL_ = 0.0f;
    float lastOutR_ = 0.0f;

    // Balanced MIDI note tracking.
    bool liveHeldNotes_[16][128]{};
    bool previewActiveNotes_[16][128]{};
};

} // namespace retrocap
