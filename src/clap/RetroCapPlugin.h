#pragma once

#include "bridge/BitwigBridgeClient.h"
#include "clap/clap.h"
#include "clap/ParamIds.h"
#include "dsp/LogScope.h"
#include "dsp/PreviewEngine.h"
#include "dsp/SpscQueue.h"
#include "io/CaptureExporter.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace retrocap {

#if defined(_WIN32)
class Win32GuiHost;
using PlatformGuiHost = Win32GuiHost;
#elif defined(__linux__)
class X11GuiHost;
using PlatformGuiHost = X11GuiHost;
#else
#error "Unsupported platform for RetroCap GUI"
#endif

enum class UiCommandType : uint8_t {
    TriggerStep = 0,
    StepDelta = 1,
    Cancel = 2,
    SetShiftBeats = 3,
    SetParamValue = 4,
    SelectStep = 5,
    Commit = 6,
    ScheduleRelease = 7,
    ToggleLastStep = 8,
    TogglePlayPause = 9,
    DragExport = 10
};

struct UiCommand {
    UiCommandType type = UiCommandType::Cancel;
    clap_id paramId = 0;
    int intArg = 0;
    double doubleArg = 0.0;
};

struct TrackBadgeInfo {
    bool hasName = false;
    bool hasColor = false;
    char name[CLAP_NAME_SIZE]{};
    uint8_t r = 100;
    uint8_t g = 180;
    uint8_t b = 255;
};

class RetroCapPlugin {
public:
    explicit RetroCapPlugin(const clap_host_t* host);
    ~RetroCapPlugin();

    clap_plugin_t* clapPlugin() noexcept { return &plugin_; }
    const clap_host_t* host() const noexcept { return host_; }

    // Called from UI thread (lock-free).
    void pushUiCommand(const UiCommand& cmd) noexcept;
    uint64_t requestDragExport() noexcept;
    bool tryConsumeDragExport(uint64_t seq, ExportResult& out) noexcept;
    void setBitwigBridgeEnabledFromUi(bool enabled) noexcept;
    bool consumeScope(LogScopeSnapshot& out) noexcept { return scopeBuffer_.consume(out); }
    const LogScopeSnapshot& latestScope() const noexcept { return scopeBuffer_.latestRead(); }
    TrackBadgeInfo trackBadge() const noexcept;
    double paramValueAtomic(clap_id id) const noexcept;

    // CLAP callbacks (forwarded by static thunks).
    bool init() noexcept;
    bool activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames) noexcept;
    void deactivate() noexcept;
    bool startProcessing() noexcept;
    void stopProcessing() noexcept;
    void reset() noexcept;
    clap_process_status process(const clap_process_t* process) noexcept;
    const void* getExtension(const char* id) noexcept;
    void onMainThread() noexcept;

    // Extension helpers.
    uint32_t audioPortsCount(bool isInput) const noexcept;
    bool audioPortsGet(uint32_t index, bool isInput, clap_audio_port_info_t* info) const noexcept;
    uint32_t notePortsCount(bool isInput) const noexcept;
    bool notePortsGet(uint32_t index, bool isInput, clap_note_port_info_t* info) const noexcept;
    uint32_t tailGet() const noexcept;
    void trackInfoChanged() noexcept;

    uint32_t paramsCount() const noexcept;
    bool paramsGetInfo(uint32_t index, clap_param_info_t* info) const noexcept;
    bool paramsGetValue(clap_id paramId, double* outValue) const noexcept;
    bool paramsValueToText(clap_id paramId, double value, char* buf, uint32_t cap) const noexcept;
    bool paramsTextToValue(clap_id paramId, const char* text, double* outValue) const noexcept;
    void paramsFlush(const clap_input_events_t* in, const clap_output_events_t* out) noexcept;

    bool stateSave(const clap_ostream_t* stream) const noexcept;
    bool stateLoad(const clap_istream_t* stream) noexcept;

    PlatformGuiHost* guiHost() noexcept { return gui_.get(); }
#if defined(__linux__)
    const clap_host_posix_fd_support_t* hostPosixFd() const noexcept { return hostPosixFd_; }
    const clap_host_timer_support_t* hostTimer() const noexcept { return hostTimer_; }
#endif

    static const clap_plugin_descriptor_t* descriptor() noexcept;

private:
    void applyParamValue(clap_id paramId, double value, bool fromHost, const clap_output_events_t* outEvents) noexcept;
    void drainUiCommands(const clap_output_events_t* outEvents) noexcept;
    void emitParamEvent(clap_id paramId, double value, const clap_output_events_t* outEvents) noexcept;
    void queryTrackInfo() noexcept;
    void syncEngineParams() noexcept;
    void publishScopeIfDue(uint32_t framesCount, bool forcePublish) noexcept;
    BridgeInstanceMeta buildBridgeMeta() const noexcept;
    void syncBridgeOnMainThread() noexcept;
    void maybeStartPendingExports() noexcept;

    const clap_host_t* host_ = nullptr;
    const clap_host_params_t* hostParams_ = nullptr;
    const clap_host_track_info_t* hostTrackInfo_ = nullptr;
#if defined(__linux__)
    const clap_host_posix_fd_support_t* hostPosixFd_ = nullptr;
    const clap_host_timer_support_t* hostTimer_ = nullptr;
#endif

    clap_plugin_t plugin_{};
    PreviewEngine engine_{};
    LogScopeTripleBuffer scopeBuffer_{};
    SpscQueue<UiCommand, 128> uiQueue_{};
    std::unique_ptr<PlatformGuiHost> gui_;

    std::atomic<double> paramValues_[kParamCount]{};
    std::atomic<bool> previewActiveAtomic_{ false };
    std::atomic<int> activeStepAtomic_{ -1 };

    CaptureExporter exporter_{};
    BitwigBridgeClient bridge_{};
    std::mutex bridgeCtrlMutex_;
    std::atomic<bool> exportUnpinPending_{ false };
    std::atomic<bool> committing_{ false };
    std::atomic<uint64_t> commitSeq_{ 0 };
    std::atomic<int64_t> commitFeedbackUntilMs_{ 0 };
    bool commitRequestedThisBlock_ = false;
    bool dragExportRequestedThisBlock_ = false;
    uint64_t pendingDragReqSeq_ = 0;
    std::atomic<uint64_t> dragReqSeq_{ 0 };
    std::atomic<uint64_t> dragResultReadySeq_{ 0 };
    std::atomic<uint64_t> dragFailedSeq_{ 0 };
    std::mutex dragResultMutex_;
    ExportResult lastDragResult_{};
    ExportMarginMode pendingCommitMargin_ = ExportMarginMode::Full;
    WavFormat pendingCommitWavFormat_ = WavFormat::Float32;
    std::string instanceId_;

    double sampleRate_ = 48000.0;
    uint32_t scopeAccumSamples_ = 0;
    uint32_t scopeIntervalSamples_ = 800; // ~60 Hz at 48 kHz
    bool prevPreviewActive_ = false;
    bool prevLoopPlaying_ = false;
    bool prevBitwigBridgeEnabled_ = false;
    bool prevBridgeLinked_ = false;
    bool isActive_ = false;

    // Pre-allocated scratch buffers for zero-allocation process().
    static constexpr size_t kMaxScratchMidi = 1024;
    std::vector<MidiEvent> inMidiScratch_;
    std::vector<MidiEvent> outMidiScratch_;

    mutable std::mutex trackMutex_;
    TrackBadgeInfo trackBadge_{};
};

} // namespace retrocap
