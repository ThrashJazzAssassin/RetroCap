#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "TestHarness.h"

#include "bridge/BitwigBridgeClient.h"
#include "dsp/PreviewEngine.h"
#include "io/CaptureExporter.h"
#include "io/JsonMini.h"
#include "io/MidiFileWriter.h"
#include "io/WavWriter.h"
#include "ui/OsFileDrag.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace retrocap;

namespace {

std::vector<uint8_t> readFileBytes(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return {};
    }
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(ifs),
                                std::istreambuf_iterator<char>());
}

uint16_t readU16LE(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readU32LE(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

float readF32LE(const uint8_t* p) noexcept {
    const uint32_t u = readU32LE(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

int32_t readI24LE(const uint8_t* p) noexcept {
    int32_t v = static_cast<int32_t>(p[0]) |
                (static_cast<int32_t>(p[1]) << 8) |
                (static_cast<int32_t>(p[2]) << 16);
    if ((v & 0x00800000) != 0) {
        v |= static_cast<int32_t>(0xFF000000u);
    }
    return v;
}

uint16_t readU16BE(const uint8_t* p) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t readU32BE(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint64_t readVLQ(const uint8_t* data, size_t len, size_t& pos) noexcept {
    uint64_t value = 0;
    while (pos < len) {
        const uint8_t b = data[pos++];
        value = (value << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            break;
        }
    }
    return value;
}

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(const char* name) {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / (std::string("retrocap_test_") + name + "_" + std::to_string(tick));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Minimal in-process mock Bitwig bridge server on 127.0.0.1:0.
class MockBitwigServer {
public:
#if defined(_WIN32)
    using Sock = SOCKET;
    static constexpr Sock kBadSock = INVALID_SOCKET;
    static void closeSock(Sock s) { if (s != INVALID_SOCKET) closesocket(s); }
#else
    using Sock = int;
    static constexpr Sock kBadSock = -1;
    static void closeSock(Sock s) { if (s >= 0) close(s); }
#endif

    explicit MockBitwigServer(std::string token) : token_(std::move(token)) {}
    ~MockBitwigServer() { stop(); }

    bool start() {
#if defined(_WIN32)
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        listenSock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSock_ == kBadSock) {
            return false;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = 0;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listenSock_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
            listen(listenSock_, 8) != 0) {
            closeSock(listenSock_);
            listenSock_ = kBadSock;
            return false;
        }
        sockaddr_in bound{};
#if defined(_WIN32)
        int len = sizeof(bound);
#else
        socklen_t len = sizeof(bound);
#endif
        getsockname(listenSock_, reinterpret_cast<sockaddr*>(&bound), &len);
        port_ = ntohs(bound.sin_port);
        running_.store(true, std::memory_order_release);
        thread_ = std::thread(&MockBitwigServer::loop, this);
        return true;
    }

    void stop() {
        if (running_.exchange(false, std::memory_order_acq_rel)) {
            if (thread_.joinable()) {
                thread_.join();
            }
        }
        if (listenSock_ != kBadSock) {
            closeSock(listenSock_);
            listenSock_ = kBadSock;
        }
    }

    uint16_t port() const noexcept { return port_; }
    std::atomic<int> registerCount{ 0 };
    std::atomic<int> pushClipCount{ 0 };
    std::atomic<int> callbackPortSeen{ 0 };
    std::string lastPushBody;

private:
    void handleClient(Sock cs) {
        std::string raw;
        char buf[1024];
        size_t hdrEnd = std::string::npos;
        while (raw.size() < 65536) {
#if defined(_WIN32)
            const int n = recv(cs, buf, static_cast<int>(sizeof(buf)), 0);
#else
            const ssize_t n = recv(cs, buf, sizeof(buf), 0);
#endif
            if (n <= 0) break;
            raw.append(buf, static_cast<size_t>(n));
            hdrEnd = raw.find("\r\n\r\n");
            if (hdrEnd != std::string::npos) break;
        }
        if (hdrEnd == std::string::npos) {
            closeSock(cs);
            return;
        }
        std::string hdrs = raw.substr(0, hdrEnd);
        std::string body = raw.substr(hdrEnd + 4);
        size_t contentLen = 0;
        const size_t clPos = hdrs.find("Content-Length:");
        if (clPos != std::string::npos) {
            contentLen = static_cast<size_t>(std::strtoul(hdrs.c_str() + clPos + 15, nullptr, 10));
        }
        while (body.size() < contentLen) {
#if defined(_WIN32)
            const int n = recv(cs, buf, static_cast<int>(sizeof(buf)), 0);
#else
            const ssize_t n = recv(cs, buf, sizeof(buf), 0);
#endif
            if (n <= 0) break;
            body.append(buf, static_cast<size_t>(n));
        }

        std::string respBody = "{\"ok\":true}";
        if (hdrs.find("POST /v1/register ") == 0) {
            int cbPort = 0;
            if (jsonExtractInt(body, "callbackPort", cbPort)) {
                callbackPortSeen.store(cbPort, std::memory_order_release);
            }
            registerCount.fetch_add(1, std::memory_order_release);
        } else if (hdrs.find("POST /v1/push-clip ") == 0) {
            lastPushBody = body;
            pushClipCount.fetch_add(1, std::memory_order_release);
            respBody = "{\"ok\":true,\"launchBeat\":32.0,\"releaseNow\":false}";
        }

        char respHdr[256];
        const int n = std::snprintf(respHdr, sizeof(respHdr),
                                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                    respBody.size());
#if defined(_WIN32)
        send(cs, respHdr, n, 0);
        send(cs, respBody.data(), static_cast<int>(respBody.size()), 0);
#else
        send(cs, respHdr, static_cast<size_t>(n), MSG_NOSIGNAL);
        send(cs, respBody.data(), respBody.size(), MSG_NOSIGNAL);
#endif
        closeSock(cs);
    }

    void loop() {
        while (running_.load(std::memory_order_acquire)) {
#if defined(_WIN32)
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(listenSock_, &rs);
            timeval tv{ 0, 50000 };
            if (select(0, &rs, nullptr, nullptr, &tv) > 0 && FD_ISSET(listenSock_, &rs)) {
                Sock cs = accept(listenSock_, nullptr, nullptr);
                if (cs != kBadSock) handleClient(cs);
            }
#else
            pollfd pfd{ listenSock_, POLLIN, 0 };
            if (poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN) != 0) {
                Sock cs = accept(listenSock_, nullptr, nullptr);
                if (cs >= 0) handleClient(cs);
            }
#endif
        }
    }

    std::string token_;
    Sock listenSock_ = kBadSock;
    uint16_t port_ = 0;
    std::atomic<bool> running_{ false };
    std::thread thread_;
};

} // namespace

RC_TEST(WavWriter24BitAndFloat32RoundTripWithAcidAndSmpl) {
    TempDirGuard tmp("wav");
    constexpr int64_t kFrames = 4800; // 0.1 s @ 48 kHz
    std::vector<float> inL(static_cast<size_t>(kFrames));
    std::vector<float> inR(static_cast<size_t>(kFrames));
    for (int64_t i = 0; i < kFrames; ++i) {
        inL[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * static_cast<double>(i) / 48000.0));
        inR[static_cast<size_t>(i)] = static_cast<float>(-0.25 * std::cos(2.0 * 3.14159265358979323846 * 220.0 * static_cast<double>(i) / 48000.0));
    }

    auto verifyFormat = [&](WavFormat fmt, const char* fileName) {
        WavWriteParams wp{};
        wp.filePath = (tmp.path / fileName).string();
        wp.sampleRate = 48000.0;
        wp.bpm = 128.0;
        wp.timeSigNum = 7;
        wp.timeSigDen = 8;
        wp.format = fmt;
        wp.exportStartFrame = 0;
        wp.exportNumFrames = kFrames;
        wp.loopStartOffsetFrames = 1200;
        wp.loopLengthFrames = 2400;

        std::string err;
        RC_CHECK(writeWavFromBuffers(wp, inL.data(), inR.data(), &err));

        const std::vector<uint8_t> bytes = readFileBytes(wp.filePath);
        RC_CHECK(bytes.size() > 44);
        RC_CHECK(std::memcmp(bytes.data(), "RIFF", 4) == 0);
        RC_CHECK(readU32LE(bytes.data() + 4) + 8u == bytes.size());
        RC_CHECK(std::memcmp(bytes.data() + 8, "WAVE", 4) == 0);

        bool sawFmt = false, sawFact = false, sawAcid = false, sawSmpl = false, sawData = false;
        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            const uint8_t* id = bytes.data() + pos;
            const uint32_t size = readU32LE(bytes.data() + pos + 4);
            const uint8_t* payload = bytes.data() + pos + 8;
            RC_CHECK(pos + 8 + size <= bytes.size());

            if (std::memcmp(id, "fmt ", 4) == 0) {
                sawFmt = true;
                const uint16_t audioFmt = readU16LE(payload);
                const uint16_t ch = readU16LE(payload + 2);
                const uint32_t sr = readU32LE(payload + 4);
                const uint16_t bps = readU16LE(payload + 14);
                RC_CHECK(ch == 2);
                RC_CHECK(sr == 48000);
                if (fmt == WavFormat::Float32) {
                    RC_CHECK(audioFmt == 3 && bps == 32);
                } else {
                    RC_CHECK(audioFmt == 1 && bps == 24);
                }
            } else if (std::memcmp(id, "fact", 4) == 0) {
                sawFact = true;
                RC_CHECK(readU32LE(payload) == static_cast<uint32_t>(kFrames));
            } else if (std::memcmp(id, "acid", 4) == 0) {
                sawAcid = true;
                RC_CHECK(size == 24);
                RC_CHECK(readU32LE(payload) == 0x00000004u);
                RC_CHECK(readU16LE(payload + 16) == 8);
                RC_CHECK(readU16LE(payload + 18) == 7);
                RC_EXPECT_NEAR(readF32LE(payload + 20), 128.0, 1e-3);
            } else if (std::memcmp(id, "smpl", 4) == 0) {
                sawSmpl = true;
                RC_CHECK(size == 60);
                RC_CHECK(readU32LE(payload + 28) == 1); // numSampleLoops
                RC_CHECK(readU32LE(payload + 36 + 8) == 1200);
                RC_CHECK(readU32LE(payload + 36 + 12) == 3599);
            } else if (std::memcmp(id, "data", 4) == 0) {
                sawData = true;
                if (fmt == WavFormat::Float32) {
                    RC_CHECK(size == static_cast<uint32_t>(kFrames * 8));
                    for (int64_t i = 0; i < kFrames; i += 257) {
                        const float l = readF32LE(payload + i * 8);
                        const float r = readF32LE(payload + i * 8 + 4);
                        RC_EXPECT_NEAR(l, inL[static_cast<size_t>(i)], 1e-7);
                        RC_EXPECT_NEAR(r, inR[static_cast<size_t>(i)], 1e-7);
                    }
                } else {
                    RC_CHECK(size == static_cast<uint32_t>(kFrames * 6));
                    for (int64_t i = 0; i < kFrames; i += 257) {
                        const float l = static_cast<float>(readI24LE(payload + i * 6)) / 8388607.0f;
                        const float r = static_cast<float>(readI24LE(payload + i * 6 + 3)) / 8388607.0f;
                        RC_EXPECT_NEAR(l, inL[static_cast<size_t>(i)], 1e-5);
                        RC_EXPECT_NEAR(r, inR[static_cast<size_t>(i)], 1e-5);
                    }
                }
            }
            pos += 8 + size + (size & 1u);
        }

        RC_CHECK(sawFmt && sawAcid && sawSmpl && sawData);
        if (fmt == WavFormat::Float32) {
            RC_CHECK(sawFact);
        }
    };

    verifyFormat(WavFormat::Float32, "test_f32.wav");
    verifyFormat(WavFormat::Pcm24, "test_pcm24.wav");
}

RC_TEST(MidiFileWriter960PpqnRoundTripAndNoteClosing) {
    TempDirGuard tmp("mid");
    constexpr double kSr = 48000.0;
    constexpr double kBpm = 120.0; // 1 beat = 0.5 s = 24000 frames

    std::vector<MidiEvent> events;
    // Orphan NoteOff (must be skipped).
    events.push_back({ 0, 0.0, 0x80, 55, 0 });
    // NoteOn C4 at beat 0.5 (12000 frames = 480 ticks), NoteOff at beat 1.0 (24000 frames = 960 ticks).
    events.push_back({ 12000, 0.5, 0x90, 60, 100 });
    events.push_back({ 24000, 1.0, 0x80, 60, 0 });
    // Held NoteOn E4 at beat 1.5 (36000 frames = 1440 ticks) without NoteOff (must auto-close at exportEndTick = 1920).
    events.push_back({ 36000, 1.5, 0x90, 64, 90 });

    MidiWriteParams mp{};
    mp.filePath = (tmp.path / "test.mid").string();
    mp.sampleRate = kSr;
    mp.bpm = kBpm;
    mp.timeSigNum = 3;
    mp.timeSigDen = 4;
    mp.exportStartFrame = 0;
    mp.exportNumFrames = 48000; // 2 beats = 1920 ticks
    mp.ppqn = 960;

    std::string err;
    RC_CHECK(writeMidiFromEvents(mp, events, &err));

    const std::vector<uint8_t> bytes = readFileBytes(mp.filePath);
    RC_CHECK(bytes.size() > 22);
    RC_CHECK(std::memcmp(bytes.data(), "MThd", 4) == 0);
    RC_CHECK(readU32BE(bytes.data() + 4) == 6);
    RC_CHECK(readU16BE(bytes.data() + 8) == 0);   // Format 0
    RC_CHECK(readU16BE(bytes.data() + 10) == 1);  // 1 track
    RC_CHECK(readU16BE(bytes.data() + 12) == 960);

    RC_CHECK(std::memcmp(bytes.data() + 14, "MTrk", 4) == 0);
    const uint32_t trkLen = readU32BE(bytes.data() + 18);
    RC_CHECK(22u + trkLen == bytes.size());

    size_t pos = 22;
    uint64_t absTick = 0;
    bool sawTempo = false, sawTimeSig = false, sawEot = false;
    struct ParsedNote { uint64_t tick; uint8_t status; uint8_t key; uint8_t vel; };
    std::vector<ParsedNote> noteEvents;

    while (pos < bytes.size()) {
        absTick += readVLQ(bytes.data(), bytes.size(), pos);
        RC_CHECK(pos < bytes.size());
        const uint8_t status = bytes[pos++];
        if (status == 0xFF) {
            const uint8_t metaType = bytes[pos++];
            const uint64_t metaLen = readVLQ(bytes.data(), bytes.size(), pos);
            if (metaType == 0x51 && metaLen == 3) {
                const uint32_t uspq = (static_cast<uint32_t>(bytes[pos]) << 16) |
                                      (static_cast<uint32_t>(bytes[pos + 1]) << 8) |
                                      bytes[pos + 2];
                RC_CHECK(uspq == 500000u);
                sawTempo = true;
            } else if (metaType == 0x58 && metaLen == 4) {
                RC_CHECK(bytes[pos] == 3 && bytes[pos + 1] == 2); // 3/4
                sawTimeSig = true;
            } else if (metaType == 0x2F) {
                sawEot = true;
            }
            pos += static_cast<size_t>(metaLen);
        } else {
            const uint8_t d1 = bytes[pos++];
            const uint8_t d2 = ((status & 0xF0u) == 0xC0u || (status & 0xF0u) == 0xD0u) ? 0u : bytes[pos++];
            noteEvents.push_back({ absTick, status, d1, d2 });
        }
    }

    RC_CHECK(sawTempo && sawTimeSig && sawEot);
    RC_CHECK(noteEvents.size() == 4); // orphan NoteOff skipped, held E4 auto-closed
    if (noteEvents.size() == 4) {
        RC_CHECK(noteEvents[0].tick == 480 && noteEvents[0].status == 0x90 && noteEvents[0].key == 60);
        RC_CHECK(noteEvents[1].tick == 960 && noteEvents[1].status == 0x80 && noteEvents[1].key == 60);
        RC_CHECK(noteEvents[2].tick == 1440 && noteEvents[2].status == 0x90 && noteEvents[2].key == 64);
        RC_CHECK(noteEvents[3].tick == 1920 && noteEvents[3].status == 0x80 && noteEvents[3].key == 64);
    }
}

RC_TEST(CaptureExporterMarginsAndInternalBarPlayStart) {
    TempDirGuard tmp("exp");
    constexpr double kSr = 1000.0;
    constexpr double kBpm = 120.0; // 1 beat = 500 samples, 1 bar = 2000 samples

    PreviewEngine eng;
    eng.prepare(kSr, 40.0);

    // Non-zero host beat offset: host starts at beat 100.0 while plugin continuousBeats starts at 0.0.
    // Feed 11 bars (22000 samples = 44 beats) so host beat at trigger is 144.0 + 2.0 (bar 37.3 = beat 146.0).
    constexpr int kTotalSamples = 23000; // 46 beats -> hostBeat = 146.0
    std::vector<float> inL(500, 0.25f), inR(500, -0.25f), outL(500), outR(500);
    TransportInfo info{ kSr, kBpm, 4, 4, true, true, 100.0 };

    for (int pos = 0; pos < kTotalSamples; pos += 500) {
        info.songPosBeats = 100.0 + samplesToBeats(static_cast<double>(pos), kBpm, kSr);
        MidiEvent inEv{};
        int numIn = 0;
        if (pos == 20000) {
            inEv = { pos, samplesToBeats(static_cast<double>(pos), kBpm, kSr), 0x90, 60, 110 };
            numIn = 1;
        } else if (pos == 21000) {
            inEv = { pos, samplesToBeats(static_cast<double>(pos), kBpm, kSr), 0x80, 60, 0 };
            numIn = 1;
        }
        int numOut = 0;
        eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 500,
                         numIn ? &inEv : nullptr, numIn, nullptr, 0, numOut);
    }

    // Trigger 2-bar loop at hostBeat 146.0 -> loop is [138.0 .. 146.0).
    // First internal bar downbeat is 140.0 -> playStartOffsetBeats = 2.0!
    eng.selectStep(kStep2Bars);
    info.songPosBeats = 146.0;
    int numOut = 0;
    eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 500,
                     nullptr, 0, nullptr, 0, numOut);

    const CaptureExportBounds bounds = eng.currentCaptureBounds();
    RC_CHECK(bounds.valid);
    RC_EXPECT_NEAR(bounds.hostLoopStartBeat, 138.0, 1e-6);
    RC_EXPECT_NEAR(bounds.playStartOffsetBeats, 2.0, 1e-6);
    RC_EXPECT_NEAR(bounds.loopLengthBeats, 8.0, 1e-6);

    const AudioRingBuffer& ar = eng.pinAudioForExport();
    const MidiRingBuffer& mr = eng.pinMidiForExport();

    auto runMode = [&](ExportMarginMode mode, uint64_t id) {
        ExportJob job{};
        job.audioRing = &ar;
        job.midiRing = &mr;
        job.bounds = bounds;
        job.sampleRate = kSr;
        job.bpm = kBpm;
        job.timeSigNum = 4;
        job.timeSigDen = 4;
        job.barBeats = 4.0;
        job.exportAudio = true;
        job.exportMidi = true;
        job.marginMode = mode;
        job.wavFormat = WavFormat::Float32;
        job.hostPlaying = true;
        job.hostBeat = 146.0;
        job.commitId = id;
        return CaptureExporter::runJobSync(job, tmp.path.string());
    };

    const ExportResult full = runMode(ExportMarginMode::Full, 1);
    const ExportResult margin4 = runMode(ExportMarginMode::Margin4Bars, 2);
    const ExportResult loopOnly = runMode(ExportMarginMode::LoopOnly, 3);

    eng.unpinExport();

    RC_CHECK(full.success && full.hasAudio && full.hasMidi);
    RC_CHECK(margin4.success && margin4.hasAudio && margin4.hasMidi);
    RC_CHECK(loopOnly.success && loopOnly.hasAudio && loopOnly.hasMidi);

    RC_CHECK(std::filesystem::exists(full.audioPath));
    RC_CHECK(std::filesystem::exists(full.midiPath));
    RC_EXPECT_NEAR(full.playStartBeats, full.loopStartBeats + 2.0, 1e-6);
    RC_EXPECT_NEAR(margin4.playStartBeats, margin4.loopStartBeats + 2.0, 1e-6);
    RC_EXPECT_NEAR(loopOnly.loopStartBeats, 0.0, 1e-6);
    RC_EXPECT_NEAR(loopOnly.playStartBeats, 2.0, 1e-6);

    const auto fullSz = std::filesystem::file_size(full.audioPath);
    const auto marginSz = std::filesystem::file_size(margin4.audioPath);
    const auto loopSz = std::filesystem::file_size(loopOnly.audioPath);
    RC_CHECK(fullSz >= marginSz && marginSz > loopSz);
}

