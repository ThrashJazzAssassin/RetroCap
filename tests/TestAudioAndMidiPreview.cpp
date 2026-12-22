#include "TestHarness.h"

#include "dsp/PreviewEngine.h"

#include <cmath>
#include <vector>

using namespace retrocap;

namespace {

void feedConstantBlocks(PreviewEngine& eng,
                        TransportInfo& info,
                        int totalSamples,
                        int blockSize,
                        float (*genL)(int64_t),
                        std::vector<float>* outCapture = nullptr) {
    std::vector<float> inL(blockSize), inR(blockSize), outL(blockSize), outR(blockSize);
    int64_t startFrame = eng.clock().totalFrames();
    int done = 0;
    while (done < totalSamples) {
        const int n = std::min(blockSize, totalSamples - done);
        for (int i = 0; i < n; ++i) {
            const float v = genL(startFrame + done + i);
            inL[i] = v;
            inR[i] = v;
        }
        info.songPosBeats = samplesToBeats(static_cast<double>(startFrame + done), info.bpm, info.sampleRate);
        int midiOut = 0;
        eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), n,
                         nullptr, 0, nullptr, 0, midiOut);
        if (outCapture != nullptr) {
            outCapture->insert(outCapture->end(), outL.begin(), outL.begin() + n);
        }
        done += n;
    }
}

float rampSample(int64_t frame) {
    return static_cast<float>(frame % 100000) * 0.00001f;
}

} // namespace

RC_TEST(TriggerAndSameStepToggleOff) {
    PreviewEngine eng;
    eng.prepare(4800.0, 16.0);
    TransportInfo info{4800.0, 120.0, 4, 4, true, true, 0.0};

    // Record 4 bars (8.0 s at 120 BPM = 38400 samples).
    feedConstantBlocks(eng, info, 38400, 256, rampSample);

    eng.triggerStep(kStep1Bar);
    feedConstantBlocks(eng, info, 256, 256, rampSample);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.activeStep() == kStep1Bar);

    // Trigger same step again -> cancels cleanly back to idle.
    eng.triggerStep(kStep1Bar);
    feedConstantBlocks(eng, info, 256, 256, rampSample);
    RC_CHECK(!eng.isActive());
    RC_CHECK(eng.activeStep() == -1);
}

RC_TEST(ShortStutterCancelLeavesBothRingsUnsplit) {
    PreviewEngine eng;
    eng.prepare(4800.0, 32.0);
    TransportInfo info{4800.0, 120.0, 4, 4, true, true, 0.0};

    // Record 2 bars (4 s).
    feedConstantBlocks(eng, info, 19200, 256, rampSample);

    eng.triggerStep(kStep1Bar);
    // Run only 1 bar (< 4-bar grace period).
    feedConstantBlocks(eng, info, 9600, 256, rampSample);
    RC_CHECK(eng.isActive());
    RC_CHECK(!eng.audioRings().isCaptureFrozen());

    eng.cancelPreview();
    feedConstantBlocks(eng, info, 256, 256, rampSample);
    RC_CHECK(!eng.isActive());
    RC_CHECK(!eng.audioRings().isCaptureFrozen());
    RC_CHECK(eng.audioRings().liveRing().validFrames() == eng.audioRings().captureRing().validFrames());
}

RC_TEST(PostGraceFreezeProtectsCaptureWhileLiveRecords) {
    PreviewEngine eng;
    eng.prepare(1000.0, 20.0); // 1 kHz for fast full-wrap simulation
    TransportInfo info{1000.0, 120.0, 4, 4, true, true, 0.0};

    // Record 6 bars (12 s = 12000 samples).
    feedConstantBlocks(eng, info, 12000, 200, rampSample);
    const int64_t triggerFrame = eng.clock().totalFrames();

    eng.triggerStep(kStep1Bar); // 1 bar = 2000 samples
    const float expectedStartSample = rampSample(triggerFrame - 2000);

    // Run 6 bars (> 4-bar grace) to ensure freeze occurred.
    feedConstantBlocks(eng, info, 12000, 200, rampSample);
    RC_CHECK(eng.audioRings().isCaptureFrozen());
    const int64_t frozenWriteFrame = eng.audioRings().captureRing().writeFrame();

    // Run well past full ring capacity (30 s more) on live ring.
    feedConstantBlocks(eng, info, 30000, 200, rampSample);
    RC_CHECK(eng.audioRings().captureRing().writeFrame() == frozenWriteFrame);
    RC_CHECK(eng.audioRings().liveRing().writeFrame() > frozenWriteFrame + 25000);

    float l = 0.0f, r = 0.0f;
    eng.audioRings().captureRing().readSample(triggerFrame - 2000, l, r);
    RC_EXPECT_NEAR(l, expectedStartSample, 1e-6);
}

