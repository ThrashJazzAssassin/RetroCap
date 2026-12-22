#include "dsp/LogScope.h"

#include "dsp/MusicalTime.h"
#include "dsp/PreviewEngine.h"
#include "ui/LogAxis.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace retrocap {

void buildLogScopeSnapshot(const PreviewEngine& engine,
                           bool latchMode,
                           LogScopeSnapshot& out) noexcept {
    const AudioRingBuffer& audio = engine.audioRings().activeReadRing();
    const MidiRingBuffer& midi = engine.midiRings().activeReadRing();
    const double barBeats = static_cast<double>(clampBeatsMultiplier(engine.params().beatsMultiplier));
    const double bpm = (engine.clock().bpm() > 1.0) ? engine.clock().bpm() : 120.0;
    const double sr = (engine.clock().sampleRate() > 1.0) ? engine.clock().sampleRate() : 48000.0;
    const double maxAgeBeats = logAxisMaxBeats(barBeats);

    out.barBeats = barBeats;
    out.bpm = bpm;
    out.previewActive = engine.isActive();
    out.loopPlaying = engine.isLoopPlaying();
    out.hostPlaying = engine.clock().isPlaying();
    out.captureFrozen = engine.audioRings().isCaptureFrozen();
    out.previewingAudio = engine.isPreviewingAudio();
    out.previewingMidi = engine.isPreviewingMidi();
    out.thru = engine.params().thru;
    out.latchMode = latchMode;
    out.activeStep = engine.activeStep();
    out.beatsMultiplier = engine.params().beatsMultiplier;
    out.previewMode = static_cast<int>(engine.params().previewMode);
    out.shiftBeats = engine.isActive() ? engine.appliedShiftBeats() : engine.params().shiftBeats;
    out.crossfadeMs = engine.params().crossfadeMs;

    int64_t refWriteFrame = audio.writeFrame();
    if (engine.isActive()) {
        const int64_t loopEndF = static_cast<int64_t>(std::llround(engine.loopEndFrame()));
        refWriteFrame = std::min(audio.writeFrame(), std::max(engine.anchorLoopEndFrame(), loopEndF));
    }
    const int64_t oldestFrame = audio.oldestFrame();
    out.recordedAgeBeats = samplesToBeats(static_cast<double>(std::max<int64_t>(0, refWriteFrame - oldestFrame)),
                                          bpm, sr);

    // 1. Waveform bins: bin 0 = left edge (64 bars ago), bin kNumBins-1 = right edge (NOW).
    for (int b = 0; b < LogScopeSnapshot::kNumBins; ++b) {
        const double u0 = static_cast<double>(b) / static_cast<double>(LogScopeSnapshot::kNumBins);
        const double u1 = static_cast<double>(b + 1) / static_cast<double>(LogScopeSnapshot::kNumBins);
        const double ageOlder = normXToAge(u0, barBeats);
        const double ageNewer = normXToAge(u1, barBeats);

        const int64_t f0 = refWriteFrame - static_cast<int64_t>(std::llround(beatsToSamples(ageOlder, bpm, sr)));
        const int64_t f1 = refWriteFrame - static_cast<int64_t>(std::llround(beatsToSamples(ageNewer, bpm, sr)));
        const int64_t startF = std::min(std::min(f0, f1), refWriteFrame - 1);
        const int64_t endF = std::min(refWriteFrame, std::max(startF + 1, std::max(f0, f1)));
        out.peakBins[b] = audio.peakInRange(startF, endF);
    }

    // 2. MIDI piano-roll notes culled to the visible 64-bar window.
    out.noteCount = 0;
    const int64_t windowFrames = static_cast<int64_t>(std::llround(beatsToSamples(maxAgeBeats, bpm, sr)));
    const int64_t windowStart = std::max(oldestFrame, refWriteFrame - windowFrames);

    // Track open NoteOn sequence index per (ch, key) while scanning chronologically.
    // Newest-wins circular write keeps the most recent kMaxNotes visible even in dense MIDI history.
    int32_t openNoteSeq[16][128];
    std::memset(openNoteSeq, -1, sizeof(openNoteSeq));
    int32_t totalNotes = 0;

    midi.forEachInFrameRange(windowStart, refWriteFrame, [&](const MidiEvent& ev) {
        const uint8_t ch = ev.channel();
        const uint8_t key = ev.data1 & 0x7Fu;
        const double ageBeats = samplesToBeats(static_cast<double>(std::max<int64_t>(0, refWriteFrame - ev.absFrame)),
                                               bpm, sr);
        const float normX = static_cast<float>(ageToNormX(ageBeats, barBeats));

        if (ev.isNoteOn()) {
            // Close previous note on same key if it is still in a live slot.
            const int32_t prevSeq = openNoteSeq[ch][key];
            if (prevSeq >= 0 && (totalNotes - prevSeq) < LogScopeSnapshot::kMaxNotes) {
                const int prevSlot = prevSeq % LogScopeSnapshot::kMaxNotes;
                out.notes[prevSlot].endNormX = std::max(out.notes[prevSlot].startNormX, normX);
            }
            const int slot = totalNotes % LogScopeSnapshot::kMaxNotes;
            out.notes[slot].startNormX = normX;
            out.notes[slot].endNormX = 1.0f; // extended to NOW until NoteOff arrives
            out.notes[slot].pitch = key;
            out.notes[slot].velocity = ev.data2;
            openNoteSeq[ch][key] = totalNotes;
            ++totalNotes;
        } else if (ev.isNoteOff()) {
            const int32_t prevSeq = openNoteSeq[ch][key];
            if (prevSeq >= 0 && (totalNotes - prevSeq) <= LogScopeSnapshot::kMaxNotes) {
                const int prevSlot = prevSeq % LogScopeSnapshot::kMaxNotes;
                out.notes[prevSlot].endNormX = std::max(out.notes[prevSlot].startNormX, normX);
                openNoteSeq[ch][key] = -1;
            }
        }
    });

    out.noteCount = std::min<int>(totalNotes, LogScopeSnapshot::kMaxNotes);
    if (out.noteCount > 0) {
        uint8_t seenMin = 127;
        uint8_t seenMax = 0;
        for (int i = 0; i < out.noteCount; ++i) {
            seenMin = std::min(seenMin, out.notes[i].pitch);
            seenMax = std::max(seenMax, out.notes[i].pitch);
        }
        int lo = static_cast<int>(seenMin) - 2;
        int hi = static_cast<int>(seenMax) + 2;
        if (hi - lo < 12) {
            const int mid = (lo + hi) / 2;
            lo = mid - 6;
            hi = mid + 6;
        }
        out.minPitch = static_cast<uint8_t>(std::clamp(lo, 0, 127));
        out.maxPitch = static_cast<uint8_t>(std::clamp(hi, static_cast<int>(out.minPitch) + 1, 127));
    } else {
        out.minPitch = 48;
        out.maxPitch = 84;
    }

    // 3. Active loop bracket & playhead positions (in beats ago relative to refWriteFrame).
    if (engine.isActive()) {
        out.loopStartAgeBeats = samplesToBeats(
            std::max(0.0, static_cast<double>(refWriteFrame) - engine.loopStartFrame()), bpm, sr);
        out.loopEndAgeBeats = samplesToBeats(
            std::max(0.0, static_cast<double>(refWriteFrame) - engine.loopEndFrame()), bpm, sr);
        out.playheadAgeBeats = samplesToBeats(
            std::max(0.0, static_cast<double>(refWriteFrame) - engine.playheadFrame()), bpm, sr);
    } else {
        out.loopStartAgeBeats = 0.0;
        out.loopEndAgeBeats = 0.0;
        out.playheadAgeBeats = 0.0;
    }
}

} // namespace retrocap
