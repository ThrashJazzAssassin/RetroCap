#include "dsp/PreviewEngine.h"

#include "dsp/MusicalTime.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace retrocap {

void PreviewEngine::prepare(double sampleRate, double bufferSeconds) {
    sampleRate_ = (sampleRate > 1.0) ? sampleRate : 48000.0;
    params_.bufferSeconds = std::clamp(bufferSeconds, 1.0, AudioRingBuffer::kMaxBufferSeconds);
    clock_.reset(sampleRate_);
    audioRings_.allocate(sampleRate_, params_.bufferSeconds);
    midiRings_.allocate(MidiRingBuffer::kDefaultCapacity, audioRings_.capacityFrames());
    fadeTotalSamples_ = std::max(1, static_cast<int>(std::llround(sampleRate_ * (kDeclickMs / 1000.0))));
    reset();
    prepared_ = true;
}

void PreviewEngine::reset() {
    clock_.reset(sampleRate_);
    audioRings_.resetMetadata(0);
    midiRings_.resetMetadata();

    pendingAction_ = PendingAction::None;
    pendingPlayAction_ = PendingPlayAction::None;
    pendingMidiFlush_ = false;
    active_ = false;
    loopPlaying_ = false;
    userPaused_ = false;
    activeStep_ = -1;
    lastStep_ = kStep4Bars;
    anchorLoopEndFrame_ = 0;
    anchorHostBeat_ = 0.0;
    loopStartFrame_ = 0;
    loopLengthFrames_ = 0;
    loopStartBeats_ = 0.0;
    loopLengthBeats_ = 0.0;
    appliedShiftBeats_ = 0.0;
    playheadOffsetFrames_ = 0;
    playheadFrame_ = 0;
    passIndex_ = 0;
    releaseScheduled_ = false;
    releaseHostBeat_ = 0.0;
    previewingAudio_ = false;
    previewingMidi_ = false;
    fadeRemaining_ = 0;
    fadeFromL_ = 0.0f;
    fadeFromR_ = 0.0f;
    lastOutL_ = 0.0f;
    lastOutR_ = 0.0f;

    std::memset(liveHeldNotes_, 0, sizeof(liveHeldNotes_));
    std::memset(previewActiveNotes_, 0, sizeof(previewActiveNotes_));
}

void PreviewEngine::setParams(const PreviewParams& params) {
    const double prevShift = params_.shiftBeats;
    const int prevBeats = params_.beatsMultiplier;
    params_ = params;
    params_.beatsMultiplier = clampBeatsMultiplier(params_.beatsMultiplier);
    params_.crossfadeMs = std::clamp(params_.crossfadeMs, 0.0, 500.0);

    if (active_) {
        updateSignalRouting(false);
        if (params_.beatsMultiplier != prevBeats) {
            const int64_t oldPlayhead = playheadFrame_;
            applyResizeNow(activeStep_, clock_.totalFrames(), clock_.continuousBeats());
            if (playheadFrame_ != oldPlayhead) {
                pendingMidiFlush_ = true;
            }
        }
        if (std::fabs(params_.shiftBeats - prevShift) > 1e-9) {
            updateShiftedWindow();
        }
    }
}

void PreviewEngine::setShiftBeats(double shiftBeats) {
    if (std::fabs(shiftBeats - params_.shiftBeats) <= 1e-9) {
        return;
    }
    params_.shiftBeats = shiftBeats;
    if (active_) {
        updateShiftedWindow();
    }
}

void PreviewEngine::triggerStep(int step) {
    const int s = clampLadderStep(step);
    pendingStep_ = s;
    pendingAction_ = PendingAction::Trigger;
}

void PreviewEngine::selectStep(int step) {
    const int s = clampLadderStep(step);
    pendingStep_ = s;
    pendingAction_ = PendingAction::Select;
}

void PreviewEngine::stepDelta(int delta) {
    const int base = active_ ? activeStep_ : lastStep_;
    const int next = clampLadderStep(base + delta);
    if (active_ && next == activeStep_) {
        return;
    }
    selectStep(next);
}

void PreviewEngine::toggleLastStep() {
    triggerStep(lastStep_);
}

void PreviewEngine::cancelPreview() {
    pendingAction_ = PendingAction::Cancel;
}

void PreviewEngine::setLoopPlaying(bool playing) {
    pendingPlayAction_ = playing ? PendingPlayAction::Play : PendingPlayAction::Pause;
}

void PreviewEngine::toggleLoopPlaying() {
    pendingPlayAction_ = PendingPlayAction::Toggle;
}