RC_TEST(CaptureExporterExactIntegerBeatsForAcidChunk) {
    TempDirGuard tmp("acid_int_beats");
    constexpr double kSr = 48000.0;
    constexpr double kBpm = 110.0;
    // Feed 10.49 beats (non-integer) at 110 BPM, 48 kHz.
    const int totalSamples = static_cast<int>(std::llround(beatsToSamples(10.49, kBpm, kSr)));
    constexpr int kBlock = 512;

    PreviewEngine eng;
    eng.prepare(kSr, 30.0);

    std::vector<float> inL(kBlock, 0.1f), inR(kBlock, -0.1f), outL(kBlock), outR(kBlock);
    TransportInfo info{ kSr, kBpm, 4, 4, true, true, 0.0 };

    for (int pos = 0; pos < totalSamples; pos += kBlock) {
        const int n = std::min(kBlock, totalSamples - pos);
        info.songPosBeats = samplesToBeats(static_cast<double>(pos), kBpm, kSr);
        int numOut = 0;
        eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), n,
                         nullptr, 0, nullptr, 0, numOut);
    }

    eng.selectStep(kStep1Bar);
    info.songPosBeats = samplesToBeats(static_cast<double>(totalSamples), kBpm, kSr);
    int numOut = 0;
    eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), kBlock,
                     nullptr, 0, nullptr, 0, numOut);

    const CaptureExportBounds bounds = eng.currentCaptureBounds();
    RC_CHECK(bounds.valid);

    const AudioRingBuffer& ar = eng.pinAudioForExport();
    const MidiRingBuffer& mr = eng.pinMidiForExport();

    ExportJob job{};
    job.audioRing = &ar;
    job.midiRing = &mr;
    job.bounds = bounds;
    job.sampleRate = kSr;
    job.bpm = kBpm;
    job.timeSigNum = 4;
    job.timeSigDen = 4;
    job.barBeats = 4.0;
    job.exportAudio = true;
    job.exportMidi = false;
    job.marginMode = ExportMarginMode::Full;
    job.wavFormat = WavFormat::Float32;
    job.hostPlaying = true;
    job.hostBeat = info.songPosBeats;
    job.commitId = 1;

    const ExportResult res = CaptureExporter::runJobSync(job, tmp.path.string());
    eng.unpinExport();
    RC_CHECK(res.success && res.hasAudio);

    const std::vector<uint8_t> bytes = readFileBytes(res.audioPath);
    RC_CHECK(bytes.size() > 44);

    bool sawAcid = false, sawData = false;
    uint32_t acidNumBeats = 0;
    float acidBpm = 0.0f;
    uint32_t dataBytes = 0;
    uint16_t blockAlign = 8;

    size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const uint8_t* id = bytes.data() + pos;
        const uint32_t size = readU32LE(bytes.data() + pos + 4);
        const uint8_t* payload = bytes.data() + pos + 8;
        if (pos + 8 + size > bytes.size()) {
            break;
        }
        if (std::memcmp(id, "fmt ", 4) == 0 && size >= 16) {
            blockAlign = readU16LE(payload + 12);
        } else if (std::memcmp(id, "acid", 4) == 0 && size == 24) {
            sawAcid = true;
            acidNumBeats = readU32LE(payload + 12);
            acidBpm = readF32LE(payload + 20);
        } else if (std::memcmp(id, "data", 4) == 0) {
            sawData = true;
            dataBytes = size;
        }
        pos += 8 + size + (size & 1u);
    }

    RC_CHECK(sawAcid && sawData);
    RC_CHECK(acidNumBeats >= 1u);
    RC_EXPECT_NEAR(acidBpm, kBpm, 1e-2);
    const double dataFrames = static_cast<double>(dataBytes) / static_cast<double>(blockAlign);
    const double actualBeats = samplesToBeats(dataFrames, kBpm, kSr);
    RC_EXPECT_NEAR(actualBeats, static_cast<double>(acidNumBeats), 1e-3);
    RC_CHECK(res.loopStartBeats + res.loopLengthBeats <= static_cast<double>(acidNumBeats) + 1e-3);
}