RC_TEST(HeadroomClamp64BarsAt96BpmAndSlowBpm) {
    // 64 bars at 96 BPM = 160 s; default 176 s ring leaves 16 s grace (full 4 bars = 10 s fits).
    DualAudioRingBuffer rings;
    rings.allocate(100.0, AudioRingBuffer::kDefaultBufferSeconds); // 17600 frames
    for (int64_t f = 0; f < 16000; ++f) {
        rings.writeSample(f, 0.5f, 0.5f);
    }
    // 4-bar grace at 96 BPM = 1000 frames -> graceEnd = 17000 (< 17600).
    rings.beginCapture(0, 17000);
    for (int64_t f = 16000; f < 17000; ++f) {
        rings.writeSample(f, 0.25f, 0.25f);
        RC_CHECK(!rings.isCaptureFrozen());
    }
    rings.writeSample(17000, 0.1f, 0.1f);
    RC_CHECK(rings.isCaptureFrozen());
    RC_CHECK(rings.captureRing().hasFrame(0));

    // Extreme slow BPM clamp: loopStart = 0, graceEnd = 20000 (> capacity 17600).
    // Must freeze BEFORE overwriting frame 0.
    DualAudioRingBuffer clampRings;
    clampRings.allocate(100.0, AudioRingBuffer::kDefaultBufferSeconds);
    for (int64_t f = 0; f < 17000; ++f) {
        clampRings.writeSample(f, 0.75f, 0.75f);
    }
    clampRings.beginCapture(0, 20000);
    for (int64_t f = 17000; f < 18500; ++f) {
        clampRings.writeSample(f, -0.5f, -0.5f);
    }
    RC_CHECK(clampRings.isCaptureFrozen());
    RC_CHECK(clampRings.captureRing().hasFrame(0));
    float l = 0.0f, r = 0.0f;
    clampRings.captureRing().readSample(0, l, r);
    RC_EXPECT_NEAR(l, 0.75f, 1e-6);
}

RC_TEST(ZeroCopyPinAndUnpinExport) {
    PreviewEngine eng;
    eng.prepare(1000.0, 20.0);
    TransportInfo info{1000.0, 120.0, 4, 4, true, true, 0.0};

    feedConstantBlocks(eng, info, 4000, 200, rampSample);
    eng.triggerStep(kStep1Bar);
    feedConstantBlocks(eng, info, 200, 200, rampSample);

    const AudioRingBuffer& pinned = eng.pinAudioForExport();
    RC_CHECK(eng.audioRings().isExportPinned());
    RC_CHECK(eng.audioRings().isCaptureFrozen());
    const int64_t pinnedWrite = pinned.writeFrame();

    // Even if preview is canceled while export holds the pin, capture ring stays untouched.
    eng.cancelPreview();
    feedConstantBlocks(eng, info, 2000, 200, rampSample);
    RC_CHECK(pinned.writeFrame() == pinnedWrite);
    RC_CHECK(eng.audioRings().isExportPinned());

    // Once export finishes and unpins, dual-write resumes cleanly.
    eng.unpinExport();
    RC_CHECK(!eng.audioRings().isExportPinned());
    RC_CHECK(!eng.audioRings().isCaptureFrozen());
}