double PreviewEngine::computeAnchorHostBeat(int64_t endFrame,
                                            int64_t startFrame,
                                            int64_t currentFrame,
                                            double currentContBeat) const noexcept {
    if (clock_.hasBeatPos()) {
        if (clock_.isPlaying()) {
            return clock_.hostBeatAtSample(0) + samplesToBeats(
                static_cast<double>(endFrame - currentFrame), clock_.bpm(), sampleRate_);
        }
        if (clock_.hasLastPlayingPos() && clock_.lastPlayingFrame() >= startFrame) {
            return clock_.lastPlayingHostBeat() + samplesToBeats(
                static_cast<double>(endFrame - clock_.lastPlayingFrame()), clock_.bpm(), sampleRate_);
        }
        return samplesToBeats(static_cast<double>(endFrame - startFrame), clock_.bpm(), sampleRate_);
    }
    return currentContBeat + samplesToBeats(
        static_cast<double>(endFrame - currentFrame), clock_.bpm(), sampleRate_);
}

double PreviewEngine::hostLoopStartBeat() const noexcept {
    return anchorHostBeat_ - samplesToBeats(
        static_cast<double>(anchorLoopEndFrame_ - loopStartFrame_), clock_.bpm(), sampleRate_);
}

double PreviewEngine::hostSyncCycleBeats() const noexcept {
    const int64_t maxLen = std::max<int64_t>(1, audioRings_.capacityFrames() - 1);
    if (activeStep_ >= 0 && loopLengthFrames_ < maxLen) {
        return stepLengthBeats(activeStep_, params_.beatsMultiplier, clock_.barBeats());
    }
    return loopLengthBeats_;
}

int64_t PreviewEngine::hostSyncedOffsetFrames(double hostBeat) const noexcept {
    if (loopLengthFrames_ <= 0) {
        return 0;
    }
    const double cycleBeats = hostSyncCycleBeats();
    if (cycleBeats <= 1e-12) {
        return 0;
    }
    const double deltaBeats = hostBeat - hostLoopStartBeat();
    double phaseBeats = std::fmod(deltaBeats, cycleBeats);
    if (phaseBeats < 0.0) {
        phaseBeats += cycleBeats;
    }
    const int64_t offset = static_cast<int64_t>(std::llround(
        (phaseBeats / cycleBeats) * static_cast<double>(loopLengthFrames_)));
    return wrapIndex(offset, loopLengthFrames_);
}

void PreviewEngine::syncPlayheadToHostBeat(double hostBeat,
                                           bool onlyIfOutOfSync,
                                           bool flushAndFade,
                                           int64_t absFrame,
                                           double absContBeat,
                                           MidiEvent* outMidi,
                                           int maxOutMidi,
                                           int& outMidiCount) {
    if (loopLengthFrames_ <= 0) {
        return;
    }
    const int64_t targetOffset = hostSyncedOffsetFrames(hostBeat);
    if (onlyIfOutOfSync) {
        const int64_t diff = wrapIndex(targetOffset - playheadOffsetFrames_, loopLengthFrames_);
        const int64_t circDist = std::min(diff, loopLengthFrames_ - diff);
        if (circDist <= 2) {
            return;
        }
    }
    playheadOffsetFrames_ = targetOffset;
    playheadFrame_ = loopStartFrame_ + playheadOffsetFrames_;
    if (flushAndFade) {
        if (previewingMidi_) {
            flushNotes(previewActiveNotes_, absFrame, absContBeat, outMidi, maxOutMidi, outMidiCount);
        }
        startDeclickFade(lastOutL_, lastOutR_);
    }
}

void PreviewEngine::scheduleReleaseAtBeat(double launchHostBeat) {
    if (!active_) {
        releaseScheduled_ = false;
        return;
    }
    releaseScheduled_ = true;
    releaseHostBeat_ = launchHostBeat;
}

void PreviewEngine::clearScheduledRelease() {
    releaseScheduled_ = false;
    releaseHostBeat_ = 0.0;
}

double PreviewEngine::playStartBeats() const noexcept {
    if (!active_) {
        return 0.0;
    }
    return computeInternalBarPlayStart(loopStartBeats_, loopLengthBeats_, clock_.barBeats());
}