RC_TEST(BitwigBridgeLoopbackIpcFullRoundTrip) {
    TempDirGuard tmp("bridge");
    const std::string token = "secret-token-123";
    MockBitwigServer mock(token);
    RC_CHECK(mock.start());

    const std::string discoveryPath = (tmp.path / "bitwig-bridge.json").string();
    {
        std::ofstream ofs(discoveryPath);
        ofs << "{\"port\":" << mock.port() << ",\"token\":\"" << token << "\"}";
    }

    std::atomic<int> trigStep{ -1 };
    std::atomic<int> trigBeats{ -1 };
    std::atomic<int> cancelCount{ 0 };
    std::atomic<int> commitCount{ 0 };
    std::atomic<double> releaseBeat{ -1.0 };

    BridgeConfig cfg{};
    cfg.discoveryFilePath = discoveryPath;
    cfg.heartbeatIntervalMs = 250;
    cfg.discoveryIntervalMs = 100;

    BridgeCallbacks cbs{};
    cbs.onTrigger = [&](const BridgeTriggerCommand& cmd) {
        if (cmd.hasStep) trigStep.store(cmd.step, std::memory_order_release);
        if (cmd.hasBeats) trigBeats.store(cmd.beats, std::memory_order_release);
    };
    cbs.onCancel = [&]() { cancelCount.fetch_add(1, std::memory_order_release); };
    cbs.onCommit = [&](const BridgeCommitCommand&) { commitCount.fetch_add(1, std::memory_order_release); };
    cbs.onRelease = [&](const BridgeReleaseCommand& cmd) {
        if (cmd.hasAtBeat) releaseBeat.store(cmd.atBeat, std::memory_order_release);
    };
    cbs.getStatus = [&]() {
        BridgeInstanceMeta m{};
        m.instanceId = "test-inst-1";
        m.trackName = "Synth Lead";
        m.previewActive = true;
        m.activeStep = 9;
        return m;
    };

    BitwigBridgeClient client;
    RC_CHECK(client.start(cfg, std::move(cbs)));

    // Wait up to 2 s for auto-discovery & registration.
    bool linked = false;
    for (int i = 0; i < 40; ++i) {
        if (client.isLinked() && mock.registerCount.load(std::memory_order_acquire) >= 1) {
            linked = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    RC_CHECK(linked);
    RC_CHECK(mock.callbackPortSeen.load(std::memory_order_acquire) == client.localPort());

    // Wrong token must return 401.
    int status = 0;
    std::string resp;
    RC_CHECK(httpPostLoopback(client.localPort(), "/v1/cancel", "wrong-token", "{}", status, resp));
    RC_CHECK(status == 401);
    RC_CHECK(cancelCount.load() == 0);

    // Valid token requests.
    RC_CHECK(httpPostLoopback(client.localPort(), "/v1/trigger", token, "{\"step\":10,\"beats\":5}", status, resp));
    RC_CHECK(status == 200);
    RC_CHECK(trigStep.load() == 10 && trigBeats.load() == 5);

    RC_CHECK(httpPostLoopback(client.localPort(), "/v1/commit", token, "{\"marginMode\":\"full\",\"bitDepth\":24}", status, resp));
    RC_CHECK(status == 200 && commitCount.load() == 1);

    RC_CHECK(httpPostLoopback(client.localPort(), "/v1/release", token, "{\"atBeat\":24.0}", status, resp));
    RC_CHECK(status == 200);
    RC_EXPECT_NEAR(releaseBeat.load(), 24.0, 1e-6);

    RC_CHECK(httpPostLoopback(client.localPort(), "/v1/cancel", token, "{}", status, resp));
    RC_CHECK(status == 200 && cancelCount.load() == 1);

    // pushClip round-trip + launchBeat response parsing.
    ExportResult er{};
    er.success = true;
    er.commitId = 42;
    er.hasAudio = true;
    er.audioPath = "C:\\Temp\\loop.wav";
    er.bpm = 124.0;
    er.timeSigNum = 4;
    er.timeSigDen = 4;
    er.loopStartBeats = 4.0;
    er.loopLengthBeats = 8.0;
    er.playStartBeats = 6.0;
    er.playStartOffsetBeats = 2.0;

    BridgeInstanceMeta meta{};
    meta.instanceId = "test-inst-1";
    meta.trackName = "Synth Lead";

    const BridgePushClipResponse pushResp = client.pushClip(er, meta);
    RC_CHECK(pushResp.ok);
    RC_CHECK(pushResp.hasLaunchBeat);
    RC_EXPECT_NEAR(pushResp.launchBeat, 32.0, 1e-6);
    RC_CHECK(!pushResp.releaseNow);
    RC_CHECK(mock.pushClipCount.load() == 1);

    client.stop();
    mock.stop();
}

RC_TEST(LoopOnlyDragExportExactLengthAndBakedSeamCrossfade) {
    TempDirGuard tmp("drag_loop_only");
    constexpr double kSr = 1000.0;
    constexpr double kBpm = 120.0; // 1 beat = 500 frames, 1 bar = 2000 frames

    // Write a 3-bar ring: loop = frames [2000..2250) (0.5 beat stutter, value 0.0),
    // post-roll = frames [2250..2500) (value 1.0).
    AudioRingBuffer ar;
    ar.allocate(kSr, 10.0);
    for (int64_t f = 0; f < 4000; ++f) {
        const float v = (f >= 2250 && f < 2500) ? 1.0f : 0.0f;
        ar.writeSample(f, v, v);
    }
    MidiRingBuffer mr;
    mr.allocate(256);

    // 1. Sub-beat stutter loop (0.5 beat = 250 frames): exact frame count, no acid chunk, baked crossfade.
    {
        CaptureExportBounds bounds{};
        bounds.valid = true;
        bounds.loopStartFrame = 2000;
        bounds.loopLengthFrames = 250;
        bounds.loopStartBeats = 4.0;
        bounds.loopLengthBeats = 0.5;
        bounds.step = 5; // "1/2" beat step (0.5 beat with beatsMultiplier = 4)

        ExportJob job{};
        job.audioRing = &ar;
        job.midiRing = &mr;
        job.bounds = bounds;
        job.sampleRate = kSr;
        job.bpm = kBpm;
        job.timeSigNum = 4;
        job.timeSigDen = 4;
        job.barBeats = 4.0;
        job.exportAudio = true;
        job.exportMidi = false;
        job.marginMode = ExportMarginMode::LoopOnly;
        job.wavFormat = WavFormat::Float32;
        job.purpose = ExportPurpose::DragDrop;
        job.crossfadeMs = 20.0; // 20 samples @ 1 kHz
        job.beatsMultiplier = 4;
        job.commitId = 7;

        const ExportResult res = CaptureExporter::runJobSync(job, tmp.path.string());
        RC_CHECK(res.success && res.hasAudio);
        RC_CHECK(res.purpose == ExportPurpose::DragDrop);
        const std::string fname = std::filesystem::path(res.audioPath).filename().string();
        RC_CHECK(fname.find("RetroCap_") == 0);
        RC_CHECK(fname.find("120bpm") != std::string::npos);

        const std::vector<uint8_t> bytes = readFileBytes(res.audioPath);
        bool sawAcid = false, sawData = false;
        uint32_t dataBytes = 0;
        const uint8_t* dataPayload = nullptr;
        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            const uint8_t* id = bytes.data() + pos;
            const uint32_t size = readU32LE(bytes.data() + pos + 4);
            const uint8_t* payload = bytes.data() + pos + 8;
            if (std::memcmp(id, "acid", 4) == 0) sawAcid = true;
            if (std::memcmp(id, "data", 4) == 0) {
                sawData = true;
                dataBytes = size;
                dataPayload = payload;
            }
            pos += 8 + size + (size & 1u);
        }
        RC_CHECK(!sawAcid);
        RC_CHECK(sawData);
        RC_CHECK(dataBytes == 250u * 8u); // exact 250 stereo float32 frames
        if (dataPayload && dataBytes >= 8u * 25u) {
            // Frame 0 blends loop[0]=0.0 (sin(0)=0) + postRoll[0]=1.0 (cos(0)=1) -> ~1.0.
            RC_EXPECT_NEAR(readF32LE(dataPayload), 1.0, 1e-4);
            // Frame 10 (halfway through 20-sample fade) -> cos(pi/4) ~= 0.7071.
            RC_EXPECT_NEAR(readF32LE(dataPayload + 10 * 8), 0.70710678, 1e-4);
            // Frame 25 (past crossfade) -> untouched loop sample 0.0.
            RC_EXPECT_NEAR(readF32LE(dataPayload + 25 * 8), 0.0, 1e-6);
        }
    }

    // 2. Exact 1-bar loop (4 beats = 2000 frames): acid chunk IS written.
    {
        CaptureExportBounds bounds{};
        bounds.valid = true;
        bounds.loopStartFrame = 0;
        bounds.loopLengthFrames = 2000;
        bounds.loopStartBeats = 0.0;
        bounds.loopLengthBeats = 4.0;
        bounds.step = kStep1Bar;

        ExportJob job{};
        job.audioRing = &ar;
        job.midiRing = &mr;
        job.bounds = bounds;
        job.sampleRate = kSr;
        job.bpm = kBpm;
        job.timeSigNum = 4;
        job.timeSigDen = 4;
        job.barBeats = 4.0;
        job.exportAudio = true;
        job.exportMidi = false;
        job.marginMode = ExportMarginMode::LoopOnly;
        job.wavFormat = WavFormat::Float32;
        job.purpose = ExportPurpose::DragDrop;
        job.crossfadeMs = 0.0;
        job.beatsMultiplier = 4;
        job.commitId = 8;

        const ExportResult res = CaptureExporter::runJobSync(job, tmp.path.string());
        RC_CHECK(res.success && res.hasAudio);
        const std::vector<uint8_t> bytes = readFileBytes(res.audioPath);
        bool sawAcid = false, sawData = false;
        uint32_t acidBeats = 0;
        uint32_t dataBytes = 0;
        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            const uint8_t* id = bytes.data() + pos;
            const uint32_t size = readU32LE(bytes.data() + pos + 4);
            const uint8_t* payload = bytes.data() + pos + 8;
            if (std::memcmp(id, "acid", 4) == 0) {
                sawAcid = true;
                acidBeats = readU32LE(payload + 12);
            }
            if (std::memcmp(id, "data", 4) == 0) {
                sawData = true;
                dataBytes = size;
            }
            pos += 8 + size + (size & 1u);
        }
        RC_CHECK(sawAcid && acidBeats == 4u);
        RC_CHECK(sawData && dataBytes == 2000u * 8u);
    }
}