RC_TEST(LiveResizeAndBidirectionalWindowShift) {
    PreviewEngine eng;
    eng.prepare(1000.0, 32.0);
    TransportInfo info{1000.0, 120.0, 4, 4, true, true, 0.0};

    // Record 8 bars (16 s = 16000 samples).
    feedConstantBlocks(eng, info, 16000, 200, rampSample);
    eng.triggerStep(kStep1Bar); // 2000 samples
    feedConstantBlocks(eng, info, 2000, 200, rampSample); // still inside 4-bar grace

    const double baseStart = eng.loopStartFrame();
    RC_EXPECT_NEAR(eng.loopLengthFrames(), 2000.0, 1.0);

    // Double x2 -> 4000 samples.
    eng.stepDelta(+1);
    feedConstantBlocks(eng, info, 200, 200, rampSample);
    RC_EXPECT_NEAR(eng.loopLengthFrames(), 4000.0, 1.0);

    // Halve /2 -> back to 2000 samples.
    eng.stepDelta(-1);
    feedConstantBlocks(eng, info, 200, 200, rampSample);
    RC_EXPECT_NEAR(eng.loopLengthFrames(), 2000.0, 1.0);

    // Backward Window Shift (-2 beats = -1000 samples).
    eng.setShiftBeats(-2.0);
    RC_EXPECT_NEAR(eng.loopStartFrame(), baseStart - 1000.0, 2.0);

    // Forward Window Shift into recorded grace tail (+2 beats = +1000 samples).
    eng.setShiftBeats(+2.0);
    RC_EXPECT_NEAR(eng.loopStartFrame(), baseStart + 1000.0, 2.0);
}

RC_TEST(PostRollEqualPowerSeamCrossfade) {
    constexpr double kSr = 1000.0;
    PreviewEngine eng;
    PreviewParams p;
    p.crossfadeMs = 100.0; // 100 samples
    p.previewMode = PreviewMode::Audio;
    eng.prepare(kSr, 16.0);
    eng.setParams(p);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};

    // Record 2000 samples of +1.0 (the loop).
    auto plusOne = [](int64_t) { return 1.0f; };
    feedConstantBlocks(eng, info, 2000, 100, plusOne);

    eng.triggerStep(kStep1Bar); // 2000 samples = [0..2000)

    // Record 2000 samples of -1.0 (the post-roll audio after loopEnd!).
    auto minusOne = [](int64_t) { return -1.0f; };
    std::vector<float> captured;
    feedConstantBlocks(eng, info, 2500, 100, minusOne, &captured);

    // At sample index 2000 (start of pass 1), post-roll (-1.0) should dominate the seam crossfade.
    RC_CHECK(captured.size() >= 2050);
    RC_CHECK(captured[2000] < -0.5f);
    // Past the 100-sample crossfade, loop content (+1.0) should be fully back.
    RC_CHECK(captured[2150] > 0.9f);
}

RC_TEST(SignalAwareAutoRoutingAndZeroStuckMidiNotes) {
    constexpr double kSr = 4800.0;
    PreviewEngine eng;
    PreviewParams p;
    p.previewMode = PreviewMode::Auto;
    p.thru = false;
    eng.prepare(kSr, 16.0);
    eng.setParams(p);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};
    std::vector<float> zeros(256, 0.0f), outL(256), outR(256);
    MidiEvent midiBuf[64]{};
    int midiOut = 0;

    // Send a live NoteOn at frame 0 (silent audio -> Auto should pick MIDI only).
    MidiEvent noteOn{0, 0.0, 0x90, 60, 100};
    eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), 256,
                     &noteOn, 1, midiBuf, 64, midiOut);

    // Advance 1 bar (9600 frames total at 4800 Hz, 120 BPM) with a NoteOn inside the 1-bar window.
    for (int f = 256; f < 9600; f += 256) {
        info.songPosBeats = samplesToBeats(static_cast<double>(f), info.bpm, kSr);
        if (f == 2560) {
            MidiEvent midNoteOn{f, info.songPosBeats, 0x90, 62, 100};
            eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), 256,
                             &midNoteOn, 1, midiBuf, 64, midiOut);
        } else {
            eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), 256,
                             nullptr, 0, midiBuf, 64, midiOut);
        }
    }

    // Trigger 1-bar preview while note 60 is still held live!
    eng.triggerStep(kStep1Bar);
    int noteOns = 0, noteOffs = 0;
    eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), 256,
                     nullptr, 0, midiBuf, 64, midiOut);
    RC_CHECK(eng.isPreviewingMidi());
    RC_CHECK(!eng.isPreviewingAudio());

    for (int i = 0; i < midiOut; ++i) {
        if (midiBuf[i].isNoteOn()) ++noteOns;
        if (midiBuf[i].isNoteOff()) ++noteOffs;
    }
    // Held live note must have been flushed with a NoteOff when preview engaged.
    RC_CHECK(noteOffs >= 1);

    // Schedule quantized release at next beat and verify release fires and flushes notes.
    const double releaseBeat = info.songPosBeats + 0.5;
    eng.scheduleReleaseAtBeat(releaseBeat);
    RC_CHECK(eng.hasScheduledRelease());

    for (int i = 0; i < 40; ++i) {
        info.songPosBeats = samplesToBeats(static_cast<double>(eng.clock().totalFrames()), info.bpm, kSr);
        eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), 256,
                         nullptr, 0, midiBuf, 64, midiOut);
    }
    RC_CHECK(!eng.isActive());
    RC_CHECK(!eng.hasScheduledRelease());
    (void)noteOns;
}