CaptureExportBounds PreviewEngine::currentCaptureBounds() const noexcept {
    CaptureExportBounds b{};
    if (!active_ || loopLengthFrames_ <= 0) {
        return b;
    }
    b.loopStartFrame = loopStartFrame_;
    b.loopLengthFrames = loopLengthFrames_;
    b.loopStartBeats = loopStartBeats_;
    b.loopLengthBeats = loopLengthBeats_;
    b.hostLoopStartBeat = hostLoopStartBeat();
    b.playStartOffsetBeats = computeInternalBarPlayStartOffset(b.hostLoopStartBeat, loopLengthBeats_, clock_.barBeats());
    b.playStartBeats = b.loopStartBeats + b.playStartOffsetBeats;
    b.step = activeStep_;
    b.valid = true;
    return b;
}

CaptureExportBounds PreviewEngine::idleCaptureBounds(int step) const noexcept {
    CaptureExportBounds b{};
    const AudioRingBuffer& ar = audioRings_.activeReadRing();
    if (ar.validFrames() <= 0 || audioRings_.capacityFrames() <= 1) {
        return b;
    }
    const int s = clampLadderStep(step);
    const double lenBeats = stepLengthBeats(s, params_.beatsMultiplier, clock_.barBeats());
    int64_t lenFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        beatsToSamples(lenBeats, clock_.bpm(), sampleRate_))));
    const int64_t maxLen = std::max<int64_t>(1, audioRings_.capacityFrames() - 1);
    lenFrames = std::min(lenFrames, maxLen);

    const int64_t endFrame = ar.writeFrame();
    const int64_t startFrame = endFrame - lenFrames;
    const int64_t currentFrame = clock_.totalFrames();
    const double currentContBeat = clock_.continuousBeats();
    const double endHostBeat = computeAnchorHostBeat(endFrame, startFrame, currentFrame, currentContBeat);

    b.loopStartFrame = startFrame;
    b.loopLengthFrames = lenFrames;
    b.loopLengthBeats = samplesToBeats(static_cast<double>(lenFrames), clock_.bpm(), sampleRate_);
    b.loopStartBeats = samplesToBeats(static_cast<double>(startFrame), clock_.bpm(), sampleRate_);
    b.hostLoopStartBeat = endHostBeat - b.loopLengthBeats;
    b.playStartOffsetBeats = computeInternalBarPlayStartOffset(b.hostLoopStartBeat, b.loopLengthBeats, clock_.barBeats());
    b.playStartBeats = b.loopStartBeats + b.playStartOffsetBeats;
    b.step = s;
    b.valid = true;
    return b;
}

const AudioRingBuffer& PreviewEngine::pinAudioForExport() noexcept {
    const int64_t frame = clock_.totalFrames();
    midiRings_.pinForExport();
    return audioRings_.pinForExport(frame);
}

const MidiRingBuffer& PreviewEngine::pinMidiForExport() noexcept {
    const int64_t frame = clock_.totalFrames();
    audioRings_.pinForExport(frame);
    return midiRings_.pinForExport();
}

void PreviewEngine::unpinExport() noexcept {
    const int64_t frame = clock_.totalFrames();
    audioRings_.unpinExport(frame);
    midiRings_.unpinExport();
}

int64_t PreviewEngine::computeGraceEndFrame(int64_t loopEndFrame) const noexcept {
    const double fourBarBeats = static_cast<double>(kGraceBars) * clock_.barBeats();
    const int64_t fourBarFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        beatsToSamples(fourBarBeats, clock_.bpm(), sampleRate_))));
    const int64_t minGraceFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        kMinGraceSeconds * sampleRate_)));
    return loopEndFrame + std::max(fourBarFrames, minGraceFrames);
}

int64_t PreviewEngine::snapFrame(int64_t frame) const noexcept {
    if (params_.snapMode == SnapMode::Off) {
        return frame;
    }
    const double gridBeats = (params_.snapMode == SnapMode::Bar) ? clock_.barBeats() : 1.0;
    const double gridFrames = beatsToSamples(gridBeats, clock_.bpm(), sampleRate_);
    if (gridFrames <= 1.0) {
        return frame;
    }
    return static_cast<int64_t>(std::llround(std::round(static_cast<double>(frame) / gridFrames) * gridFrames));
}

void PreviewEngine::startDeclickFade(float lastL, float lastR) {
    fadeFromL_ = lastL;
    fadeFromR_ = lastR;
    fadeRemaining_ = fadeTotalSamples_;
}

void PreviewEngine::emitMidiEvent(const MidiEvent& ev,
                                  MidiEvent* outMidi,
                                  int maxOutMidi,
                                  int& outMidiCount) {
    if (outMidi != nullptr && outMidiCount < maxOutMidi) {
        outMidi[outMidiCount++] = ev;
    }
}

