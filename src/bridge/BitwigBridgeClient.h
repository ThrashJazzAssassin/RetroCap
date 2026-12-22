#pragma once

#include "io/CaptureExporter.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace retrocap {

struct BridgeInstanceMeta {
    std::string instanceId;
    std::string trackName;
    uint8_t colorR = 100;
    uint8_t colorG = 180;
    uint8_t colorB = 255;
    bool previewActive = false;
    int activeStep = -1;
};

struct BridgeConfig {
    std::string discoveryFilePath; // empty -> OS default bitwig-bridge.json
    int heartbeatIntervalMs = 2000;
    int discoveryIntervalMs = 2000;
    int requestTimeoutMs = 1000;
};

struct BridgeTriggerCommand {
    bool hasStep = false;
    int step = kStep4Bars;
    bool hasDelta = false;
    int delta = 0;
    bool toggleLast = false;
    bool selectOnly = false;
    bool hasBeats = false;
    int beats = kDefaultBeatsMultiplier;
};

struct BridgeCommitCommand {
    bool hasMarginMode = false;
    ExportMarginMode marginMode = ExportMarginMode::Full;
    bool hasWavFormat = false;
    WavFormat wavFormat = WavFormat::Float32;
};

struct BridgeReleaseCommand {
    bool releaseNow = false;
    bool hasAtBeat = false;
    double atBeat = 0.0;
};

struct BridgePushClipResponse {
    bool ok = false;
    bool hasLaunchBeat = false;
    double launchBeat = 0.0;
    bool releaseNow = false;
    std::string error;
};

struct BridgeCallbacks {
    std::function<void(const BridgeTriggerCommand&)> onTrigger;
    std::function<void()> onCancel;
    std::function<void(const BridgeCommitCommand&)> onCommit;
    std::function<void(const BridgeReleaseCommand&)> onRelease;
    std::function<BridgeInstanceMeta()> getStatus;
};

// Reusable loopback HTTP/JSON POST helper (127.0.0.1 only).
bool httpPostLoopback(uint16_t port,
                      const std::string& path,
                      const std::string& token,
                      const std::string& jsonBody,
                      int& outStatusCode,
                      std::string& outBody,
                      int timeoutMs = 1000);

class BitwigBridgeClient {
public:
    BitwigBridgeClient() = default;
    ~BitwigBridgeClient();

    BitwigBridgeClient(const BitwigBridgeClient&) = delete;
    BitwigBridgeClient& operator=(const BitwigBridgeClient&) = delete;

    static std::string defaultDiscoveryFilePath();

    bool start(const BridgeConfig& config, BridgeCallbacks callbacks);
    void stop();

    void notifyMetaChanged() noexcept { metaDirty_.store(true, std::memory_order_release); }

    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    bool isLinked() const noexcept { return linked_.load(std::memory_order_acquire); }
    uint16_t localPort() const noexcept { return localPort_.load(std::memory_order_acquire); }
    uint16_t remotePort() const noexcept { return remotePort_.load(std::memory_order_acquire); }

    BridgePushClipResponse pushClip(const ExportResult& result, const BridgeInstanceMeta& meta);

private:
    void threadLoop();
    bool tryDiscoverAndRegister();
    bool sendRegister(uint16_t remotePort, const std::string& token);
    void sendUnregister();
    void handleAcceptedSocket(intptr_t clientSock);
    std::string buildStatusJson(const BridgeInstanceMeta& meta) const;

    BridgeConfig config_{};
    BridgeCallbacks callbacks_{};

    std::atomic<bool> running_{ false };
    std::atomic<bool> linked_{ false };
    std::atomic<bool> metaDirty_{ false };
    std::atomic<uint16_t> localPort_{ 0 };
    std::atomic<uint16_t> remotePort_{ 0 };

    intptr_t listenSock_ = -1;
    std::thread thread_;

    mutable std::mutex connMutex_;
    uint16_t discoveredPort_ = 0;
    std::string discoveredToken_;
};

} // namespace retrocap