RC_TEST(WindowShiftPreservesPlaybackTimingPhase) {
    constexpr double kSr = 1000.0; // 1 beat @ 120 BPM = 500 frames; 1 bar (4 bt) = 2000 frames
    PreviewEngine eng;
    PreviewParams p;
    p.crossfadeMs = 0.0;
    p.previewMode = PreviewMode::Audio;
    eng.prepare(kSr, 32.0);
    eng.setParams(p);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};

    // Record periodic beat impulses at every 500 frames (every beat).
    auto beatImpulse = [](int64_t frame) { return (frame % 500 == 0) ? 1.0f : 0.0f; };
    feedConstantBlocks(eng, info, 12000, 100, beatImpulse);

    eng.triggerStep(kStep1Bar); // 4 beats = 2000 frames
    feedConstantBlocks(eng, info, 237, 237, beatImpulse); // mid-beat offset

    const int64_t len = static_cast<int64_t>(std::llround(eng.loopLengthFrames()));
    RC_CHECK(len == 2000);

    for (double shift : { -0.5, -1.25, -2.5, +0.75 }) {
        eng.setShiftBeats(shift);
        const int64_t now = eng.clock().totalFrames();
        const int64_t ph = static_cast<int64_t>(std::llround(eng.playheadFrame()));
        RC_CHECK(wrapIndex(now - ph, len) == 0);
    }

    // Run 2 bars after shifting by -1.25 beats and confirm impulses land on exact integer beats.
    eng.setShiftBeats(-1.25);
    const int64_t startFrame = eng.clock().totalFrames();
    std::vector<float> out;
    feedConstantBlocks(eng, info, 4000, 100, beatImpulse, &out);
    int impulseCount = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] > 0.5f) {
            const int64_t absF = startFrame + static_cast<int64_t>(i);
            RC_CHECK((absF % 500) == 0);
            ++impulseCount;
        }
    }
    RC_CHECK(impulseCount >= 6);
}

RC_TEST(LiveBeatsMultiplierResizePreservesPhase) {
    constexpr double kSr = 1000.0;
    PreviewEngine eng;
    PreviewParams p;
    p.crossfadeMs = 0.0;
    p.previewMode = PreviewMode::Audio;
    eng.prepare(kSr, 32.0);
    eng.setParams(p);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};
    feedConstantBlocks(eng, info, 10000, 200, rampSample);

    eng.triggerStep(kStep1Bar); // default Beats = 4 -> 4.0 beats = 2000 frames
    feedConstantBlocks(eng, info, 300, 300, rampSample);
    RC_EXPECT_NEAR(eng.loopLengthBeats(), 4.0, 1e-6);

    p.beatsMultiplier = 3;
    eng.setParams(p);
    RC_EXPECT_NEAR(eng.loopLengthBeats(), 3.0, 1e-6);

    const int64_t len = static_cast<int64_t>(std::llround(eng.loopLengthFrames()));
    const int64_t now = eng.clock().totalFrames();
    const int64_t ph = static_cast<int64_t>(std::llround(eng.playheadFrame()));
    RC_CHECK(wrapIndex(now - ph, len) == 0);
}

