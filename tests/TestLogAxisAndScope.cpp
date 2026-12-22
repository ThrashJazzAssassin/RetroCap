#include "TestHarness.h"

#include "dsp/LogScope.h"
#include "dsp/PreviewEngine.h"
#include "ui/LogAxis.h"

#include <cmath>
#include <vector>

using namespace retrocap;

RC_TEST(LogAxisInvertibilityAndLadderSteps) {
    const double ages[] = {
        0.0, 1.0 / 64.0, 1.0 / 16.0, 1.0 / 4.0, 1.0, 4.0, 16.0, 64.0, 256.0
    };
    for (double barBeats : { 4.0, 3.0 }) {
        const double maxB = logAxisMaxBeats(barBeats);
        double prevNorm = 2.0;
        for (double age : ages) {
            if (age > maxB) {
                continue;
            }
            const double u = ageToNormX(age, barBeats);
            const double roundTrip = normXToAge(u, barBeats);
            RC_EXPECT_NEAR(roundTrip, age, 1e-6);
            RC_CHECK(u < prevNorm);
            prevNorm = u;
        }
        // First bar occupies ~25% of the strip width (from right edge).
        RC_EXPECT_NEAR(1.0 - ageToNormX(barBeats, barBeats), 0.25, 0.01);
    }

    // Exact ladder step round-trip, monotonicity, pixel hit-test, and spacing for beats 1..8.
    for (int beats = 1; beats <= 8; ++beats) {
        const double barBeats = static_cast<double>(beats);
        double prevNorm = 2.0;
        float prevLabeledX = 10000.0f;
        for (int s = 0; s < kNumLadderSteps; ++s) {
            const double b = stepBaseBeats(s, barBeats);
            const double u = ageToNormX(b, barBeats);
            RC_CHECK(u < prevNorm);
            prevNorm = u;

            RC_CHECK(ageToNearestStep(b, barBeats) == s);

            const float px = ageToPixelX(stepLengthBeats(s, beats, 4.0), barBeats, 8.0f, 904.0f);
            const double backAge = pixelXToAge(px, barBeats, 8.0f, 904.0f);
            RC_CHECK(ageToNearestStep(backAge, barBeats) == s);

            if (s >= 6) {
                RC_CHECK(prevLabeledX - px >= 40.0f);
                prevLabeledX = px;
            }
        }
    }
}

RC_TEST(LogScopeSnapshotWaveformMidiAndTripleBuffer) {
    constexpr double kSr = 4800.0;
    PreviewEngine eng;
    eng.prepare(kSr, 16.0);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};
    std::vector<float> inL(256, 0.5f), inR(256, -0.5f), outL(256), outR(256);
    int outMidi = 0;

    MidiEvent noteOn{0, 0.0, 0x90, 60, 110};
    eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                     &noteOn, 1, nullptr, 0, outMidi);

    for (int f = 256; f < 9600; f += 256) {
        info.songPosBeats = samplesToBeats(static_cast<double>(f), info.bpm, kSr);
        if (f == 2560) {
            MidiEvent noteOff{f, info.songPosBeats, 0x80, 60, 0};
            eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                             &noteOff, 1, nullptr, 0, outMidi);
        } else {
            eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                             nullptr, 0, nullptr, 0, outMidi);
        }
    }

    eng.triggerStep(kStep1Bar);
    eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 256,
                     nullptr, 0, nullptr, 0, outMidi);

    LogScopeTripleBuffer tb;
    buildLogScopeSnapshot(eng, true, tb.writeBuffer());
    tb.publish();

    LogScopeSnapshot read{};
    RC_CHECK(tb.consume(read));
    RC_CHECK(!tb.consume(read)); // already consumed

    float maxPeak = 0.0f;
    for (int i = 0; i < LogScopeSnapshot::kNumBins; ++i) {
        maxPeak = std::max(maxPeak, read.peakBins[i]);
    }
    RC_CHECK(maxPeak >= 0.49f);
    RC_CHECK(read.noteCount >= 1);
    RC_CHECK(read.notes[0].pitch == 60);
    RC_CHECK(read.minPitch < 60 && read.maxPitch > 60);
    RC_CHECK(read.previewActive);
    RC_CHECK(read.loopStartAgeBeats > read.loopEndAgeBeats);
}

