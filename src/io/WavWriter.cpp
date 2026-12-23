#include "io/WavWriter.h"

#include "dsp/MusicalTime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace retrocap {

namespace {

void setError(std::string* errorOut, const std::string& msg) {
    if (errorOut) {
        *errorOut = msg;
    }
}

void writeU16LE(std::ostream& os, uint16_t v) {
    const unsigned char b[2] = {
        static_cast<unsigned char>(v & 0xFFu),
        static_cast<unsigned char>((v >> 8) & 0xFFu)
    };
    os.write(reinterpret_cast<const char*>(b), 2);
}

void writeU32LE(std::ostream& os, uint32_t v) {
    const unsigned char b[4] = {
        static_cast<unsigned char>(v & 0xFFu),
        static_cast<unsigned char>((v >> 8) & 0xFFu),
        static_cast<unsigned char>((v >> 16) & 0xFFu),
        static_cast<unsigned char>((v >> 24) & 0xFFu)
    };
    os.write(reinterpret_cast<const char*>(b), 4);
}

void writeF32LE(std::ostream& os, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    writeU32LE(os, bits);
}

void packPcm24LE(unsigned char* dst, float sample) noexcept {
    const float clamped = std::clamp(sample, -1.0f, 1.0f);
    int64_t q = std::llround(static_cast<double>(clamped) * 8388607.0);
    q = std::clamp<int64_t>(q, -8388608, 8388607);
    const uint32_t u = static_cast<uint32_t>(static_cast<int32_t>(q));
    dst[0] = static_cast<unsigned char>(u & 0xFFu);
    dst[1] = static_cast<unsigned char>((u >> 8) & 0xFFu);
    dst[2] = static_cast<unsigned char>((u >> 16) & 0xFFu);
}

void packF32LE(unsigned char* dst, float sample) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &sample, sizeof(bits));
    dst[0] = static_cast<unsigned char>(bits & 0xFFu);
    dst[1] = static_cast<unsigned char>((bits >> 8) & 0xFFu);
    dst[2] = static_cast<unsigned char>((bits >> 16) & 0xFFu);
    dst[3] = static_cast<unsigned char>((bits >> 24) & 0xFFu);
}