RC_TEST(SelectStepNeverCancelsActiveOrFrozenLoop) {
    PreviewEngine eng;
    eng.prepare(1000.0, 20.0);
    TransportInfo info{1000.0, 120.0, 4, 4, true, true, 0.0};

    // Record 6 bars (12 s = 12000 samples).
    feedConstantBlocks(eng, info, 12000, 200, rampSample);

    eng.selectStep(kStep1Bar);
    feedConstantBlocks(eng, info, 200, 200, rampSample);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.activeStep() == kStep1Bar);

    // Selecting the same step while active during grace must NOT cancel.
    eng.selectStep(kStep1Bar);
    feedConstantBlocks(eng, info, 200, 200, rampSample);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.activeStep() == kStep1Bar);

    // Advance past 4-bar grace so capture ring freezes.
    feedConstantBlocks(eng, info, 12000, 200, rampSample);
    RC_CHECK(eng.audioRings().isCaptureFrozen());

    // Selecting the same step while frozen must NOT cancel.
    eng.selectStep(kStep1Bar);
    feedConstantBlocks(eng, info, 200, 200, rampSample);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.activeStep() == kStep1Bar);
    RC_CHECK(eng.audioRings().isCaptureFrozen());

    // Selecting a different step while frozen resizes and remains active/frozen.
    eng.selectStep(kStep2Bars);
    feedConstantBlocks(eng, info, 200, 200, rampSample);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.activeStep() == kStep2Bars);
    RC_CHECK(eng.audioRings().isCaptureFrozen());
}

RC_TEST(HostPausePausesLoopAndFlushesMidi) {
    constexpr double kSr = 4800.0;
    PreviewEngine eng;
    PreviewParams p;
    p.previewMode = PreviewMode::Both;
    p.crossfadeMs = 0.0;
    p.thru = false;
    eng.prepare(kSr, 16.0);
    eng.setParams(p);

    TransportInfo info{ kSr, 120.0, 4, 4, true, true, 0.0 };
    std::vector<float> inL(256, 0.3f), inR(256, 0.3f), outL(256, 0.0f), outR(256, 0.0f);
    MidiEvent midiBuf[64]{};
    int midiOut = 0;

    // Record 1 bar (9600 frames) with a MIDI note held inside the captured window.
    MidiEvent noteOn{ 0, 0.0, 0x90, 64, 100 };
    eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                     nullptr, 0, midiBuf, 64, midiOut);
    for (int f = 256; f < 9600; f += 256) {
        info.songPosBeats = samplesToBeats(static_cast<double>(f), info.bpm, kSr);
        if (f == 256) {
            noteOn.absFrame = f;
            noteOn.absBeat = info.songPosBeats;
            eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                             &noteOn, 1, midiBuf, 64, midiOut);
        } else {
            eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                             nullptr, 0, midiBuf, 64, midiOut);
        }
    }

    // Trigger 1-bar preview while host plays; note 64 starts playing from preview.
    eng.triggerStep(kStep1Bar);
    info.songPosBeats = samplesToBeats(static_cast<double>(eng.clock().totalFrames()), info.bpm, kSr);
    eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                     nullptr, 0, midiBuf, 64, midiOut);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.isLoopPlaying());

    // Pause host transport.
    info.isPlaying = false;
    const double pausedBeat = samplesToBeats(static_cast<double>(eng.clock().totalFrames()), info.bpm, kSr);
    info.songPosBeats = pausedBeat;
    std::vector<float> dryL(256, -0.4f), dryR(256, -0.4f);
    MidiEvent liveNote{ eng.clock().totalFrames(), pausedBeat, 0x90, 72, 90 };
    eng.processBlock(info, dryL.data(), dryR.data(), outL.data(), outR.data(), 256,
                     &liveNote, 1, midiBuf, 64, midiOut);

    RC_CHECK(eng.isActive());
    RC_CHECK(!eng.isLoopPlaying());
    RC_CHECK(eng.isLoopPaused());

    // Held preview note 64 must be flushed with NoteOff, and live MIDI note 72 must pass through.
    bool sawPreviewNoteOff = false;
    bool sawLiveNotePass = false;
    for (int i = 0; i < midiOut; ++i) {
        if (midiBuf[i].isNoteOff() && midiBuf[i].data1 == 64) sawPreviewNoteOff = true;
        if (midiBuf[i].isNoteOn() && midiBuf[i].data1 == 72) sawLiveNotePass = true;
    }
    RC_CHECK(sawPreviewNoteOff);
    RC_CHECK(sawLiveNotePass);

    // Dry audio passes through when paused.
    RC_EXPECT_NEAR(outL[255], -0.4f, 1e-5);
}