RC_TEST(LogScopeFreezesVisualAtCapturePoint) {
    constexpr double kSr = 1000.0; // 1 bar (4 bt @ 120 BPM) = 2000 frames
    PreviewEngine eng;
    eng.prepare(kSr, 32.0);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};
    std::vector<float> quietL(200, 0.2f), quietR(200, 0.2f), outL(200), outR(200);
    std::vector<float> loudL(200, 0.95f), loudR(200, 0.95f);
    int outMidi = 0;

    // Record 1 bar of quiet audio (0.2) + Note 60.
    MidiEvent note60{200, 0.4, 0x90, 60, 100};
    eng.processBlock(info, quietL.data(), quietR.data(), outL.data(), outR.data(), 200,
                     &note60, 1, nullptr, 0, outMidi);
    for (int f = 200; f < 2000; f += 200) {
        info.songPosBeats = samplesToBeats(static_cast<double>(f), info.bpm, kSr);
        eng.processBlock(info, quietL.data(), quietR.data(), outL.data(), outR.data(), 200,
                         nullptr, 0, nullptr, 0, outMidi);
    }

    // Trigger 1-bar preview at frame 2000.
    eng.triggerStep(kStep1Bar);
    eng.processBlock(info, loudL.data(), loudR.data(), outL.data(), outR.data(), 200,
                     nullptr, 0, nullptr, 0, outMidi);

    // Feed loud audio (0.95) + Note 72 during the 4-bar grace period.
    MidiEvent note72{2400, 4.8, 0x90, 72, 110};
    eng.processBlock(info, loudL.data(), loudR.data(), outL.data(), outR.data(), 200,
                     &note72, 1, nullptr, 0, outMidi);
    for (int i = 0; i < 4; ++i) {
        info.songPosBeats = samplesToBeats(static_cast<double>(eng.clock().totalFrames()), info.bpm, kSr);
        eng.processBlock(info, loudL.data(), loudR.data(), outL.data(), outR.data(), 200,
                         nullptr, 0, nullptr, 0, outMidi);
    }

    LogScopeSnapshot snap{};
    buildLogScopeSnapshot(eng, true, snap);

    RC_CHECK(snap.previewActive);
    RC_EXPECT_NEAR(snap.loopEndAgeBeats, 0.0, 1e-6);

    float maxPeak = 0.0f;
    for (int i = 0; i < LogScopeSnapshot::kNumBins; ++i) {
        maxPeak = std::max(maxPeak, snap.peakBins[i]);
    }
    RC_CHECK(maxPeak <= 0.25f);

    bool saw60 = false;
    bool saw72 = false;
    for (int i = 0; i < snap.noteCount; ++i) {
        if (snap.notes[i].pitch == 60) saw60 = true;
        if (snap.notes[i].pitch == 72) saw72 = true;
    }
    RC_CHECK(saw60);
    RC_CHECK(!saw72);
}

RC_TEST(LogScopeKeepsNewestNotesBeyondCapacity) {
    constexpr double kSr = 1000.0; // 1 beat @ 120 BPM = 500 frames
    PreviewEngine eng;
    eng.prepare(kSr, 32.0);

    TransportInfo info{kSr, 120.0, 4, 4, true, true, 0.0};
    std::vector<float> zeros(10, 0.0f), outL(10), outR(10);
    int outMidi = 0;

    const int totalToSend = LogScopeSnapshot::kMaxNotes + 200;
    for (int i = 0; i < totalToSend; ++i) {
        const bool isNewest = (i >= totalToSend - 50);
        const uint8_t pitch = isNewest ? 76 : 48;
        const int64_t f = eng.clock().totalFrames();
        const double beat = samplesToBeats(static_cast<double>(f), info.bpm, kSr);
        MidiEvent pair[2] = {
            { f,     beat,        0x90, pitch, 100 },
            { f + 4, beat + 0.01, 0x80, pitch, 0   }
        };
        info.songPosBeats = beat;
        eng.processBlock(info, zeros.data(), zeros.data(), outL.data(), outR.data(), 10,
                         pair, 2, nullptr, 0, outMidi);
    }

    LogScopeSnapshot snap{};
    buildLogScopeSnapshot(eng, true, snap);

    RC_CHECK(snap.noteCount == LogScopeSnapshot::kMaxNotes);
    int newestCount = 0;
    for (int i = 0; i < snap.noteCount; ++i) {
        if (snap.notes[i].pitch == 76) {
            ++newestCount;
            RC_CHECK(snap.notes[i].startNormX > 0.5f);
            RC_CHECK(snap.notes[i].endNormX >= snap.notes[i].startNormX);
        }
    }
    RC_CHECK(newestCount == 50);
    RC_CHECK(snap.maxPitch >= 76);
}