RC_TEST(IdleCaptureBoundsExportsMostRecentLoop) {
    constexpr double kSr = 1000.0;
    constexpr double kBpm = 120.0; // 1 bar = 2000 frames
    PreviewEngine eng;
    eng.prepare(kSr, 16.0);

    // Empty ring returns invalid bounds.
    RC_CHECK(!eng.idleCaptureBounds(kStep1Bar).valid);

    std::vector<float> inL(500, 0.2f), inR(500, -0.2f), outL(500), outR(500);
    TransportInfo info{ kSr, kBpm, 4, 4, true, true, 0.0 };
    for (int pos = 0; pos < 4000; pos += 500) {
        info.songPosBeats = samplesToBeats(static_cast<double>(pos), kBpm, kSr);
        int numOut = 0;
        eng.processBlock(info, inL.data(), inR.data(), outL.data(), outR.data(), 500,
                         nullptr, 0, nullptr, 0, numOut);
    }

    RC_CHECK(!eng.isActive());
    const CaptureExportBounds b = eng.idleCaptureBounds(kStep1Bar);
    RC_CHECK(b.valid);
    RC_CHECK(b.loopLengthFrames == 2000);
    RC_CHECK(b.loopStartFrame == 2000);
    RC_CHECK(b.step == kStep1Bar);
    RC_CHECK(!eng.isActive()); // must not start preview playback
}