RC_TEST(HostRestartAndSeekResyncLoopInTime) {
    constexpr double kSr = 1000.0; // 1 beat @ 120 BPM = 500 frames; 1 bar (4 bt) = 2000 frames
    PreviewEngine eng;
    PreviewParams p;
    p.crossfadeMs = 0.0;
    p.previewMode = PreviewMode::Audio;
    eng.prepare(kSr, 32.0);
    eng.setParams(p);

    TransportInfo info{ kSr, 120.0, 4, 4, true, true, 0.0 };
    auto beatImpulse = [](int64_t frame) { return (frame % 500 == 0) ? 1.0f : 0.0f; };

    // Record to beat 16.37 (8185 frames).
    feedConstantBlocks(eng, info, 8185, 100, beatImpulse);
    eng.triggerStep(kStep1Bar); // 4 beats = 2000 frames
    feedConstantBlocks(eng, info, 200, 100, beatImpulse);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.isLoopPlaying());

    auto runHostAtBeat = [&](double startBeat, int totalSamples, int blockSize, bool playing) {
        std::vector<float> out;
        out.reserve(static_cast<size_t>(totalSamples));
        std::vector<float> zeros(blockSize, 0.0f), outL(blockSize), outR(blockSize);
        int done = 0;
        while (done < totalSamples) {
            const int n = std::min(blockSize, totalSamples - done);
            info.isPlaying = playing;
            info.songPosBeats = startBeat + (playing ? samplesToBeats(static_cast<double>(done), info.bpm, kSr) : 0.0);
            int midiOut = 0;
            eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), n,
                             nullptr, 0, nullptr, 0, midiOut);
            out.insert(out.end(), outL.begin(), outL.begin() + n);
            done += n;
        }
        return out;
    };

    auto checkImpulsesOnIntegerBeats = [&](const std::vector<float>& out, double startBeat, int minExpected) {
        int hits = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            if (out[i] > 0.5f) {
                const double absBeat = startBeat + samplesToBeats(static_cast<double>(i), info.bpm, kSr);
                const double frac = std::fabs(absBeat - std::round(absBeat));
                RC_CHECK(frac < 0.005);
                ++hits;
            }
        }
        RC_CHECK(hits >= minExpected);
    };

    // Pause host for an arbitrary non-multiple frame duration (1373 frames).
    (void)runHostAtBeat(16.77, 1373, 100, false);
    RC_CHECK(eng.isLoopPaused());

    // 1. Restart host at beat 0.0 (bar 1).
    auto outRestart = runHostAtBeat(0.0, 2500, 100, true);
    RC_CHECK(eng.isLoopPlaying());
    checkImpulsesOnIntegerBeats(outRestart, 0.0, 4);

    // 2. Pause & resume mid-bar at beat 21.5.
    (void)runHostAtBeat(5.0, 777, 100, false);
    RC_CHECK(eng.isLoopPaused());
    auto outMidResume = runHostAtBeat(21.5, 2500, 100, true);
    RC_CHECK(eng.isLoopPlaying());
    checkImpulsesOnIntegerBeats(outMidResume, 21.5, 4);

    // 3. Host seek/jump mid-playback from 26.5 to 5.7.
    auto outSeek = runHostAtBeat(5.7, 2500, 100, true);
    RC_CHECK(eng.isLoopPlaying());
    checkImpulsesOnIntegerBeats(outSeek, 5.7, 4);

    // 4. Window Shift (-1.25 beats) after pause & restart.
    (void)runHostAtBeat(10.7, 611, 100, false);
    eng.setShiftBeats(-1.25);
    auto outShifted = runHostAtBeat(4.0, 2500, 100, true);
    checkImpulsesOnIntegerBeats(outShifted, 4.0, 4);
}