void PreviewEngine::flushNotes(bool noteMap[16][128],
                               int64_t absFrame,
                               double absBeat,
                               MidiEvent* outMidi,
                               int maxOutMidi,
                               int& outMidiCount) {
    for (int ch = 0; ch < 16; ++ch) {
        for (int key = 0; key < 128; ++key) {
            if (noteMap[ch][key]) {
                MidiEvent off{};
                off.absFrame = absFrame;
                off.absBeat = absBeat;
                off.status = static_cast<uint8_t>(0x80u | ch);
                off.data1 = static_cast<uint8_t>(key);
                off.data2 = 0;
                emitMidiEvent(off, outMidi, maxOutMidi, outMidiCount);
                noteMap[ch][key] = false;
            }
        }
    }
}

void PreviewEngine::updateSignalRouting(bool detectFromCapture) {
    (void)detectFromCapture;
    switch (params_.previewMode) {
        case PreviewMode::Audio:
            previewingAudio_ = true;
            previewingMidi_ = false;
            return;
        case PreviewMode::Midi:
            previewingAudio_ = false;
            previewingMidi_ = true;
            return;
        case PreviewMode::Both:
            previewingAudio_ = true;
            previewingMidi_ = true;
            return;
        case PreviewMode::Auto:
        default:
            break;
    }

    const int64_t start = loopStartFrame_;
    const int64_t end = loopStartFrame_ + loopLengthFrames_;
    const bool hasMidi = midiRings_.activeReadRing().hasEventsInFrameRange(start, end);
    const float audioPeak = audioRings_.activeReadRing().peakInRange(start, end);
    const bool hasAudio = audioPeak > 1e-5f;

    if (hasMidi && hasAudio) {
        previewingAudio_ = true;
        previewingMidi_ = true;
    } else if (hasMidi) {
        previewingAudio_ = false;
        previewingMidi_ = true;
    } else {
        previewingAudio_ = true;
        previewingMidi_ = false;
    }
}

void PreviewEngine::updateShiftedWindow() {
    if (!active_ || loopLengthFrames_ <= 0) {
        return;
    }

    const double shiftFramesD = beatsToSamples(params_.shiftBeats, clock_.bpm(), sampleRate_);
    const int64_t shiftFrames = static_cast<int64_t>(std::llround(shiftFramesD));

    int64_t desiredStart = (anchorLoopEndFrame_ - loopLengthFrames_) + shiftFrames;

    const AudioRingBuffer& cap = audioRings_.activeReadRing();
    const int64_t minStart = cap.oldestFrame();
    const int64_t maxStart = std::max(minStart, cap.writeFrame() - loopLengthFrames_);
    desiredStart = std::clamp(desiredStart, minStart, maxStart);

    const int64_t oldPlayhead = playheadFrame_;
    const int64_t actualDelta = desiredStart - (anchorLoopEndFrame_ - loopLengthFrames_);
    loopStartFrame_ = desiredStart;
    appliedShiftBeats_ = samplesToBeats(static_cast<double>(actualDelta), clock_.bpm(), sampleRate_);
    loopStartBeats_ = samplesToBeats(static_cast<double>(loopStartFrame_), clock_.bpm(), sampleRate_);

    // Phase-locked shift: keep playback locked to the timeline modulo loopLength.
    if (clock_.hasBeatPos() && !loopPlaying_) {
        playheadOffsetFrames_ = hostSyncedOffsetFrames(clock_.hostBeatAtSample(0));
    } else {
        playheadOffsetFrames_ = wrapIndex(oldPlayhead - loopStartFrame_, loopLengthFrames_);
    }
    playheadFrame_ = loopStartFrame_ + playheadOffsetFrames_;

    if (loopPlaying_ && playheadFrame_ != oldPlayhead) {
        startDeclickFade(lastOutL_, lastOutR_);
        pendingMidiFlush_ = true;
    }

    if (audioRings_.isCaptureActive()) {
        const int64_t graceEnd = computeGraceEndFrame(anchorLoopEndFrame_);
        audioRings_.updateCaptureBounds(std::min(loopStartFrame_, anchorLoopEndFrame_ - loopLengthFrames_),
                                        graceEnd);
        midiRings_.updateCaptureBounds(std::min(loopStartFrame_, anchorLoopEndFrame_ - loopLengthFrames_),
                                       graceEnd,
                                       clock_.totalFrames());
    }
}

