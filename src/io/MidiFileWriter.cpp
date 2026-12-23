#include "io/MidiFileWriter.h"

#include "dsp/MusicalTime.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <vector>

namespace retrocap {

namespace {

void setError(std::string* errorOut, const std::string& msg) {
    if (errorOut) {
        *errorOut = msg;
    }
}

void pushU16BE(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void pushU32BE(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void pushVLQ(std::vector<uint8_t>& buf, uint64_t value) {
    uint8_t bytes[10];
    int count = 0;
    bytes[count++] = static_cast<uint8_t>(value & 0x7Fu);
    value >>= 7;
    while (value > 0 && count < 10) {
        bytes[count++] = static_cast<uint8_t>((value & 0x7Fu) | 0x80u);
        value >>= 7;
    }
    for (int i = count - 1; i >= 0; --i) {
        buf.push_back(bytes[i]);
    }
}

uint8_t timeSigDenomPower(int denom) noexcept {
    if (denom <= 0) {
        return 2; // quarter note (/4)
    }
    uint8_t p = 0;
    int d = denom;
    while (d > 1 && p < 7) {
        d >>= 1;
        ++p;
    }
    return p;
}

struct TimedMidiMsg {
    int64_t tick = 0;
    uint8_t status = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;
};

bool writeMidiFromCollected(const MidiWriteParams& params,
                            const std::vector<MidiEvent>& rawEvents,
                            std::string* errorOut) {
    if (params.filePath.empty()) {
        setError(errorOut, "MIDI file path is empty");
        return false;
    }
    if (params.exportNumFrames < 0) {
        setError(errorOut, "MIDI exportNumFrames must be non-negative");
        return false;
    }

    const double safeSr = (params.sampleRate > 1.0) ? params.sampleRate : 48000.0;
    const double safeBpm = (params.bpm > 1.0) ? params.bpm : 120.0;
    const uint16_t ppqn = (params.ppqn > 0) ? params.ppqn : 960u;
    const int safeNum = std::clamp(params.timeSigNum > 0 ? params.timeSigNum : 4, 1, 255);
    const uint8_t denPow = timeSigDenomPower(params.timeSigDen);

    const int64_t exportEndFrame = params.exportStartFrame + params.exportNumFrames;
    const int64_t exportEndTick = std::max<int64_t>(
        0,
        static_cast<int64_t>(std::llround(
            samplesToBeats(static_cast<double>(params.exportNumFrames), safeBpm, safeSr) * static_cast<double>(ppqn))));

    std::vector<TimedMidiMsg> msgs;
    msgs.reserve(rawEvents.size() + 16);

    for (const MidiEvent& ev : rawEvents) {
        if (ev.absFrame < params.exportStartFrame || ev.absFrame >= exportEndFrame) {
            continue;
        }
        const uint8_t type = ev.status & 0xF0u;
        if (type < 0x80u || type >= 0xF0u) {
            continue;
        }
        const int64_t relFrame = ev.absFrame - params.exportStartFrame;
        const int64_t tick = std::max<int64_t>(
            0,
            static_cast<int64_t>(std::llround(
                samplesToBeats(static_cast<double>(relFrame), safeBpm, safeSr) * static_cast<double>(ppqn))));
        msgs.push_back({ tick, ev.status, static_cast<uint8_t>(ev.data1 & 0x7Fu), static_cast<uint8_t>(ev.data2 & 0x7Fu) });
    }

    std::stable_sort(msgs.begin(), msgs.end(), [](const TimedMidiMsg& a, const TimedMidiMsg& b) {
        return a.tick < b.tick;
    });

    // Filter orphan NoteOffs and close any still-held notes at exportEndTick.
    std::vector<TimedMidiMsg> cleanMsgs;
    cleanMsgs.reserve(msgs.size() + 16);

    int64_t rotTick = 0;
    if (params.rotationOffsetFrames > 0 && params.exportNumFrames > 0 && exportEndTick > 0) {
        const int64_t rotFrames = wrapIndex(params.rotationOffsetFrames, params.exportNumFrames);
        const int64_t rawRotTick = static_cast<int64_t>(std::llround(
            samplesToBeats(static_cast<double>(rotFrames), safeBpm, safeSr) * static_cast<double>(ppqn)));
        rotTick = wrapIndex(rawRotTick, exportEndTick);
    }

    if (rotTick == 0) {
        uint16_t activeNotes[16][128]{};
        int64_t lastEventTick = 0;

        for (const TimedMidiMsg& m : msgs) {
            const uint8_t type = m.status & 0xF0u;
            const uint8_t ch = m.status & 0x0Fu;
            const bool isNoteOn = (type == 0x90u && m.data2 > 0);
            const bool isNoteOff = (type == 0x80u || (type == 0x90u && m.data2 == 0));

            if (isNoteOn) {
                if (activeNotes[ch][m.data1] < UINT16_MAX) {
                    ++activeNotes[ch][m.data1];
                }
                cleanMsgs.push_back(m);
                lastEventTick = std::max(lastEventTick, m.tick);
            } else if (isNoteOff) {
                if (activeNotes[ch][m.data1] == 0) {
                    continue; // skip orphan NoteOff
                }
                --activeNotes[ch][m.data1];
                cleanMsgs.push_back(m);
                lastEventTick = std::max(lastEventTick, m.tick);
            } else {
                cleanMsgs.push_back(m);
                lastEventTick = std::max(lastEventTick, m.tick);
            }
        }

        const int64_t closeTick = std::max(lastEventTick, exportEndTick);
        for (int ch = 0; ch < 16; ++ch) {
            for (int key = 0; key < 128; ++key) {
                while (activeNotes[ch][key] > 0) {
                    cleanMsgs.push_back({ closeTick, static_cast<uint8_t>(0x80u | ch), static_cast<uint8_t>(key), 0u });
                    --activeNotes[ch][key];
                }
            }
        }
    } else {
        struct NoteSpan {
            int64_t onTick = 0;
            int64_t offTick = 0;
            uint8_t ch = 0;
            uint8_t key = 0;
            uint8_t vel = 100;
        };

        std::vector<NoteSpan> spans;
        std::vector<size_t> openStack[16][128];
        std::vector<TimedMidiMsg> nonNoteMsgs;

        for (const TimedMidiMsg& m : msgs) {
            const uint8_t type = m.status & 0xF0u;
            const uint8_t ch = m.status & 0x0Fu;
            const bool isNoteOn = (type == 0x90u && m.data2 > 0);
            const bool isNoteOff = (type == 0x80u || (type == 0x90u && m.data2 == 0));

            if (isNoteOn) {
                const size_t idx = spans.size();
                spans.push_back({ m.tick, exportEndTick, ch, m.data1, m.data2 });
                openStack[ch][m.data1].push_back(idx);
            } else if (isNoteOff) {
                auto& stack = openStack[ch][m.data1];
                if (stack.empty()) {
                    continue; // skip orphan NoteOff
                }
                const size_t idx = stack.back();
                stack.pop_back();
                spans[idx].offTick = std::max(spans[idx].onTick + 1, std::min(m.tick, exportEndTick));
            } else {
                nonNoteMsgs.push_back(m);
            }
        }

        constexpr int64_t kDownbeatSnapTicks = 4;
        for (const NoteSpan& n : spans) {
            int64_t newOn = 0;
            int64_t newOff = 1;
            if (n.onTick >= rotTick) {
                newOn = n.onTick - rotTick;
                newOff = std::min(exportEndTick, std::max(newOn + 1, n.offTick - rotTick));
            } else if (n.offTick <= rotTick) {
                newOn = n.onTick + (exportEndTick - rotTick);
                newOff = std::min(exportEndTick, std::max(newOn + 1, n.offTick + (exportEndTick - rotTick)));
            } else if ((rotTick - n.onTick) <= kDownbeatSnapTicks) {
                // Rounding jitter right before the downbeat — snap cleanly to tick 0.
                newOn = 0;
                newOff = std::min(exportEndTick, std::max<int64_t>(1, n.offTick - rotTick));
            } else {
                // Genuine pickup/anticipation crossing the downbeat — clamp to bar end.
                newOn = n.onTick + (exportEndTick - rotTick);
                newOff = exportEndTick;
            }
            cleanMsgs.push_back({ newOn, static_cast<uint8_t>(0x90u | n.ch), n.key, n.vel });
            cleanMsgs.push_back({ newOff, static_cast<uint8_t>(0x80u | n.ch), n.key, 0u });
        }

        for (const TimedMidiMsg& m : nonNoteMsgs) {
            cleanMsgs.push_back({ wrapIndex(m.tick - rotTick, exportEndTick), m.status, m.data1, m.data2 });
        }

        // Order NoteOffs before NoteOns at the exact same tick to avoid re-trigger chokes.
        std::stable_sort(cleanMsgs.begin(), cleanMsgs.end(), [](const TimedMidiMsg& a, const TimedMidiMsg& b) {
            if (a.tick != b.tick) {
                return a.tick < b.tick;
            }
            const bool aIsNoteOn = ((a.status & 0xF0u) == 0x90u && a.data2 > 0);
            const bool bIsNoteOn = ((b.status & 0xF0u) == 0x90u && b.data2 > 0);
            return (!aIsNoteOn && bIsNoteOn);
        });
    }

    // Build MTrk bytes.
    std::vector<uint8_t> track;
    track.reserve(cleanMsgs.size() * 4 + 32);

    // Tempo meta-event (delta 0)
    const uint32_t usPerQuarter = static_cast<uint32_t>(
        std::clamp<int64_t>(std::llround(60000000.0 / safeBpm), 1, 0x00FFFFFF));
    pushVLQ(track, 0);
    track.push_back(0xFFu);
    track.push_back(0x51u);
    track.push_back(0x03u);
    track.push_back(static_cast<uint8_t>((usPerQuarter >> 16) & 0xFFu));
    track.push_back(static_cast<uint8_t>((usPerQuarter >> 8) & 0xFFu));
    track.push_back(static_cast<uint8_t>(usPerQuarter & 0xFFu));

    // Time signature meta-event (delta 0)
    pushVLQ(track, 0);
    track.push_back(0xFFu);
    track.push_back(0x58u);
    track.push_back(0x04u);
    track.push_back(static_cast<uint8_t>(safeNum));
    track.push_back(denPow);
    track.push_back(24u); // MIDI clocks per metronome click
    track.push_back(8u);  // 32nd notes per quarter

    int64_t prevTick = 0;
    for (const TimedMidiMsg& m : cleanMsgs) {
        const int64_t delta = std::max<int64_t>(0, m.tick - prevTick);
        pushVLQ(track, static_cast<uint64_t>(delta));
        prevTick = std::max(prevTick, m.tick);

        const uint8_t type = m.status & 0xF0u;
        track.push_back(m.status);
        track.push_back(m.data1);
        if (type != 0xC0u && type != 0xD0u) {
            track.push_back(m.data2);
        }
    }

    // End-of-Track meta-event
    const int64_t eotDelta = std::max<int64_t>(0, std::max(prevTick, exportEndTick) - prevTick);
    pushVLQ(track, static_cast<uint64_t>(eotDelta));
    track.push_back(0xFFu);
    track.push_back(0x2Fu);
    track.push_back(0x00u);

    // Build complete SMF file bytes (header + track).
    std::vector<uint8_t> header;
    header.reserve(22);
    header.insert(header.end(), { 'M', 'T', 'h', 'd' });
    pushU32BE(header, 6u);
    pushU16BE(header, 0u); // Format 0 (single track)
    pushU16BE(header, 1u); // 1 track
    pushU16BE(header, ppqn);

    std::vector<uint8_t> trkHdr;
    trkHdr.reserve(8);
    trkHdr.insert(trkHdr.end(), { 'M', 'T', 'r', 'k' });
    pushU32BE(trkHdr, static_cast<uint32_t>(track.size()));

    const std::filesystem::path fsPath(params.filePath);
    if (fsPath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(fsPath.parent_path(), ec);
        if (ec) {
            setError(errorOut, "Failed to create MIDI parent directory: " + ec.message());
            return false;
        }
    }

    std::ofstream os(fsPath, std::ios::binary | std::ios::trunc);
    if (!os.is_open()) {
        setError(errorOut, "Failed to open MIDI file for writing: " + params.filePath);
        return false;
    }

    os.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    os.write(reinterpret_cast<const char*>(trkHdr.data()), static_cast<std::streamsize>(trkHdr.size()));
    os.write(reinterpret_cast<const char*>(track.data()), static_cast<std::streamsize>(track.size()));
    os.flush();
    if (!os.good()) {
        setError(errorOut, "I/O error while writing MIDI file: " + params.filePath);
        return false;
    }
    return true;
}

} // namespace

bool writeMidiFromRing(const MidiWriteParams& params,
                       const MidiRingBuffer& ring,
                       std::string* errorOut) {
    std::vector<MidiEvent> collected;
    const int64_t endFrame = params.exportStartFrame + params.exportNumFrames;
    ring.forEachInFrameRange(params.exportStartFrame, endFrame, [&](const MidiEvent& ev) {
        collected.push_back(ev);
    });
    return writeMidiFromCollected(params, collected, errorOut);
}

bool writeMidiFromEvents(const MidiWriteParams& params,
                         const std::vector<MidiEvent>& events,
                         std::string* errorOut) {
    return writeMidiFromCollected(params, events, errorOut);
}

} // namespace retrocap
