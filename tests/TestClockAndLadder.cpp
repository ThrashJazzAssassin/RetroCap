#include "TestHarness.h"

#include "dsp/HostClock.h"
#include "dsp/MusicalTime.h"
#include "dsp/PreviewEngine.h"
#include "dsp/RepeatLadder.h"

#include <cmath>
#include <cstring>
#include <vector>

using namespace retrocap;

RC_TEST(LadderPowerOfTwoAndBeatsMultiplier) {
    RC_EXPECT_NEAR(stepBaseBeats(0, 4.0), 1.0 / 64.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(6, 4.0), 1.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(7, 4.0), 2.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(kStep1Bar, 4.0), 4.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(kStep2Bars, 4.0), 8.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(kStep4Bars, 4.0), 16.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(kStep64Bars, 4.0), 256.0, 1e-12);

    // 3/4 meter
    RC_EXPECT_NEAR(barLengthBeats(3, 4), 3.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(kStep1Bar, 3.0), 3.0, 1e-12);
    RC_EXPECT_NEAR(stepBaseBeats(kStep2Bars, 3.0), 6.0, 1e-12);

    // Beats 1..8 multiplier (4 = standard 4-beat bar).
    RC_EXPECT_NEAR(kDefaultBeatsMultiplier, 4.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep1Bar, 4, 4.0), 4.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep1Bar, 3, 4.0), 3.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep1Bar, 5, 4.0), 5.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep1Bar, 8, 4.0), 8.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep1Bar, 99, 4.0), 8.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep1Bar, 0, 4.0), 1.0, 1e-12);
    RC_EXPECT_NEAR(stepLengthBeats(kStep2Bars, 3, 4.0), 6.0, 1e-12);

    // Unified geometric power-of-2 ladder across all beats multipliers 1..8 and steps 0..14.
    for (int beats = 1; beats <= 8; ++beats) {
        const double bDouble = static_cast<double>(beats);
        for (int s = 0; s < kNumLadderSteps; ++s) {
            RC_EXPECT_NEAR(stepBaseBeats(s, bDouble), stepLengthBeats(s, beats, 4.0), 1e-12);
            if (s + 1 < kNumLadderSteps) {
                RC_EXPECT_NEAR(stepBaseBeats(s + 1, bDouble), 2.0 * stepBaseBeats(s, bDouble), 1e-12);
            }
        }
    }

    // Beats-aware label formatting.
    char buf[24]{};
    auto expectLabel = [&](int step, int beats, const char* expected) {
        formatStepLabel(step, beats, buf, sizeof(buf));
        RC_CHECK(std::strcmp(buf, expected) == 0);
    };
    expectLabel(6, 4, "1 bt");
    expectLabel(7, 4, "2 bt");
    expectLabel(8, 4, "1 bar");
    expectLabel(10, 4, "4 bars");

    expectLabel(6, 3, "3/4 bt");
    expectLabel(7, 3, "3/2 bt");
    expectLabel(8, 3, "3 bt");
    expectLabel(9, 3, "6 bt");
    expectLabel(10, 3, "12 bt");

    expectLabel(6, 2, "1/2 bt");
    expectLabel(7, 2, "1 bt");
    expectLabel(8, 2, "2 bt");

    expectLabel(6, 1, "1/4 bt");
    expectLabel(7, 1, "1/2 bt");
    expectLabel(8, 1, "1 bt");
    expectLabel(9, 1, "2 bt");

    expectLabel(6, 6, "3/2 bt");
    expectLabel(7, 6, "3 bt");
    expectLabel(8, 6, "6 bt");
}