void PreviewEngine::applyTriggerNow(int step, int64_t currentFrame, double currentContBeat) {
    const double lenBeats = stepLengthBeats(step, params_.beatsMultiplier, clock_.barBeats());
    int64_t lenFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        beatsToSamples(lenBeats, clock_.bpm(), sampleRate_))));
    const int64_t maxLen = std::max<int64_t>(1, audioRings_.capacityFrames() - 1);
    lenFrames = std::min(lenFrames, maxLen);

    const int64_t endFrame = snapFrame(currentFrame);
    const int64_t startFrame = endFrame - lenFrames;
    const int64_t graceEnd = computeGraceEndFrame(endFrame);

    audioRings_.beginCapture(startFrame, graceEnd);
    midiRings_.beginCapture(startFrame, graceEnd, currentFrame);

    active_ = true;
    loopPlaying_ = true;
    userPaused_ = false;
    activeStep_ = step;
    lastStep_ = step;
    anchorLoopEndFrame_ = endFrame;
    anchorHostBeat_ = computeAnchorHostBeat(endFrame, startFrame, currentFrame, currentContBeat);
    loopLengthFrames_ = lenFrames;
    loopStartFrame_ = startFrame;
    loopLengthBeats_ = samplesToBeats(static_cast<double>(lenFrames), clock_.bpm(), sampleRate_);
    loopStartBeats_ = currentContBeat - samplesToBeats(static_cast<double>(currentFrame - startFrame),
                                                       clock_.bpm(),
                                                       sampleRate_);
    appliedShiftBeats_ = 0.0;
    params_.shiftBeats = 0.0;

    playheadOffsetFrames_ = 0;
    playheadFrame_ = loopStartFrame_;
    passIndex_ = 0;
    releaseScheduled_ = false;

    updateSignalRouting(true);
    startDeclickFade(lastOutL_, lastOutR_);
}

void PreviewEngine::applyResizeNow(int step, int64_t currentFrame, double currentContBeat) {
    (void)currentContBeat;
    const double newLenBeats = stepLengthBeats(step, params_.beatsMultiplier, clock_.barBeats());
    int64_t newLenFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        beatsToSamples(newLenBeats, clock_.bpm(), sampleRate_))));
    const int64_t maxLen = std::max<int64_t>(1, audioRings_.capacityFrames() - 1);
    newLenFrames = std::min(newLenFrames, maxLen);

    const int64_t oldEnd = loopStartFrame_ + loopLengthFrames_;
    const int64_t oldOffset = playheadOffsetFrames_;
    const int64_t oldPlayhead = playheadFrame_;

    int64_t newStart = loopStartFrame_;
    int64_t newOffset = 0;

    switch (params_.lengthMode) {
        case LengthMode::Sync:
        case LengthMode::Grid: {
            // Keep musical end anchor & preserve beat-synced phase locked to the timeline.
            newStart = oldEnd - newLenFrames;
            break;
        }
        case LengthMode::End: {
            newStart = oldEnd - newLenFrames;
            newOffset = std::min(oldOffset, std::max<int64_t>(0, newLenFrames - 1));
            break;
        }
        case LengthMode::Now: {
            anchorLoopEndFrame_ = currentFrame;
            anchorHostBeat_ = computeAnchorHostBeat(currentFrame, currentFrame - newLenFrames, currentFrame, currentContBeat);
            newStart = currentFrame - newLenFrames;
            newOffset = 0;
            break;
        }
    }

    const AudioRingBuffer& cap = audioRings_.activeReadRing();
    const int64_t minStart = cap.oldestFrame();
    if (newStart < minStart) {
        newStart = minStart;
    }

    activeStep_ = step;
    lastStep_ = step;
    loopLengthFrames_ = newLenFrames;
    loopStartFrame_ = newStart;
    loopLengthBeats_ = samplesToBeats(static_cast<double>(newLenFrames), clock_.bpm(), sampleRate_);
    loopStartBeats_ = samplesToBeats(static_cast<double>(loopStartFrame_), clock_.bpm(), sampleRate_);
    if (params_.lengthMode == LengthMode::Sync || params_.lengthMode == LengthMode::Grid) {
        if (clock_.hasBeatPos() && (clock_.isPlaying() || !loopPlaying_)) {
            newOffset = hostSyncedOffsetFrames(clock_.hostBeatAtSample(0));
        } else {
            newOffset = (newLenFrames > 0) ? wrapIndex(oldPlayhead - loopStartFrame_, newLenFrames) : 0;
        }
    }
    playheadOffsetFrames_ = newOffset;
    playheadFrame_ = loopStartFrame_ + playheadOffsetFrames_;

    if (audioRings_.isCaptureActive()) {
        const int64_t graceEnd = computeGraceEndFrame(anchorLoopEndFrame_);
        audioRings_.updateCaptureBounds(loopStartFrame_, graceEnd);
        midiRings_.updateCaptureBounds(loopStartFrame_, graceEnd, currentFrame);
    }

    updateSignalRouting(false);
    if (loopPlaying_) {
        startDeclickFade(lastOutL_, lastOutR_);
    }
}