RC_TEST(IndependentPlayPauseToggle) {
    constexpr double kSr = 1000.0;
    PreviewEngine eng;
    PreviewParams p;
    p.crossfadeMs = 0.0;
    p.previewMode = PreviewMode::Audio;
    eng.prepare(kSr, 32.0);
    eng.setParams(p);

    TransportInfo info{ kSr, 120.0, 4, 4, true, true, 0.0 };
    auto beatImpulse = [](int64_t frame) { return (frame % 500 == 0) ? 1.0f : 0.0f; };

    auto stepBlocks = [&](int totalSamples, bool playing, double startBeat, std::vector<float>* out = nullptr) {
        std::vector<float> inL(100, 0.0f), inR(100, 0.0f), outL(100), outR(100);
        int64_t baseF = eng.clock().totalFrames();
        int done = 0;
        while (done < totalSamples) {
            const int n = std::min(100, totalSamples - done);
            for (int i = 0; i < n; ++i) {
                const float v = beatImpulse(baseF + done + i);
                inL[i] = v;
                inR[i] = v;
            }
            info.isPlaying = playing;
            info.songPosBeats = startBeat + (playing ? samplesToBeats(static_cast<double>(done), info.bpm, kSr) : 0.0);
            int midiOut = 0;
            eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), n,
                             nullptr, 0, nullptr, 0, midiOut);
            if (out) {
                out->insert(out->end(), outL.begin(), outL.begin() + n);
            }
            done += n;
        }
    };

    // 1. Toggle Play from idle activates lastStep (4 bars = 8000 frames) and plays.
    stepBlocks(8000, false, 0.0);
    RC_CHECK(!eng.isActive());
    eng.toggleLoopPlaying();
    stepBlocks(200, false, 0.0);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.isLoopPlaying());

    // 2. Pause while host is paused.
    eng.toggleLoopPlaying();
    stepBlocks(200, false, 0.0);
    RC_CHECK(eng.isActive());
    RC_CHECK(eng.isLoopPaused());

    // 3. Play independently while host is still paused; then start host -> stays playing & resyncs to host beat.
    eng.toggleLoopPlaying();
    stepBlocks(333, false, 0.0);
    RC_CHECK(eng.isLoopPlaying());
    std::vector<float> resyncedOut;
    stepBlocks(2500, true, 0.0, &resyncedOut);
    RC_CHECK(eng.isLoopPlaying());
    int hits = 0;
    for (size_t i = 0; i < resyncedOut.size(); ++i) {
        if (resyncedOut[i] > 0.5f) {
            const double absBeat = samplesToBeats(static_cast<double>(i), info.bpm, kSr);
            RC_CHECK(std::fabs(absBeat - std::round(absBeat)) < 0.005);
            ++hits;
        }
    }
    RC_CHECK(hits >= 4);

    // 4. User pauses while host is playing -> stays paused even across host stop/start.
    eng.toggleLoopPlaying();
    stepBlocks(500, true, 5.0);
    RC_CHECK(eng.isLoopPaused());
    stepBlocks(500, false, 6.0);
    RC_CHECK(eng.isLoopPaused());
    stepBlocks(500, true, 0.0);
    RC_CHECK(eng.isLoopPaused());

    // 5. User clicks Play while host is playing -> resumes in time with host.
    eng.toggleLoopPlaying();
    std::vector<float> resumeOut;
    stepBlocks(2500, true, 1.0, &resumeOut);
    RC_CHECK(eng.isLoopPlaying());
    int resumeHits = 0;
    for (size_t i = 0; i < resumeOut.size(); ++i) {
        if (resumeOut[i] > 0.5f) {
            const double absBeat = 1.0 + samplesToBeats(static_cast<double>(i), info.bpm, kSr);
            RC_CHECK(std::fabs(absBeat - std::round(absBeat)) < 0.005);
            ++resumeHits;
        }
    }
    RC_CHECK(resumeHits >= 4);
}