template <typename SampleReader>
bool writeWavImpl(const WavWriteParams& params, SampleReader&& readSample, std::string* errorOut) {
    if (params.filePath.empty()) {
        setError(errorOut, "WAV file path is empty");
        return false;
    }
    if (params.exportNumFrames <= 0) {
        setError(errorOut, "WAV exportNumFrames must be positive");
        return false;
    }
    const double safeSr = (params.sampleRate > 1.0) ? params.sampleRate : 48000.0;
    const double safeBpm = (params.bpm > 1.0) ? params.bpm : 120.0;
    const int safeNum = (params.timeSigNum > 0) ? params.timeSigNum : 4;
    const int safeDen = (params.timeSigDen > 0) ? params.timeSigDen : 4;

    const bool isFloat = (params.format == WavFormat::Float32);
    const uint16_t audioFormat = isFloat ? 3u : 1u;
    const uint16_t numChannels = 2u;
    const uint16_t bitsPerSample = isFloat ? 32u : 24u;
    const uint16_t blockAlign = static_cast<uint16_t>(numChannels * (bitsPerSample / 8u));
    const uint32_t sampleRateU32 = static_cast<uint32_t>(std::llround(safeSr));
    const uint32_t byteRate = sampleRateU32 * blockAlign;

    const uint64_t dataBytes64 = static_cast<uint64_t>(params.exportNumFrames) * blockAlign;
    const uint32_t factChunkTotal = isFloat ? (8u + 4u) : 0u;
    const uint32_t bextChunkTotal = params.writeBextChunk ? (8u + 602u) : 0u;
    const uint32_t acidChunkTotal = params.writeAcidChunk ? (8u + 24u) : 0u;
    const uint32_t cueChunkTotal = params.writeDownbeatCue ? (8u + 28u) : 0u;
    const bool hasLoop = (params.loopLengthFrames > 0);
    const uint32_t smplDataSize = 36u + (hasLoop ? 24u : 0u);
    const uint32_t smplChunkTotal = 8u + smplDataSize;
    const uint32_t fmtChunkTotal = 8u + 16u;
    const uint64_t dataPad = dataBytes64 & 1u;
    const uint64_t riffSize64 = 4u + fmtChunkTotal + factChunkTotal + bextChunkTotal +
                                acidChunkTotal + cueChunkTotal + smplChunkTotal +
                                8u + dataBytes64 + dataPad;

    if (riffSize64 > std::numeric_limits<uint32_t>::max()) {
        setError(errorOut, "WAV file exceeds 4 GiB RIFF limit");
        return false;
    }

    const std::filesystem::path fsPath(params.filePath);
    if (fsPath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(fsPath.parent_path(), ec);
        if (ec) {
            setError(errorOut, "Failed to create WAV parent directory: " + ec.message());
            return false;
        }
    }

    std::ofstream os(fsPath, std::ios::binary | std::ios::trunc);
    if (!os.is_open()) {
        setError(errorOut, "Failed to open WAV file for writing: " + params.filePath);
        return false;
    }

    // 1. RIFF header
    os.write("RIFF", 4);
    writeU32LE(os, static_cast<uint32_t>(riffSize64));
    os.write("WAVE", 4);

    // 2. fmt chunk (16 bytes)
    os.write("fmt ", 4);
    writeU32LE(os, 16u);
    writeU16LE(os, audioFormat);
    writeU16LE(os, numChannels);
    writeU32LE(os, sampleRateU32);
    writeU32LE(os, byteRate);
    writeU16LE(os, blockAlign);
    writeU16LE(os, bitsPerSample);

    // 3. fact chunk (required for IEEE float)
    if (isFloat) {
        os.write("fact", 4);
        writeU32LE(os, 4u);
        writeU32LE(os, static_cast<uint32_t>(params.exportNumFrames));
    }

    // 3b. BWF bext chunk (602 bytes, EBU Tech 3285 v1) — optional timeline TimeReference.
    if (params.writeBextChunk) {
        std::array<unsigned char, 602> bext{};
        constexpr const char kDesc[] = "RetroCap loop";
        constexpr const char kOrig[] = "RetroCap";
        constexpr const char kDate[] = "2026-01-01";
        constexpr const char kTime[] = "00:00:00";
        std::memcpy(bext.data() + 0, kDesc, sizeof(kDesc) - 1);
        std::memcpy(bext.data() + 256, kOrig, sizeof(kOrig) - 1);
        std::memcpy(bext.data() + 288, kOrig, sizeof(kOrig) - 1);
        std::memcpy(bext.data() + 320, kDate, sizeof(kDate) - 1);
        std::memcpy(bext.data() + 330, kTime, sizeof(kTime) - 1);

        const uint32_t timeRefLo = static_cast<uint32_t>(params.bextTimeReference & 0xFFFFFFFFu);
        const uint32_t timeRefHi = static_cast<uint32_t>((params.bextTimeReference >> 32) & 0xFFFFFFFFu);
        bext[338] = static_cast<unsigned char>(timeRefLo & 0xFFu);
        bext[339] = static_cast<unsigned char>((timeRefLo >> 8) & 0xFFu);
        bext[340] = static_cast<unsigned char>((timeRefLo >> 16) & 0xFFu);
        bext[341] = static_cast<unsigned char>((timeRefLo >> 24) & 0xFFu);
        bext[342] = static_cast<unsigned char>(timeRefHi & 0xFFu);
        bext[343] = static_cast<unsigned char>((timeRefHi >> 8) & 0xFFu);
        bext[344] = static_cast<unsigned char>((timeRefHi >> 16) & 0xFFu);
        bext[345] = static_cast<unsigned char>((timeRefHi >> 24) & 0xFFu);
        bext[346] = 1u; // BWF Version 1 (uint16 LE)
        bext[347] = 0u;

        os.write("bext", 4);
        writeU32LE(os, static_cast<uint32_t>(bext.size()));
        os.write(reinterpret_cast<const char*>(bext.data()), static_cast<std::streamsize>(bext.size()));
    }

    // 4. acid chunk (24 bytes) — optional so sub-beat stutter loops aren't forced to >= 1 beat.
    if (params.writeAcidChunk) {
        const double totalBeats = samplesToBeats(static_cast<double>(params.exportNumFrames), safeBpm, safeSr);
        const uint32_t numBeats = std::max<uint32_t>(1u, static_cast<uint32_t>(std::llround(totalBeats)));
        os.write("acid", 4);
        writeU32LE(os, 24u);
        writeU32LE(os, 0x00000004u); // looping + stretch enabled
        writeU16LE(os, 60u);        // root note (C3/C4)
        writeU16LE(os, 0x8000u);    // unknown1
        writeF32LE(os, 0.0f);       // unknown2
        writeU32LE(os, numBeats);
        writeU16LE(os, static_cast<uint16_t>(safeDen));
        writeU16LE(os, static_cast<uint16_t>(safeNum));
        writeF32LE(os, static_cast<float>(safeBpm));
    }

    // 4b. cue chunk (28 bytes) — optional downbeat marker at sample offset 0.
    if (params.writeDownbeatCue) {
        os.write("cue ", 4);
        writeU32LE(os, 28u);
        writeU32LE(os, 1u);   // dwCuePoints
        writeU32LE(os, 1u);   // dwIdentifier
        writeU32LE(os, 0u);   // dwPosition
        os.write("data", 4);  // fccChunk
        writeU32LE(os, 0u);   // dwChunkStart
        writeU32LE(os, 0u);   // dwBlockStart
        writeU32LE(os, 0u);   // dwSampleOffset
    }

    // 5. smpl chunk (36 + optional 24 byte loop entry)
    const uint32_t samplePeriodNs = static_cast<uint32_t>(std::max<int64_t>(1, std::llround(1e9 / safeSr)));
    os.write("smpl", 4);
    writeU32LE(os, smplDataSize);
    writeU32LE(os, 0u);             // manufacturer
    writeU32LE(os, 0u);             // product
    writeU32LE(os, samplePeriodNs); // samplePeriod (ns)
    writeU32LE(os, 60u);            // midiUnityNote
    writeU32LE(os, 0u);             // midiPitchFraction
    writeU32LE(os, 0u);             // smpteFormat
    writeU32LE(os, 0u);             // smpteOffset
    writeU32LE(os, hasLoop ? 1u : 0u);
    writeU32LE(os, 0u);             // samplerData

    if (hasLoop) {
        const int64_t maxIdx = params.exportNumFrames - 1;
        const int64_t loopStart = std::clamp<int64_t>(params.loopStartOffsetFrames, 0, maxIdx);
        const int64_t loopEnd = std::clamp<int64_t>(params.loopStartOffsetFrames + params.loopLengthFrames - 1,
                                                    loopStart, maxIdx);
        writeU32LE(os, 0u); // cuePointId
        writeU32LE(os, 0u); // type (forward loop)
        writeU32LE(os, static_cast<uint32_t>(loopStart));
        writeU32LE(os, static_cast<uint32_t>(loopEnd));
        writeU32LE(os, 0u); // fraction
        writeU32LE(os, 0u); // playCount (infinite)
    }

    // 6. data chunk (streamed in 4096-frame chunks)
    os.write("data", 4);
    writeU32LE(os, static_cast<uint32_t>(dataBytes64));

    constexpr int64_t kChunkFrames = 4096;
    std::array<unsigned char, static_cast<size_t>(kChunkFrames * 8)> chunkBuf{};
    int64_t written = 0;
    while (written < params.exportNumFrames) {
        const int64_t batch = std::min(kChunkFrames, params.exportNumFrames - written);
        size_t bytePos = 0;
        for (int64_t i = 0; i < batch; ++i) {
            float l = 0.0f;
            float r = 0.0f;
            readSample(written + i, l, r);
            if (isFloat) {
                packF32LE(chunkBuf.data() + bytePos, l);
                bytePos += 4;
                packF32LE(chunkBuf.data() + bytePos, r);
                bytePos += 4;
            } else {
                packPcm24LE(chunkBuf.data() + bytePos, l);
                bytePos += 3;
                packPcm24LE(chunkBuf.data() + bytePos, r);
                bytePos += 3;
            }
        }
        os.write(reinterpret_cast<const char*>(chunkBuf.data()), static_cast<std::streamsize>(bytePos));
        written += batch;
    }

    if (dataPad != 0) {
        const char zero = 0;
        os.write(&zero, 1);
    }

    os.flush();
    if (!os.good()) {
        setError(errorOut, "I/O error while writing WAV file: " + params.filePath);
        return false;
    }
    return true;
}

} // namespace