RC_TEST(InternalBarPlayStartAlignment) {
    // Triggered at bar 5.3 with 2-bar loop: [3.3 .. 5.3) in beats = [14.0 .. 22.0) (4/4).
    // First bar downbeat inside is 16.0 (bar 5.0).
    RC_EXPECT_NEAR(computeInternalBarPlayStart(14.0, 8.0, 4.0), 16.0, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStartOffset(14.0, 8.0, 4.0), 2.0, 1e-9);

    // Already on bar downbeat: [12.0 .. 20.0) -> 12.0
    RC_EXPECT_NEAR(computeInternalBarPlayStart(12.0, 8.0, 4.0), 12.0, 1e-9);

    // Sub-bar with no internal bar downbeat: aligns to loopLength if it divides barBeats, else beat grid.
    RC_EXPECT_NEAR(computeInternalBarPlayStart(1.0, 1.0, 4.0), 1.0, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStart(1.3, 2.0, 4.0), 2.0, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStartOffset(1.3, 2.0, 4.0), 0.7, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStart(1.7, 1.0, 4.0), 2.0, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStartOffset(1.7, 1.0, 4.0), 0.3, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStart(1.1, 0.5, 4.0), 1.5, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStartOffset(1.1, 0.5, 4.0), 0.4, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStart(0.4, 3.0, 4.0), 1.0, 1e-9);
    RC_EXPECT_NEAR(computeInternalBarPlayStartOffset(0.4, 3.0, 4.0), 0.6, 1e-9);

    // 3/4 time: [4.0 .. 10.0) -> first multiple of 3 inside is 6.0
    RC_EXPECT_NEAR(computeInternalBarPlayStart(4.0, 6.0, 3.0), 6.0, 1e-9);
}

RC_TEST(HostClockSeekAndContinuousMonotonicity) {
    HostClock clock;
    clock.reset(48000.0);

    TransportInfo info{};
    info.sampleRate = 48000.0;
    info.bpm = 120.0;
    info.isPlaying = true;
    info.hasBeatPos = true;
    info.songPosBeats = 0.0;

    clock.beginBlock(info, 512);
    RC_CHECK(!clock.seekDetected());
    clock.endBlock(512);
    const double contAfter1 = clock.continuousBeats();

    // Jump host backwards sharply -> seek detected, continuous beats keep advancing.
    info.songPosBeats = 16.0;
    clock.beginBlock(info, 512);
    RC_CHECK(clock.seekDetected());
    clock.endBlock(512);
    RC_CHECK(clock.continuousBeats() > contAfter1);
    RC_CHECK(clock.totalFrames() == 1024);
}

RC_TEST(BlockSizeInvariance64Vs512) {
    constexpr double kSr = 48000.0;
    constexpr int kTotal = 4096 * 4;
    constexpr int kTriggerAt = 4096 * 2;

    auto runWithBlock = [&](int blockSize) {
        PreviewEngine eng;
        PreviewParams p;
        p.crossfadeMs = 0.0;
        p.previewMode = PreviewMode::Audio;
        eng.prepare(kSr, 8.0);
        eng.setParams(p);

        TransportInfo info{};
        info.sampleRate = kSr;
        info.bpm = 120.0;
        info.isPlaying = true;
        info.hasBeatPos = true;

        std::vector<float> outL(kTotal, 0.0f);
        std::vector<float> outR(kTotal, 0.0f);
        std::vector<float> inL(blockSize, 0.0f);
        std::vector<float> inR(blockSize, 0.0f);

        int pos = 0;
        while (pos < kTotal) {
            if (pos == kTriggerAt) {
                eng.triggerStep(3); // 1/8 beat
            }
            const int n = std::min(blockSize, kTotal - pos);
            for (int i = 0; i < n; ++i) {
                const float v = std::sin(0.05f * static_cast<float>(pos + i));
                inL[i] = v;
                inR[i] = -v;
            }
            info.songPosBeats = samplesToBeats(static_cast<double>(pos), info.bpm, kSr);
            int midiOut = 0;
            eng.processBlock(info, inL.data(), inR.data(),
                             outL.data() + pos, outR.data() + pos,
                             n, nullptr, 0, nullptr, 0, midiOut);
            pos += n;
        }
        return outL;
    };

    const auto out64 = runWithBlock(64);
    const auto out512 = runWithBlock(512);
    float maxDiff = 0.0f;
    for (int i = 0; i < kTotal; ++i) {
        maxDiff = std::max(maxDiff, std::fabs(out64[i] - out512[i]));
    }
    RC_CHECK(maxDiff < 1e-5f);
}