void PreviewEngine::applyCancelNow(int64_t currentFrame,
                                   MidiEvent* outMidi,
                                   int maxOutMidi,
                                   int& outMidiCount,
                                   int sampleOffset) {
    (void)sampleOffset;
    if (!active_) {
        return;
    }
    const bool wasPlaying = loopPlaying_;
    const double beat = clock_.continuousBeatAtSample(0);
    flushNotes(previewActiveNotes_, currentFrame, beat, outMidi, maxOutMidi, outMidiCount);

    active_ = false;
    loopPlaying_ = false;
    userPaused_ = false;
    pendingPlayAction_ = PendingPlayAction::None;
    pendingMidiFlush_ = false;
    activeStep_ = -1;
    releaseScheduled_ = false;
    previewingAudio_ = false;
    previewingMidi_ = false;
    params_.shiftBeats = 0.0;
    appliedShiftBeats_ = 0.0;

    audioRings_.endCapture(currentFrame);
    midiRings_.endCapture();

    if (wasPlaying) {
        startDeclickFade(lastOutL_, lastOutR_);
    }
}

void PreviewEngine::processBlock(const TransportInfo& info,
                                 const float* inL,
                                 const float* inR,
                                 float* outL,
                                 float* outR,
                                 int numSamples,
                                 const MidiEvent* inMidi,
                                 int numInMidi,
                                 MidiEvent* outMidi,
                                 int maxOutMidi,
                                 int& outMidiCount) {
    if (!prepared_) {
        prepare(info.sampleRate, params_.bufferSeconds);
    }

    outMidiCount = 0;
    clock_.beginBlock(info, numSamples);

    const int64_t blockStartFrame = clock_.frameAtSample(0);
    const double blockStartContBeat = clock_.continuousBeatAtSample(0);

    // 0. Follow host transport edges (pause / resume / seek).
    if (active_ && loopLengthFrames_ > 0) {
        if (clock_.transportStopped()) {
            if (loopPlaying_) {
                loopPlaying_ = false;
                if (previewingMidi_) {
                    flushNotes(previewActiveNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                startDeclickFade(lastOutL_, lastOutR_);
            }
        } else if (clock_.transportStarted()) {
            if (!userPaused_) {
                if (!loopPlaying_) {
                    loopPlaying_ = true;
                    passIndex_ = 0;
                    if (clock_.hasBeatPos()) {
                        syncPlayheadToHostBeat(clock_.hostBeatAtSample(0), false, false,
                                               blockStartFrame, blockStartContBeat,
                                               outMidi, maxOutMidi, outMidiCount);
                    }
                    if (previewingMidi_ && !params_.thru) {
                        flushNotes(liveHeldNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                    }
                    startDeclickFade(lastOutL_, lastOutR_);
                } else if (clock_.hasBeatPos()) {
                    syncPlayheadToHostBeat(clock_.hostBeatAtSample(0), true, true,
                                           blockStartFrame, blockStartContBeat,
                                           outMidi, maxOutMidi, outMidiCount);
                }
            }
        } else if (clock_.seekDetected() && clock_.isPlaying() && clock_.hasBeatPos() && loopPlaying_) {
            syncPlayheadToHostBeat(clock_.hostBeatAtSample(0), true, true,
                                   blockStartFrame, blockStartContBeat,
                                   outMidi, maxOutMidi, outMidiCount);
        }
    }

    // 1. Handle latched trigger / cancel commands at block start (sample-accurate).
    if (pendingAction_ != PendingAction::None) {
        const PendingAction act = pendingAction_;
        const int step = pendingStep_;
        pendingAction_ = PendingAction::None;

        if (act == PendingAction::Cancel) {
            applyCancelNow(blockStartFrame, outMidi, maxOutMidi, outMidiCount, 0);
        } else if (act == PendingAction::Trigger || act == PendingAction::Select) {
            if (active_ && step == activeStep_) {
                if (act == PendingAction::Trigger) {
                    applyCancelNow(blockStartFrame, outMidi, maxOutMidi, outMidiCount, 0);
                }
            } else if (active_) {
                if (loopPlaying_) {
                    flushNotes(previewActiveNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                applyResizeNow(step, blockStartFrame, blockStartContBeat);
            } else {
                // Flush any held live notes so they don't hang when preview replaces live MIDI.
                if (params_.previewMode != PreviewMode::Audio && !params_.thru) {
                    flushNotes(liveHeldNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                applyTriggerNow(step, blockStartFrame, blockStartContBeat);
                if (previewingMidi_ && !params_.thru) {
                    flushNotes(liveHeldNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
            }
        }
    }

    // 1b. Handle latched independent Play / Pause / Toggle command.
    if (pendingPlayAction_ != PendingPlayAction::None) {
        PendingPlayAction pa = pendingPlayAction_;
        pendingPlayAction_ = PendingPlayAction::None;
        if (pa == PendingPlayAction::Toggle) {
            pa = (active_ && loopPlaying_) ? PendingPlayAction::Pause : PendingPlayAction::Play;
        }
        if (pa == PendingPlayAction::Play) {
            if (!active_) {
                if (params_.previewMode != PreviewMode::Audio && !params_.thru) {
                    flushNotes(liveHeldNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                applyTriggerNow(lastStep_, blockStartFrame, blockStartContBeat);
                if (previewingMidi_ && !params_.thru) {
                    flushNotes(liveHeldNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
            } else if (!loopPlaying_) {
                loopPlaying_ = true;
                userPaused_ = false;
                passIndex_ = 0;
                if (clock_.hasBeatPos() && clock_.isPlaying()) {
                    syncPlayheadToHostBeat(clock_.hostBeatAtSample(0), false, false,
                                           blockStartFrame, blockStartContBeat,
                                           outMidi, maxOutMidi, outMidiCount);
                }
                if (previewingMidi_ && !params_.thru) {
                    flushNotes(liveHeldNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                startDeclickFade(lastOutL_, lastOutR_);
            } else {
                userPaused_ = false;
            }
        } else if (pa == PendingPlayAction::Pause) {
            if (active_ && loopPlaying_) {
                loopPlaying_ = false;
                userPaused_ = true;
                if (previewingMidi_) {
                    flushNotes(previewActiveNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                startDeclickFade(lastOutL_, lastOutR_);
            } else if (active_) {
                userPaused_ = true;
            }
        }
    }

    if (pendingMidiFlush_) {
        pendingMidiFlush_ = false;
        if (active_ && loopPlaying_ && previewingMidi_) {
            flushNotes(previewActiveNotes_, blockStartFrame, blockStartContBeat, outMidi, maxOutMidi, outMidiCount);
        }
    }

    // 2. Check scheduled quantized release for this block.
    int releaseSampleOffset = -1;
    if (active_ && releaseScheduled_ && clock_.hasBeatPos() && clock_.isPlaying()) {
        const double blockStartHostBeat = clock_.hostBeatAtSample(0);
        const double blockEndHostBeat = clock_.hostBeatAtSample(numSamples);
        if (releaseHostBeat_ <= blockStartHostBeat + 1e-9) {
            releaseSampleOffset = 0;
        } else if (releaseHostBeat_ < blockEndHostBeat) {
            const double diffBeats = releaseHostBeat_ - blockStartHostBeat;
            releaseSampleOffset = std::clamp(
                static_cast<int>(std::llround(diffBeats / clock_.beatsPerSample())),
                0,
                std::max(0, numSamples - 1));
        }
    }

    // 3. Record incoming MIDI into DualMidiRingBuffer & route live MIDI when appropriate.
    int inMidiCursor = 0;
    for (int i = 0; i < numInMidi; ++i) {
        MidiEvent ev = inMidi[i];
        if (ev.absFrame == 0 && blockStartFrame > 0) {
            ev.absFrame = blockStartFrame;
        }
        if (ev.isNoteOn()) {
            liveHeldNotes_[ev.channel()][ev.data1 & 0x7Fu] = true;
        } else if (ev.isNoteOff()) {
            liveHeldNotes_[ev.channel()][ev.data1 & 0x7Fu] = false;
        }
        midiRings_.push(ev);
    }
    (void)inMidiCursor;

    // 4. Per-sample audio record & preview playback.
    const int64_t xfadeTargetSamples = static_cast<int64_t>(std::llround(
        sampleRate_ * (params_.crossfadeMs / 1000.0)));

    for (int s = 0; s < numSamples; ++s) {
        const int64_t absFrame = clock_.frameAtSample(s);
        const double absContBeat = clock_.continuousBeatAtSample(s);
        const float dryL = (inL != nullptr) ? inL[s] : 0.0f;
        const float dryR = (inR != nullptr) ? inR[s] : 0.0f;

        // Release on exact launch-quantized sample.
        if (s == releaseSampleOffset && active_) {
            applyCancelNow(absFrame, outMidi, maxOutMidi, outMidiCount, s);
            releaseSampleOffset = -1;
        }

        // Always record continuously into DualAudioRingBuffer (and advance MIDI freeze frame).
        audioRings_.writeSample(absFrame, dryL, dryR);
        midiRings_.advanceFrame(absFrame);

        float targetL = dryL;
        float targetR = dryR;

        if (active_ && loopPlaying_ && loopLengthFrames_ > 0) {
            // Emit any preview MIDI events falling on this sample.
            if (previewingMidi_) {
                const MidiRingBuffer& capMidi = midiRings_.activeReadRing();
                capMidi.forEachInFrameRange(playheadFrame_, playheadFrame_ + 1, [&](const MidiEvent& ev) {
                    MidiEvent outEv = ev;
                    outEv.absFrame = absFrame;
                    outEv.absBeat = absContBeat;
                    if (outEv.isNoteOn()) {
                        previewActiveNotes_[outEv.channel()][outEv.data1 & 0x7Fu] = true;
                    } else if (outEv.isNoteOff()) {
                        previewActiveNotes_[outEv.channel()][outEv.data1 & 0x7Fu] = false;
                    }
                    emitMidiEvent(outEv, outMidi, maxOutMidi, outMidiCount);
                });
            }

            if (previewingAudio_) {
                const AudioRingBuffer& cap = audioRings_.activeReadRing();
                float loopL = 0.0f;
                float loopR = 0.0f;
                cap.readSample(playheadFrame_, loopL, loopR);

                // Real post-roll equal-power seam crossfade on passes >= 1.
                const int64_t xfadeLen = std::min(xfadeTargetSamples, loopLengthFrames_ / 2);
                if (passIndex_ > 0 && xfadeLen > 0 && playheadOffsetFrames_ < xfadeLen) {
                    const int64_t postRollFrame = loopStartFrame_ + loopLengthFrames_ + playheadOffsetFrames_;
                    if (cap.hasFrame(postRollFrame)) {
                        float prL = 0.0f;
                        float prR = 0.0f;
                        cap.readSample(postRollFrame, prL, prR);
                        const double t = static_cast<double>(playheadOffsetFrames_) / static_cast<double>(xfadeLen);
                        constexpr double kHalfPi = 1.57079632679489661923;
                        const float gIn = static_cast<float>(std::sin(t * kHalfPi));
                        const float gOut = static_cast<float>(std::cos(t * kHalfPi));
                        loopL = loopL * gIn + prL * gOut;
                        loopR = loopR * gIn + prR * gOut;
                    }
                }

                targetL = params_.thru ? (loopL + dryL) : loopL;
                targetR = params_.thru ? (loopR + dryR) : loopR;
            }

            // Advance playhead & wrap cleanly (flushing held preview MIDI notes on wrap).
            ++playheadOffsetFrames_;
            if (playheadOffsetFrames_ >= loopLengthFrames_) {
                if (previewingMidi_) {
                    flushNotes(previewActiveNotes_, absFrame, absContBeat, outMidi, maxOutMidi, outMidiCount);
                }
                playheadOffsetFrames_ = 0;
                ++passIndex_;
            }
            playheadFrame_ = loopStartFrame_ + playheadOffsetFrames_;
        }

        // Click-free engage / resize / shift / release fade.
        float finalL = targetL;
        float finalR = targetR;
        if (fadeRemaining_ > 0) {
            const float alpha = 1.0f - (static_cast<float>(fadeRemaining_) / static_cast<float>(fadeTotalSamples_));
            finalL = fadeFromL_ + (targetL - fadeFromL_) * alpha;
            finalR = fadeFromR_ + (targetR - fadeFromR_) * alpha;
            --fadeRemaining_;
        }

        if (outL != nullptr) {
            outL[s] = finalL;
        }
        if (outR != nullptr) {
            outR[s] = finalR;
        }
        lastOutL_ = finalL;
        lastOutR_ = finalR;
    }

    // 5. Pass through live MIDI when idle, paused, or when Thru / Audio-only is active.
    if (!active_ || !loopPlaying_ || !previewingMidi_ || params_.thru) {
        for (int i = 0; i < numInMidi; ++i) {
            emitMidiEvent(inMidi[i], outMidi, maxOutMidi, outMidiCount);
        }
    }

    clock_.endBlock(numSamples);
}

} // namespace retrocap