bool writeWavFromRing(const WavWriteParams& params,
                      const AudioRingBuffer& ring,
                      std::string* errorOut) {
    const int64_t xfadeLen = (params.seamCrossfadeFrames > 0 &&
                              params.loopStartOffsetFrames == 0 &&
                              params.loopLengthFrames == params.exportNumFrames &&
                              params.exportNumFrames > 1)
        ? std::min(params.seamCrossfadeFrames, params.exportNumFrames / 2)
        : 0;
    const int64_t rot = (params.rotationOffsetFrames > 0 && params.exportNumFrames > 0)
        ? wrapIndex(params.rotationOffsetFrames, params.exportNumFrames)
        : 0;
    constexpr double kHalfPi = 1.57079632679489661923;
    return writeWavImpl(params, [&](int64_t relFrame, float& l, float& r) {
        const int64_t origRel = (rot > 0) ? wrapIndex(relFrame + rot, params.exportNumFrames) : relFrame;
        ring.readSample(params.exportStartFrame + origRel, l, r);
        if (xfadeLen > 0 && origRel < xfadeLen) {
            const int64_t postRollFrame = params.exportStartFrame + params.exportNumFrames + origRel;
            if (ring.hasFrame(postRollFrame)) {
                float prL = 0.0f;
                float prR = 0.0f;
                ring.readSample(postRollFrame, prL, prR);
                const double t = static_cast<double>(origRel) / static_cast<double>(xfadeLen);
                const float gIn = static_cast<float>(std::sin(t * kHalfPi));
                const float gOut = static_cast<float>(std::cos(t * kHalfPi));
                l = l * gIn + prL * gOut;
                r = r * gIn + prR * gOut;
            }
        }
    }, errorOut);
}

bool writeWavFromBuffers(const WavWriteParams& params,
                         const float* left,
                         const float* right,
                         std::string* errorOut) {
    return writeWavImpl(params, [&](int64_t relFrame, float& l, float& r) {
        l = left ? left[relFrame] : 0.0f;
        r = right ? right[relFrame] : l;
    }, errorOut);
}

} // namespace retrocap