RC_TEST(FormatFileUriListPercentEncodesPaths) {
    const std::string linuxUris = formatFileUriList({ "/home/user/My Loops/RetroCap 1B_120bpm.wav" });
    RC_CHECK(linuxUris == "file:///home/user/My%20Loops/RetroCap%201B_120bpm.wav\r\n");

    const std::string winUris = formatFileUriList({ "C:\\Users\\Alice\\My Audio\\loop #1.mid" });
    RC_CHECK(winUris == "file:///C:/Users/Alice/My%20Audio/loop%20%231.mid\r\n");
}

RC_TEST(BarAlignedDragExportRotatesAudioMidiAndWritesBextCue) {
    TempDirGuard tmp("drag_bar_aligned");
    constexpr double kSr = 1000.0;
    constexpr double kBpm = 120.0; // 1 beat = 500 frames, 1 bar = 2000 frames

    // 2-bar loop captured at hostBeat 110.0 -> [102.0 .. 110.0) (frames [1000 .. 5000)).
    // First internal bar downbeat is hostBeat 104.0 -> offset = 2.0 beats = 1000 frames (frame 2000).
    // Post-roll starts at frame 5000.
    AudioRingBuffer ar;
    ar.allocate(kSr, 16.0);
    for (int64_t f = 0; f < 6000; ++f) {
        float v = 0.0f;
        if (f >= 1000 && f < 2000) v = 0.25f;      // pre-downbeat pickup
        else if (f >= 2000 && f < 5000) v = 0.75f; // downbeat onward
        else if (f >= 5000 && f < 5200) v = -0.5f; // post-roll
        ar.writeSample(f, v, v);
    }

    MidiRingBuffer mr;
    mr.allocate(256);
    // Pre-downbeat note at relFrame 500..1000 (hostBeat 103.0..104.0) -> rotated [6240..7200] (Wait: 500 -> 3500 frames = 7.0 bt = 6720 ticks? Let's calculate!)
    // rot = 1000 frames = 2.0 beats = 1920 ticks; loopLen = 4000 frames = 8.0 beats = 7680 ticks.
    // 1) Pre-downbeat C3 (key 48): orig frame [1500..2000) -> origTick [480..960] -> rotated [6240..6720]
    mr.push({ 1500, 3.0, 0x90, 48, 100 });
    mr.push({ 2000, 4.0, 0x80, 48, 0 });
    // 2) Exact downbeat C4 (key 60): orig frame [2000..2500) -> origTick [1920..2880] -> rotated [0..960]
    mr.push({ 2000, 4.0, 0x90, 60, 110 });
    mr.push({ 2500, 5.0, 0x80, 60, 0 });
    // 3) 1-frame rounding jitter right before downbeat D4 (key 62): orig frame [1999..2500) -> origTick 1918 (diff=2 <= 4) -> snapped [0..960]
    mr.push({ 1999, 3.998, 0x90, 62, 105 });
    mr.push({ 2500, 5.0, 0x80, 62, 0 });
    // 4) Genuine anticipation crossing downbeat E4 (key 64): orig frame [1750..2250) -> origTick [1440..2400] -> rotated [7200..7680]
    mr.push({ 1750, 3.5, 0x90, 64, 95 });
    mr.push({ 2250, 4.5, 0x80, 64, 0 });

    CaptureExportBounds bounds{};
    bounds.valid = true;
    bounds.loopStartFrame = 1000;
    bounds.loopLengthFrames = 4000;
    bounds.loopStartBeats = 2.0;
    bounds.loopLengthBeats = 8.0;
    bounds.hostLoopStartBeat = 102.0;
    bounds.playStartOffsetBeats = 2.0;
    bounds.playStartBeats = 4.0;
    bounds.step = kStep2Bars;

    ExportJob job{};
    job.audioRing = &ar;
    job.midiRing = &mr;
    job.bounds = bounds;
    job.sampleRate = kSr;
    job.bpm = kBpm;
    job.timeSigNum = 4;
    job.timeSigDen = 4;
    job.barBeats = 4.0;
    job.exportAudio = true;
    job.exportMidi = true;
    job.marginMode = ExportMarginMode::LoopOnly;
    job.wavFormat = WavFormat::Float32;
    job.purpose = ExportPurpose::DragDrop;
    job.crossfadeMs = 20.0; // 20 samples @ 1 kHz
    job.beatsMultiplier = 4;
    job.rotateToDownbeat = true;
    job.hostPlaying = true;
    job.hostBeat = 110.0;
    job.commitId = 99;

    const ExportResult res = CaptureExporter::runJobSync(job, tmp.path.string());
    RC_CHECK(res.success && res.hasAudio && res.hasMidi);
    RC_EXPECT_NEAR(res.loopStartBeats, 0.0, 1e-6);
    RC_EXPECT_NEAR(res.playStartOffsetBeats, 0.0, 1e-6);
    RC_EXPECT_NEAR(res.playStartBeats, 0.0, 1e-6);

    // Verify WAV chunks & rotated audio samples.
    {
        const std::vector<uint8_t> bytes = readFileBytes(res.audioPath);
        bool sawBext = false, sawCue = false, sawAcid = false, sawData = false;
        uint64_t bextTimeRef = 0;
        uint32_t cueCount = 0, cueOffset = 999;
        uint32_t acidBeats = 0;
        uint32_t dataBytes = 0;
        const uint8_t* dataPayload = nullptr;

        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            const uint8_t* id = bytes.data() + pos;
            const uint32_t size = readU32LE(bytes.data() + pos + 4);
            const uint8_t* payload = bytes.data() + pos + 8;
            if (std::memcmp(id, "bext", 4) == 0 && size == 602) {
                sawBext = true;
                const uint32_t lo = readU32LE(payload + 338);
                const uint32_t hi = readU32LE(payload + 342);
                bextTimeRef = (static_cast<uint64_t>(hi) << 32) | lo;
            } else if (std::memcmp(id, "cue ", 4) == 0 && size == 28) {
                sawCue = true;
                cueCount = readU32LE(payload);
                cueOffset = readU32LE(payload + 24);
            } else if (std::memcmp(id, "acid", 4) == 0 && size == 24) {
                sawAcid = true;
                acidBeats = readU32LE(payload + 12);
            } else if (std::memcmp(id, "data", 4) == 0) {
                sawData = true;
                dataBytes = size;
                dataPayload = payload;
            }
            pos += 8 + size + (size & 1u);
        }

        RC_CHECK(sawBext && bextTimeRef == 52000u); // hostBeat 104.0 @ 120 BPM, 1 kHz = 52000 frames
        RC_CHECK(sawCue && cueCount == 1u && cueOffset == 0u);
        RC_CHECK(sawAcid && acidBeats == 8u);
        RC_CHECK(sawData && dataBytes == 4000u * 8u);
        if (dataPayload && dataBytes == 4000u * 8u) {
            // Frame 0 is now original frame 2000 (downbeat, 0.75).
            RC_EXPECT_NEAR(readF32LE(dataPayload + 0 * 8), 0.75, 1e-6);
            // Frame 2999 is original frame 4999 (end of capture, 0.75).
            RC_EXPECT_NEAR(readF32LE(dataPayload + 2999 * 8), 0.75, 1e-6);
            // Frame 3000 is original frame 1000 (capture start, 0.25) blended with post-roll (-0.5) at t=0 -> -0.5!
            RC_EXPECT_NEAR(readF32LE(dataPayload + 3000 * 8), -0.5, 1e-4);
            // Frame 3020 is original frame 1020 (past 20-sample fade) -> untouched 0.25.
            RC_EXPECT_NEAR(readF32LE(dataPayload + 3020 * 8), 0.25, 1e-6);
        }
    }

    // Verify rotated MIDI events.
    {
        const std::vector<uint8_t> bytes = readFileBytes(res.midiPath);
        RC_CHECK(bytes.size() > 22);
        size_t pos = 22;
        uint64_t absTick = 0;
        struct Ev { uint64_t tick; uint8_t status; uint8_t key; };
        std::vector<Ev> evs;
        while (pos < bytes.size()) {
            absTick += readVLQ(bytes.data(), bytes.size(), pos);
            const uint8_t status = bytes[pos++];
            if (status == 0xFF) {
                pos++; // metaType
                const uint64_t metaLen = readVLQ(bytes.data(), bytes.size(), pos);
                pos += static_cast<size_t>(metaLen);
            } else {
                const uint8_t d1 = bytes[pos++];
                if ((status & 0xF0u) != 0xC0u && (status & 0xF0u) != 0xD0u) pos++;
                evs.push_back({ absTick, status, d1 });
            }
        }

        int on48 = -1, off48 = -1, on60 = -1, off60 = -1, on62 = -1, off62 = -1, on64 = -1, off64 = -1;
        for (const Ev& e : evs) {
            const bool isOn = (e.status & 0xF0u) == 0x90u;
            if (e.key == 48) { if (isOn) on48 = static_cast<int>(e.tick); else off48 = static_cast<int>(e.tick); }
            if (e.key == 60) { if (isOn) on60 = static_cast<int>(e.tick); else off60 = static_cast<int>(e.tick); }
            if (e.key == 62) { if (isOn) on62 = static_cast<int>(e.tick); else off62 = static_cast<int>(e.tick); }
            if (e.key == 64) { if (isOn) on64 = static_cast<int>(e.tick); else off64 = static_cast<int>(e.tick); }
        }
        RC_CHECK(evs.size() == 8);
        RC_CHECK(on60 == 0 && off60 == 960);       // exact downbeat -> tick 0
        RC_CHECK(on62 == 0 && off62 == 960);       // 2-tick jitter snapped cleanly to tick 0
        RC_CHECK(on48 == 6720 && off48 == 7680);   // pre-downbeat rotated to end of loop (1.0 beat before end)
        RC_CHECK(on64 == 7200 && off64 == 7680);   // anticipation rotated to end and clamped at loop end
    }
}
