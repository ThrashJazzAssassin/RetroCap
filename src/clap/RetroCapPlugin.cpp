#include "clap/RetroCapPlugin.h"

#if defined(_WIN32)
#include "ui/Win32GuiHost.h"
#elif defined(__linux__)
#include "ui/X11GuiHost.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace retrocap {

namespace {

std::atomic<uint64_t> gNextInstanceId{ 1 };

int64_t monotonicNowMs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

int packCommitArg(bool hasMargin, ExportMarginMode margin, bool hasFmt, WavFormat fmt) noexcept {
    int packed = 0;
    if (hasMargin) {
        packed |= 0x100 | (static_cast<int>(margin) & 0x0F);
    }
    if (hasFmt) {
        packed |= 0x200 | ((static_cast<int>(fmt) & 0x0F) << 4);
    }
    return packed;
}

const char* const kPluginFeatures[] = {
    CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
    CLAP_PLUGIN_FEATURE_NOTE_EFFECT,
    CLAP_PLUGIN_FEATURE_UTILITY,
    nullptr
};

const clap_plugin_descriptor_t kDescriptor = {
    CLAP_VERSION_INIT,
    "com.retrocap.plugin",
    "RetroCap",
    "RetroCap",
    "",
    "",
    "",
    "0.1.0",
    "Zero-copy dual-ring retrospective Audio & MIDI looper",
    kPluginFeatures
};

RetroCapPlugin* self(const clap_plugin_t* p) noexcept {
    return static_cast<RetroCapPlugin*>(p->plugin_data);
}

// ---- Core plugin callbacks ----
bool CLAP_ABI pluginInit(const clap_plugin_t* p) { return self(p)->init(); }
void CLAP_ABI pluginDestroy(const clap_plugin_t* p) { delete self(p); }
bool CLAP_ABI pluginActivate(const clap_plugin_t* p, double sr, uint32_t minF, uint32_t maxF) {
    return self(p)->activate(sr, minF, maxF);
}
void CLAP_ABI pluginDeactivate(const clap_plugin_t* p) { self(p)->deactivate(); }
bool CLAP_ABI pluginStartProcessing(const clap_plugin_t* p) { return self(p)->startProcessing(); }
void CLAP_ABI pluginStopProcessing(const clap_plugin_t* p) { self(p)->stopProcessing(); }
void CLAP_ABI pluginReset(const clap_plugin_t* p) { self(p)->reset(); }
clap_process_status CLAP_ABI pluginProcess(const clap_plugin_t* p, const clap_process_t* proc) {
    return self(p)->process(proc);
}
const void* CLAP_ABI pluginGetExtension(const clap_plugin_t* p, const char* id) {
    return self(p)->getExtension(id);
}
void CLAP_ABI pluginOnMainThread(const clap_plugin_t* p) { self(p)->onMainThread(); }

// ---- Audio ports ----
uint32_t CLAP_ABI audioPortsCountCb(const clap_plugin_t* p, bool isInput) {
    return self(p)->audioPortsCount(isInput);
}
bool CLAP_ABI audioPortsGetCb(const clap_plugin_t* p, uint32_t idx, bool isInput, clap_audio_port_info_t* info) {
    return self(p)->audioPortsGet(idx, isInput, info);
}
const clap_plugin_audio_ports_t kAudioPortsExt = { audioPortsCountCb, audioPortsGetCb };

// ---- Note ports ----
uint32_t CLAP_ABI notePortsCountCb(const clap_plugin_t* p, bool isInput) {
    return self(p)->notePortsCount(isInput);
}
bool CLAP_ABI notePortsGetCb(const clap_plugin_t* p, uint32_t idx, bool isInput, clap_note_port_info_t* info) {
    return self(p)->notePortsGet(idx, isInput, info);
}
const clap_plugin_note_ports_t kNotePortsExt = { notePortsCountCb, notePortsGetCb };

// ---- Tail ----
uint32_t CLAP_ABI tailGetCb(const clap_plugin_t* p) { return self(p)->tailGet(); }
const clap_plugin_tail_t kTailExt = { tailGetCb };

// ---- Track info ----
void CLAP_ABI trackInfoChangedCb(const clap_plugin_t* p) { self(p)->trackInfoChanged(); }
const clap_plugin_track_info_t kTrackInfoExt = { trackInfoChangedCb };

// ---- Params ----
uint32_t CLAP_ABI paramsCountCb(const clap_plugin_t* p) { return self(p)->paramsCount(); }
bool CLAP_ABI paramsGetInfoCb(const clap_plugin_t* p, uint32_t idx, clap_param_info_t* info) {
    return self(p)->paramsGetInfo(idx, info);
}
bool CLAP_ABI paramsGetValueCb(const clap_plugin_t* p, clap_id id, double* out) {
    return self(p)->paramsGetValue(id, out);
}
bool CLAP_ABI paramsValueToTextCb(const clap_plugin_t* p, clap_id id, double val, char* buf, uint32_t cap) {
    return self(p)->paramsValueToText(id, val, buf, cap);
}
bool CLAP_ABI paramsTextToValueCb(const clap_plugin_t* p, clap_id id, const char* text, double* out) {
    return self(p)->paramsTextToValue(id, text, out);
}
void CLAP_ABI paramsFlushCb(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out) {
    self(p)->paramsFlush(in, out);
}
const clap_plugin_params_t kParamsExt = {
    paramsCountCb, paramsGetInfoCb, paramsGetValueCb,
    paramsValueToTextCb, paramsTextToValueCb, paramsFlushCb
};

// ---- State ----
bool CLAP_ABI stateSaveCb(const clap_plugin_t* p, const clap_ostream_t* s) { return self(p)->stateSave(s); }
bool CLAP_ABI stateLoadCb(const clap_plugin_t* p, const clap_istream_t* s) { return self(p)->stateLoad(s); }
const clap_plugin_state_t kStateExt = { stateSaveCb, stateLoadCb };

// ---- GUI ----
bool CLAP_ABI guiIsApiSupported(const clap_plugin_t* p, const char* api, bool isFloating) {
    return self(p)->guiHost()->isApiSupported(api, isFloating);
}
bool CLAP_ABI guiGetPreferredApi(const clap_plugin_t* p, const char** api, bool* isFloating) {
    return self(p)->guiHost()->getPreferredApi(api, isFloating);
}
bool CLAP_ABI guiCreate(const clap_plugin_t* p, const char* api, bool isFloating) {
    return self(p)->guiHost()->create(api, isFloating);
}
void CLAP_ABI guiDestroy(const clap_plugin_t* p) { self(p)->guiHost()->destroy(); }
bool CLAP_ABI guiSetScale(const clap_plugin_t* p, double scale) { return self(p)->guiHost()->setScale(scale); }
bool CLAP_ABI guiGetSize(const clap_plugin_t* p, uint32_t* w, uint32_t* h) { return self(p)->guiHost()->getSize(w, h); }
bool CLAP_ABI guiCanResize(const clap_plugin_t* p) { return self(p)->guiHost()->canResize(); }
bool CLAP_ABI guiGetResizeHints(const clap_plugin_t* p, clap_gui_resize_hints_t* h) {
    return self(p)->guiHost()->getResizeHints(h);
}
bool CLAP_ABI guiAdjustSize(const clap_plugin_t* p, uint32_t* w, uint32_t* h) {
    return self(p)->guiHost()->adjustSize(w, h);
}
bool CLAP_ABI guiSetSize(const clap_plugin_t* p, uint32_t w, uint32_t h) {
    return self(p)->guiHost()->setSize(w, h);
}
bool CLAP_ABI guiSetParent(const clap_plugin_t* p, const clap_window_t* win) {
    return self(p)->guiHost()->setParent(win);
}
bool CLAP_ABI guiSetTransient(const clap_plugin_t*, const clap_window_t*) { return false; }
void CLAP_ABI guiSuggestTitle(const clap_plugin_t*, const char*) {}
bool CLAP_ABI guiShow(const clap_plugin_t* p) { return self(p)->guiHost()->show(); }
bool CLAP_ABI guiHide(const clap_plugin_t* p) { return self(p)->guiHost()->hide(); }

const clap_plugin_gui_t kGuiExt = {
    guiIsApiSupported, guiGetPreferredApi, guiCreate, guiDestroy,
    guiSetScale, guiGetSize, guiCanResize, guiGetResizeHints,
    guiAdjustSize, guiSetSize, guiSetParent, guiSetTransient,
    guiSuggestTitle, guiShow, guiHide
};

#if defined(__linux__)
void CLAP_ABI posixFdOnFdCb(const clap_plugin_t* p, int fd, clap_posix_fd_flags_t flags) {
    self(p)->guiHost()->onFd(fd, flags);
}
const clap_plugin_posix_fd_support_t kPosixFdExt = { posixFdOnFdCb };

void CLAP_ABI timerOnTimerCb(const clap_plugin_t* p, clap_id timerId) {
    self(p)->guiHost()->onTimer(timerId);
}
const clap_plugin_timer_support_t kTimerExt = { timerOnTimerCb };
#endif

bool writeAll(const clap_ostream_t* stream, const std::string& data) noexcept {
    size_t written = 0;
    while (written < data.size()) {
        const int64_t n = stream->write(stream, data.data() + written, data.size() - written);
        if (n <= 0) {
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

bool readAll(const clap_istream_t* stream, std::string& out) noexcept {
    out.clear();
    char chunk[1024];
    for (;;) {
        const int64_t n = stream->read(stream, chunk, sizeof(chunk));
        if (n < 0) {
            return false;
        }
        if (n == 0) {
            break;
        }
        out.append(chunk, static_cast<size_t>(n));
        if (out.size() > 65536) {
            return false;
        }
    }
    return true;
}

bool extractJsonNumber(const std::string& json, const char* key, double& outValue) noexcept {
    const std::string needle = std::string("\"") + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) {
        return false;
    }
    const size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos) {
        return false;
    }
    const char* start = json.c_str() + colon + 1;
    char* end = nullptr;
    const double val = std::strtod(start, &end);
    if (end == start) {
        return false;
    }
    outValue = val;
    return true;
}

} // namespace

const clap_plugin_descriptor_t* RetroCapPlugin::descriptor() noexcept {
    return &kDescriptor;
}

RetroCapPlugin::RetroCapPlugin(const clap_host_t* host)
    : host_(host),
      gui_(std::make_unique<PlatformGuiHost>(this)) {
    plugin_.desc = &kDescriptor;
    plugin_.plugin_data = this;
    plugin_.init = pluginInit;
    plugin_.destroy = pluginDestroy;
    plugin_.activate = pluginActivate;
    plugin_.deactivate = pluginDeactivate;
    plugin_.start_processing = pluginStartProcessing;
    plugin_.stop_processing = pluginStopProcessing;
    plugin_.reset = pluginReset;
    plugin_.process = pluginProcess;
    plugin_.get_extension = pluginGetExtension;
    plugin_.on_main_thread = pluginOnMainThread;

    const auto& table = paramMetadataTable();
    for (size_t i = 0; i < table.size(); ++i) {
        paramValues_[i].store(table[i].defaultValue, std::memory_order_relaxed);
    }
}

RetroCapPlugin::~RetroCapPlugin() {
    bridge_.stop();
    exporter_.stop();
}

BridgeInstanceMeta RetroCapPlugin::buildBridgeMeta() const noexcept {
    BridgeInstanceMeta meta{};
    meta.instanceId = instanceId_;
    const TrackBadgeInfo badge = trackBadge();
    if (badge.hasName) {
        meta.trackName = badge.name;
    }
    meta.colorR = badge.r;
    meta.colorG = badge.g;
    meta.colorB = badge.b;
    meta.previewActive = previewActiveAtomic_.load(std::memory_order_relaxed);
    meta.activeStep = activeStepAtomic_.load(std::memory_order_relaxed);
    return meta;
}

bool RetroCapPlugin::init() noexcept {
    if (host_ && host_->get_extension) {
        hostParams_ = static_cast<const clap_host_params_t*>(host_->get_extension(host_, CLAP_EXT_PARAMS));
        hostTrackInfo_ = static_cast<const clap_host_track_info_t*>(host_->get_extension(host_, CLAP_EXT_TRACK_INFO));
        if (!hostTrackInfo_) {
            hostTrackInfo_ = static_cast<const clap_host_track_info_t*>(host_->get_extension(host_, CLAP_EXT_TRACK_INFO_COMPAT));
        }
#if defined(__linux__)
        hostPosixFd_ = static_cast<const clap_host_posix_fd_support_t*>(host_->get_extension(host_, CLAP_EXT_POSIX_FD_SUPPORT));
        hostTimer_ = static_cast<const clap_host_timer_support_t*>(host_->get_extension(host_, CLAP_EXT_TIMER_SUPPORT));
#endif
    }
    queryTrackInfo();

    const uint64_t idNum = gNextInstanceId.fetch_add(1, std::memory_order_relaxed);
    char idBuf[64];
    std::snprintf(idBuf, sizeof(idBuf), "retrocap-%llu-%lld",
                  static_cast<unsigned long long>(idNum),
                  static_cast<long long>(monotonicNowMs()));
    instanceId_ = idBuf;

    exporter_.start(
        CaptureExporter::defaultExportDirectory(),
        [this]() {
            exportUnpinPending_.store(true, std::memory_order_release);
        },
        [this](const ExportResult& result) {
            if (result.purpose == ExportPurpose::DragDrop) {
                {
                    std::lock_guard<std::mutex> lock(dragResultMutex_);
                    lastDragResult_ = result;
                }
                dragResultReadySeq_.store(result.commitId, std::memory_order_release);
                return;
            }
            if (result.success && bridge_.isLinked()) {
                const BridgePushClipResponse resp = bridge_.pushClip(result, buildBridgeMeta());
                if (resp.ok && resp.releaseNow) {
                    pushUiCommand({ UiCommandType::Cancel, 0, 0, 0.0 });
                } else if (resp.ok && resp.hasLaunchBeat) {
                    pushUiCommand({ UiCommandType::ScheduleRelease, 0, 0, resp.launchBeat });
                }
            }
            if (result.success) {
                commitFeedbackUntilMs_.store(monotonicNowMs() + 350, std::memory_order_release);
            }
            committing_.store(false, std::memory_order_release);
        });

    // BitwigBridgeClient is opt-in (kParamBitwigBridge defaults to 0) and is
    // started on demand via syncBridgeOnMainThread().
    return true;
}

void RetroCapPlugin::syncBridgeOnMainThread() noexcept {
    std::lock_guard<std::mutex> lock(bridgeCtrlMutex_);
    const bool enabled = paramValues_[kParamBitwigBridge].load(std::memory_order_relaxed) >= 0.5;
    if (enabled && !bridge_.isRunning()) {
        BridgeCallbacks cbs{};
        cbs.onTrigger = [this](const BridgeTriggerCommand& cmd) {
            if (cmd.hasBeats) {
                pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(cmd.beats) });
            }
            if (cmd.toggleLast) {
                pushUiCommand({ UiCommandType::ToggleLastStep, 0, 0, 0.0 });
            } else if (cmd.hasDelta) {
                pushUiCommand({ UiCommandType::StepDelta, 0, cmd.delta, 0.0 });
            } else if (cmd.hasStep) {
                pushUiCommand({ cmd.selectOnly ? UiCommandType::SelectStep : UiCommandType::TriggerStep,
                                kParamDivision, cmd.step, 0.0 });
            }
        };
        cbs.onCancel = [this]() {
            pushUiCommand({ UiCommandType::Cancel, 0, 0, 0.0 });
        };
        cbs.onCommit = [this](const BridgeCommitCommand& cmd) {
            const int packed = packCommitArg(cmd.hasMarginMode, cmd.marginMode, cmd.hasWavFormat, cmd.wavFormat);
            pushUiCommand({ UiCommandType::Commit, kParamCommitTrigger, packed, 1.0 });
        };
        cbs.onRelease = [this](const BridgeReleaseCommand& cmd) {
            if (cmd.releaseNow) {
                pushUiCommand({ UiCommandType::Cancel, 0, 0, 0.0 });
            } else if (cmd.hasAtBeat) {
                pushUiCommand({ UiCommandType::ScheduleRelease, 0, 0, cmd.atBeat });
            }
        };
        cbs.getStatus = [this]() {
            return buildBridgeMeta();
        };
        (void)bridge_.start(BridgeConfig{}, std::move(cbs));
    } else if (!enabled && bridge_.isRunning()) {
        bridge_.stop();
    }
}

void RetroCapPlugin::queryTrackInfo() noexcept {
    if (!hostTrackInfo_ || !hostTrackInfo_->get) {
        return;
    }
    clap_track_info_t info{};
    if (!hostTrackInfo_->get(host_, &info)) {
        return;
    }
    std::lock_guard<std::mutex> lock(trackMutex_);
    trackBadge_.hasName = (info.flags & CLAP_TRACK_INFO_HAS_TRACK_NAME) != 0;
    if (trackBadge_.hasName) {
        std::memcpy(trackBadge_.name, info.name, CLAP_NAME_SIZE);
        trackBadge_.name[CLAP_NAME_SIZE - 1] = '\0';
    } else {
        trackBadge_.name[0] = '\0';
    }
    trackBadge_.hasColor = (info.flags & CLAP_TRACK_INFO_HAS_TRACK_COLOR) != 0;
    if (trackBadge_.hasColor) {
        trackBadge_.r = info.color.red;
        trackBadge_.g = info.color.green;
        trackBadge_.b = info.color.blue;
    }
}

TrackBadgeInfo RetroCapPlugin::trackBadge() const noexcept {
    std::lock_guard<std::mutex> lock(trackMutex_);
    return trackBadge_;
}

double RetroCapPlugin::paramValueAtomic(clap_id id) const noexcept {
    if (id < kParamCount) {
        return paramValues_[id].load(std::memory_order_relaxed);
    }
    return 0.0;
}

void RetroCapPlugin::pushUiCommand(const UiCommand& cmd) noexcept {
    uiQueue_.push(cmd);
    if (hostParams_ && hostParams_->request_flush) {
        hostParams_->request_flush(host_);
    }
}

uint64_t RetroCapPlugin::requestDragExport() noexcept {
    const uint64_t seq = dragReqSeq_.fetch_add(1, std::memory_order_relaxed) + 1;
    UiCommand cmd{};
    cmd.type = UiCommandType::DragExport;
    cmd.intArg = static_cast<int>(seq & 0x7FFFFFFFu);
    cmd.doubleArg = static_cast<double>(seq);
    pushUiCommand(cmd);
    return seq;
}

bool RetroCapPlugin::tryConsumeDragExport(uint64_t seq, ExportResult& out) noexcept {
    if (seq == 0) {
        return false;
    }
    if (dragFailedSeq_.load(std::memory_order_acquire) == seq) {
        out = ExportResult{};
        out.success = false;
        out.purpose = ExportPurpose::DragDrop;
        out.commitId = seq;
        out.error = "No captured audio or MIDI to export";
        return true;
    }
    if (dragResultReadySeq_.load(std::memory_order_acquire) == seq) {
        std::lock_guard<std::mutex> lock(dragResultMutex_);
        if (lastDragResult_.commitId == seq) {
            out = lastDragResult_;
            return true;
        }
    }
    return false;
}

void RetroCapPlugin::setBitwigBridgeEnabledFromUi(bool enabled) noexcept {
    const double val = enabled ? 1.0 : 0.0;
    paramValues_[kParamBitwigBridge].store(val, std::memory_order_relaxed);
    pushUiCommand({ UiCommandType::SetParamValue, kParamBitwigBridge, 0, val });
    syncBridgeOnMainThread();
}

bool RetroCapPlugin::activate(double sampleRate, uint32_t, uint32_t) noexcept {
    sampleRate_ = (sampleRate > 1.0) ? sampleRate : 48000.0;
    scopeIntervalSamples_ = std::max<uint32_t>(128, static_cast<uint32_t>(sampleRate_ / 60.0));
    scopeAccumSamples_ = 0;

    const double bufSec = paramValues_[kParamBufferSeconds].load(std::memory_order_relaxed);
    engine_.prepare(sampleRate_, bufSec);
    syncEngineParams();

    inMidiScratch_.assign(kMaxScratchMidi, MidiEvent{});
    outMidiScratch_.assign(kMaxScratchMidi, MidiEvent{});
    isActive_ = true;
    prevPreviewActive_ = false;
    prevLoopPlaying_ = false;
    publishScopeIfDue(0, true);
    return true;
}

void RetroCapPlugin::deactivate() noexcept {
    exporter_.waitForIdle();
    if (exportUnpinPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.unpinExport();
    }
    isActive_ = false;
}

bool RetroCapPlugin::startProcessing() noexcept { return true; }
void RetroCapPlugin::stopProcessing() noexcept {}

void RetroCapPlugin::reset() noexcept {
    engine_.reset();
    prevPreviewActive_ = false;
    prevLoopPlaying_ = false;
    publishScopeIfDue(0, true);
}

const void* RetroCapPlugin::getExtension(const char* id) noexcept {
    if (!id) {
        return nullptr;
    }
    if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) return &kAudioPortsExt;
    if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) return &kNotePortsExt;
    if (std::strcmp(id, CLAP_EXT_TAIL) == 0) return &kTailExt;
    if (std::strcmp(id, CLAP_EXT_TRACK_INFO) == 0 ||
        std::strcmp(id, CLAP_EXT_TRACK_INFO_COMPAT) == 0) return &kTrackInfoExt;
    if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) return &kParamsExt;
    if (std::strcmp(id, CLAP_EXT_STATE) == 0) return &kStateExt;
    if (std::strcmp(id, CLAP_EXT_GUI) == 0) return &kGuiExt;
#if defined(__linux__)
    if (std::strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT) == 0) return &kPosixFdExt;
    if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) return &kTimerExt;
#endif
    return nullptr;
}

void RetroCapPlugin::onMainThread() noexcept {
    syncBridgeOnMainThread();
}

uint32_t RetroCapPlugin::audioPortsCount(bool) const noexcept { return 1; }

bool RetroCapPlugin::audioPortsGet(uint32_t index, bool isInput, clap_audio_port_info_t* info) const noexcept {
    if (index != 0 || !info) {
        return false;
    }
    info->id = 0;
    std::snprintf(info->name, CLAP_NAME_SIZE, "%s", isInput ? "Main In" : "Main Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = 0;
    return true;
}

uint32_t RetroCapPlugin::notePortsCount(bool) const noexcept { return 1; }

bool RetroCapPlugin::notePortsGet(uint32_t index, bool isInput, clap_note_port_info_t* info) const noexcept {
    if (index != 0 || !info) {
        return false;
    }
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, CLAP_NAME_SIZE, "%s", isInput ? "Note In" : "Note Out");
    return true;
}

uint32_t RetroCapPlugin::tailGet() const noexcept { return UINT32_MAX; }

void RetroCapPlugin::trackInfoChanged() noexcept {
    queryTrackInfo();
    bridge_.notifyMetaChanged();
}

uint32_t RetroCapPlugin::paramsCount() const noexcept { return kParamCount; }

bool RetroCapPlugin::paramsGetInfo(uint32_t index, clap_param_info_t* info) const noexcept {
    if (index >= kParamCount || !info) {
        return false;
    }
    const ParamMeta& meta = paramMetadataTable()[index];
    info->id = meta.id;
    info->flags = meta.flags;
    info->cookie = nullptr;
    std::snprintf(info->name, CLAP_NAME_SIZE, "%s", meta.name);
    std::snprintf(info->module, CLAP_PATH_SIZE, "%s", meta.module);
    info->min_value = meta.minValue;
    info->max_value = meta.maxValue;
    info->default_value = meta.defaultValue;
    return true;
}

bool RetroCapPlugin::paramsGetValue(clap_id paramId, double* outValue) const noexcept {
    if (paramId >= kParamCount || !outValue) {
        return false;
    }
    *outValue = paramValues_[paramId].load(std::memory_order_relaxed);
    return true;
}

bool RetroCapPlugin::paramsValueToText(clap_id paramId, double value, char* buf, uint32_t cap) const noexcept {
    if (paramId == kParamDivision) {
        if (!buf || cap == 0) {
            return false;
        }
        const int beats = static_cast<int>(paramValues_[kParamBeats].load(std::memory_order_relaxed));
        formatStepLabel(static_cast<int>(clampParamValue(kParamDivision, value)), beats, buf, cap);
        return true;
    }
    return formatParamValue(paramId, value, buf, cap);
}

bool RetroCapPlugin::paramsTextToValue(clap_id paramId, const char* text, double* outValue) const noexcept {
    if (!outValue) {
        return false;
    }
    return parseParamText(paramId, text, *outValue);
}

void RetroCapPlugin::emitParamEvent(clap_id paramId, double value, const clap_output_events_t* outEvents) noexcept {
    if (!outEvents || !outEvents->try_push) {
        return;
    }
    clap_event_param_value_t ev{};
    ev.header.size = sizeof(ev);
    ev.header.time = 0;
    ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    ev.header.type = CLAP_EVENT_PARAM_VALUE;
    ev.header.flags = 0;
    ev.param_id = paramId;
    ev.cookie = nullptr;
    ev.note_id = -1;
    ev.port_index = -1;
    ev.channel = -1;
    ev.key = -1;
    ev.value = value;
    outEvents->try_push(outEvents, &ev.header);
}

void RetroCapPlugin::syncEngineParams() noexcept {
    PreviewParams p = engine_.params();
    p.beatsMultiplier = static_cast<int>(paramValues_[kParamBeats].load(std::memory_order_relaxed));
    p.shiftBeats = paramValues_[kParamShiftBeats].load(std::memory_order_relaxed);
    p.previewMode = static_cast<PreviewMode>(static_cast<int>(paramValues_[kParamPreviewMode].load(std::memory_order_relaxed)));
    p.thru = paramValues_[kParamThru].load(std::memory_order_relaxed) >= 0.5;
    p.snapMode = static_cast<SnapMode>(static_cast<int>(paramValues_[kParamSnapMode].load(std::memory_order_relaxed)));
    p.lengthMode = static_cast<LengthMode>(static_cast<int>(paramValues_[kParamLengthMode].load(std::memory_order_relaxed)));
    p.crossfadeMs = paramValues_[kParamCrossfadeMs].load(std::memory_order_relaxed);
    engine_.setParams(p);
}

void RetroCapPlugin::applyParamValue(clap_id paramId,
                                     double value,
                                     bool fromHost,
                                     const clap_output_events_t* outEvents) noexcept {
    if (paramId >= kParamCount) {
        return;
    }
    const double clamped = clampParamValue(paramId, value);
    paramValues_[paramId].store(clamped, std::memory_order_relaxed);

    if (paramId == kParamPreviewActive) {
        if (clamped >= 0.5) {
            const int step = static_cast<int>(paramValues_[kParamDivision].load(std::memory_order_relaxed));
            if (!engine_.isActive()) {
                engine_.triggerStep(step);
            }
        } else if (engine_.isActive()) {
            engine_.cancelPreview();
        }
    } else if (paramId == kParamDivision) {
        if (engine_.isActive()) {
            engine_.selectStep(static_cast<int>(clamped));
        }
    } else if (paramId == kParamShiftBeats) {
        engine_.setShiftBeats(clamped);
    } else if (paramId == kParamLoopPlaying) {
        engine_.setLoopPlaying(clamped >= 0.5);
    } else if (paramId == kParamCommitTrigger) {
        if (clamped >= 0.5) {
            commitRequestedThisBlock_ = true;
            paramValues_[kParamCommitTrigger].store(0.0, std::memory_order_relaxed);
            if (!engine_.isActive()) {
                engine_.selectStep(engine_.lastStep());
            }
        }
    } else if (paramId == kParamBitwigBridge) {
        if (host_ && host_->request_callback) {
            host_->request_callback(host_);
        }
    } else {
        syncEngineParams();
    }

    if (!fromHost) {
        emitParamEvent(paramId, clamped, outEvents);
    }
}

void RetroCapPlugin::drainUiCommands(const clap_output_events_t* outEvents) noexcept {
    UiCommand cmd{};
    while (uiQueue_.pop(cmd)) {
        switch (cmd.type) {
            case UiCommandType::TriggerStep: {
                const int step = clampLadderStep(cmd.intArg);
                const bool wasSameActive = engine_.isActive() && engine_.activeStep() == step;
                engine_.triggerStep(step);
                paramValues_[kParamDivision].store(static_cast<double>(step), std::memory_order_relaxed);
                paramValues_[kParamPreviewActive].store(wasSameActive ? 0.0 : 1.0, std::memory_order_relaxed);
                emitParamEvent(kParamDivision, static_cast<double>(step), outEvents);
                emitParamEvent(kParamPreviewActive, wasSameActive ? 0.0 : 1.0, outEvents);
                break;
            }
            case UiCommandType::SelectStep: {
                const int step = clampLadderStep(cmd.intArg);
                engine_.selectStep(step);
                paramValues_[kParamDivision].store(static_cast<double>(step), std::memory_order_relaxed);
                paramValues_[kParamPreviewActive].store(1.0, std::memory_order_relaxed);
                emitParamEvent(kParamDivision, static_cast<double>(step), outEvents);
                emitParamEvent(kParamPreviewActive, 1.0, outEvents);
                break;
            }
            case UiCommandType::StepDelta: {
                const int base = engine_.isActive() ? engine_.activeStep() : engine_.lastStep();
                const int next = clampLadderStep(base + cmd.intArg);
                engine_.stepDelta(cmd.intArg);
                paramValues_[kParamDivision].store(static_cast<double>(next), std::memory_order_relaxed);
                paramValues_[kParamPreviewActive].store(1.0, std::memory_order_relaxed);
                emitParamEvent(kParamDivision, static_cast<double>(next), outEvents);
                emitParamEvent(kParamPreviewActive, 1.0, outEvents);
                break;
            }
            case UiCommandType::Cancel: {
                engine_.cancelPreview();
                paramValues_[kParamPreviewActive].store(0.0, std::memory_order_relaxed);
                paramValues_[kParamShiftBeats].store(0.0, std::memory_order_relaxed);
                emitParamEvent(kParamPreviewActive, 0.0, outEvents);
                emitParamEvent(kParamShiftBeats, 0.0, outEvents);
                break;
            }
            case UiCommandType::SetShiftBeats: {
                const double s = clampParamValue(kParamShiftBeats, cmd.doubleArg);
                paramValues_[kParamShiftBeats].store(s, std::memory_order_relaxed);
                engine_.setShiftBeats(s);
                emitParamEvent(kParamShiftBeats, s, outEvents);
                break;
            }
            case UiCommandType::SetParamValue: {
                applyParamValue(cmd.paramId, cmd.doubleArg, false, outEvents);
                break;
            }
            case UiCommandType::Commit: {
                if ((cmd.intArg & 0x100) != 0) {
                    const int m = std::clamp(cmd.intArg & 0x0F, 0, 2);
                    pendingCommitMargin_ = static_cast<ExportMarginMode>(m);
                }
                if ((cmd.intArg & 0x200) != 0) {
                    const int f = std::clamp((cmd.intArg >> 4) & 0x0F, 0, 1);
                    pendingCommitWavFormat_ = static_cast<WavFormat>(f);
                }
                commitRequestedThisBlock_ = true;
                if (!engine_.isActive()) {
                    const int step = engine_.lastStep();
                    engine_.selectStep(step);
                    paramValues_[kParamDivision].store(static_cast<double>(step), std::memory_order_relaxed);
                    paramValues_[kParamPreviewActive].store(1.0, std::memory_order_relaxed);
                    emitParamEvent(kParamDivision, static_cast<double>(step), outEvents);
                    emitParamEvent(kParamPreviewActive, 1.0, outEvents);
                }
                break;
            }
            case UiCommandType::ScheduleRelease: {
                engine_.scheduleReleaseAtBeat(cmd.doubleArg);
                break;
            }
            case UiCommandType::ToggleLastStep: {
                const int step = engine_.lastStep();
                const bool wasSameActive = engine_.isActive() && engine_.activeStep() == step;
                engine_.toggleLastStep();
                paramValues_[kParamDivision].store(static_cast<double>(step), std::memory_order_relaxed);
                paramValues_[kParamPreviewActive].store(wasSameActive ? 0.0 : 1.0, std::memory_order_relaxed);
                emitParamEvent(kParamDivision, static_cast<double>(step), outEvents);
                emitParamEvent(kParamPreviewActive, wasSameActive ? 0.0 : 1.0, outEvents);
                break;
            }
            case UiCommandType::TogglePlayPause: {
                engine_.toggleLoopPlaying();
                break;
            }
            case UiCommandType::DragExport: {
                dragExportRequestedThisBlock_ = true;
                pendingDragReqSeq_ = static_cast<uint64_t>(std::llround(cmd.doubleArg));
                break;
            }
        }
    }
}

void RetroCapPlugin::paramsFlush(const clap_input_events_t* in, const clap_output_events_t* out) noexcept {
    if (exportUnpinPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.unpinExport();
    }
    if (in && in->size && in->get) {
        const uint32_t count = in->size(in);
        for (uint32_t i = 0; i < count; ++i) {
            const clap_event_header_t* hdr = in->get(in, i);
            if (!hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) {
                continue;
            }
            if (hdr->type == CLAP_EVENT_PARAM_VALUE) {
                const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(hdr);
                applyParamValue(ev->param_id, ev->value, true, out);
            }
        }
    }
    drainUiCommands(out);
    maybeStartPendingExports();
}

void RetroCapPlugin::maybeStartPendingExports() noexcept {
    if (dragExportRequestedThisBlock_) {
        dragExportRequestedThisBlock_ = false;
        const uint64_t seq = pendingDragReqSeq_;
        pendingDragReqSeq_ = 0;

        const CaptureExportBounds bounds = engine_.isActive()
            ? engine_.currentCaptureBounds()
            : engine_.idleCaptureBounds(engine_.lastStep());

        if (!bounds.valid) {
            dragFailedSeq_.store(seq, std::memory_order_release);
        } else {
            const AudioRingBuffer& ar = engine_.pinAudioForExport();
            const MidiRingBuffer& mr = engine_.pinMidiForExport();

            const int64_t loopEnd = bounds.loopStartFrame + bounds.loopLengthFrames;
            bool exportAudio = false;
            bool exportMidi = false;
            switch (engine_.params().previewMode) {
                case PreviewMode::Audio:
                    exportAudio = true;
                    break;
                case PreviewMode::Midi:
                    exportMidi = true;
                    break;
                case PreviewMode::Both:
                    exportAudio = true;
                    exportMidi = true;
                    break;
                case PreviewMode::Auto:
                default: {
                    const bool hasMidi = mr.hasEventsInFrameRange(bounds.loopStartFrame, loopEnd);
                    const bool hasAudio = ar.peakInRange(bounds.loopStartFrame, loopEnd) > 1e-5f;
                    if (hasMidi && hasAudio) {
                        exportAudio = true;
                        exportMidi = true;
                    } else if (hasMidi) {
                        exportMidi = true;
                    } else {
                        exportAudio = true;
                    }
                    break;
                }
            }

            ExportJob job{};
            job.audioRing = &ar;
            job.midiRing = &mr;
            job.bounds = bounds;
            job.sampleRate = sampleRate_;
            job.bpm = engine_.clock().bpm();
            job.timeSigNum = engine_.clock().timeSigNum();
            job.timeSigDen = engine_.clock().timeSigDen();
            job.barBeats = engine_.clock().barBeats();
            job.exportAudio = exportAudio;
            job.exportMidi = exportMidi;
            job.marginMode = ExportMarginMode::LoopOnly;
            job.wavFormat = WavFormat::Float32;
            job.purpose = ExportPurpose::DragDrop;
            job.crossfadeMs = engine_.params().crossfadeMs;
            job.beatsMultiplier = engine_.params().beatsMultiplier;
            job.rotateToDownbeat = true;
            job.hostPlaying = engine_.clock().isPlaying();
            job.hostBeat = engine_.clock().hostBeatAtSample(0);
            job.commitId = seq;

            if (!exporter_.submitFromAudioThread(job)) {
                engine_.unpinExport();
                dragFailedSeq_.store(seq, std::memory_order_release);
            }
        }
    }

    if (!commitRequestedThisBlock_) {
        return;
    }
    commitRequestedThisBlock_ = false;
    if (committing_.load(std::memory_order_acquire) || !engine_.isActive()) {
        return;
    }

    const CaptureExportBounds bounds = engine_.currentCaptureBounds();
    if (!bounds.valid) {
        return;
    }

    const AudioRingBuffer& ar = engine_.pinAudioForExport();
    const MidiRingBuffer& mr = engine_.pinMidiForExport();

    const int64_t loopEnd = bounds.loopStartFrame + bounds.loopLengthFrames;
    bool exportAudio = false;
    bool exportMidi = false;
    switch (engine_.params().previewMode) {
        case PreviewMode::Audio:
            exportAudio = true;
            break;
        case PreviewMode::Midi:
            exportMidi = true;
            break;
        case PreviewMode::Both:
            exportAudio = true;
            exportMidi = true;
            break;
        case PreviewMode::Auto:
        default: {
            const bool hasMidi = mr.hasEventsInFrameRange(bounds.loopStartFrame, loopEnd);
            const bool hasAudio = ar.peakInRange(bounds.loopStartFrame, loopEnd) > 1e-5f;
            if (hasMidi && hasAudio) {
                exportAudio = true;
                exportMidi = true;
            } else if (hasMidi) {
                exportMidi = true;
            } else {
                exportAudio = true;
            }
            break;
        }
    }

    ExportJob job{};
    job.audioRing = &ar;
    job.midiRing = &mr;
    job.bounds = bounds;
    job.sampleRate = sampleRate_;
    job.bpm = engine_.clock().bpm();
    job.timeSigNum = engine_.clock().timeSigNum();
    job.timeSigDen = engine_.clock().timeSigDen();
    job.barBeats = engine_.clock().barBeats();
    job.exportAudio = exportAudio;
    job.exportMidi = exportMidi;
    job.marginMode = pendingCommitMargin_;
    job.wavFormat = pendingCommitWavFormat_;
    job.purpose = ExportPurpose::BitwigCommit;
    job.crossfadeMs = engine_.params().crossfadeMs;
    job.beatsMultiplier = engine_.params().beatsMultiplier;
    job.hostPlaying = engine_.clock().isPlaying();
    job.hostBeat = engine_.clock().hostBeatAtSample(0);
    job.commitId = commitSeq_.fetch_add(1, std::memory_order_relaxed) + 1;

    committing_.store(true, std::memory_order_release);
    if (!exporter_.submitFromAudioThread(job)) {
        engine_.unpinExport();
        committing_.store(false, std::memory_order_release);
    }
}

void RetroCapPlugin::publishScopeIfDue(uint32_t framesCount, bool forcePublish) noexcept {
    scopeAccumSamples_ += framesCount;
    const bool activeNow = engine_.isActive();
    const bool loopPlayingNow = engine_.isLoopPlaying();
    const bool bitwigEnabledNow = paramValues_[kParamBitwigBridge].load(std::memory_order_relaxed) >= 0.5;
    const bool bridgeLinkedNow = bitwigEnabledNow && bridge_.isLinked();
    previewActiveAtomic_.store(activeNow, std::memory_order_relaxed);
    activeStepAtomic_.store(engine_.activeStep(), std::memory_order_relaxed);
    const bool committingNow = committing_.load(std::memory_order_relaxed) ||
                               engine_.hasScheduledRelease() ||
                               (monotonicNowMs() < commitFeedbackUntilMs_.load(std::memory_order_relaxed));
    if (!forcePublish && activeNow == prevPreviewActive_ && loopPlayingNow == prevLoopPlaying_ &&
        bitwigEnabledNow == prevBitwigBridgeEnabled_ && bridgeLinkedNow == prevBridgeLinked_ &&
        !committingNow && scopeAccumSamples_ < scopeIntervalSamples_) {
        return;
    }
    prevPreviewActive_ = activeNow;
    prevLoopPlaying_ = loopPlayingNow;
    prevBitwigBridgeEnabled_ = bitwigEnabledNow;
    prevBridgeLinked_ = bridgeLinkedNow;
    scopeAccumSamples_ = 0;
    const bool latch = paramValues_[kParamLatchMode].load(std::memory_order_relaxed) >= 0.5;
    LogScopeSnapshot& snap = scopeBuffer_.writeBuffer();
    buildLogScopeSnapshot(engine_, latch, snap);
    snap.bitwigBridgeEnabled = bitwigEnabledNow;
    snap.bridgeLinked = bridgeLinkedNow;
    snap.committing = committingNow;
    scopeBuffer_.publish();
}

clap_process_status RetroCapPlugin::process(const clap_process_t* proc) noexcept {
    if (!proc || !isActive_) {
        return CLAP_PROCESS_CONTINUE;
    }

    if (exportUnpinPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.unpinExport();
    }

    drainUiCommands(proc->out_events);

    // 1. Build TransportInfo from host transport.
    TransportInfo tInfo{};
    tInfo.sampleRate = sampleRate_;
    tInfo.bpm = 120.0;
    tInfo.timeSigNum = 4;
    tInfo.timeSigDen = 4;
    if (proc->transport) {
        const auto* tr = proc->transport;
        if ((tr->flags & CLAP_TRANSPORT_HAS_TEMPO) != 0 && tr->tempo > 1.0) {
            tInfo.bpm = tr->tempo;
        }
        if ((tr->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE) != 0 && tr->tsig_num > 0 && tr->tsig_denom > 0) {
            tInfo.timeSigNum = tr->tsig_num;
            tInfo.timeSigDen = tr->tsig_denom;
        }
        tInfo.isPlaying = (tr->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
        if ((tr->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0) {
            tInfo.hasBeatPos = true;
            tInfo.songPosBeats = static_cast<double>(tr->song_pos_beats) / static_cast<double>(CLAP_BEATTIME_FACTOR);
        }
    }

    // 2. Collect incoming parameter & note/MIDI events (zero heap allocation).
    int numInMidi = 0;
    const int64_t blockStartFrame = engine_.clock().totalFrames();
    const double blockStartBeat = engine_.clock().continuousBeats();
    const double bps = samplesToBeats(1.0, tInfo.bpm, sampleRate_);

    if (proc->in_events && proc->in_events->size && proc->in_events->get) {
        const uint32_t evCount = proc->in_events->size(proc->in_events);
        for (uint32_t i = 0; i < evCount; ++i) {
            const clap_event_header_t* hdr = proc->in_events->get(proc->in_events, i);
            if (!hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) {
                continue;
            }
            if (hdr->type == CLAP_EVENT_PARAM_VALUE) {
                const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(hdr);
                applyParamValue(ev->param_id, ev->value, true, proc->out_events);
            } else if (hdr->type == CLAP_EVENT_NOTE_ON || hdr->type == CLAP_EVENT_NOTE_OFF || hdr->type == CLAP_EVENT_NOTE_CHOKE) {
                if (numInMidi >= static_cast<int>(inMidiScratch_.size())) {
                    continue;
                }
                const auto* nev = reinterpret_cast<const clap_event_note_t*>(hdr);
                if (hdr->type == CLAP_EVENT_NOTE_CHOKE && (nev->key < 0 || nev->channel < 0)) {
                    continue;
                }
                MidiEvent me{};
                me.absFrame = blockStartFrame + static_cast<int64_t>(hdr->time);
                me.absBeat = blockStartBeat + static_cast<double>(hdr->time) * bps;
                const uint8_t ch = static_cast<uint8_t>(std::clamp<int>(nev->channel, 0, 15));
                const uint8_t key = static_cast<uint8_t>(std::clamp<int>(nev->key, 0, 127));
                if (hdr->type == CLAP_EVENT_NOTE_ON) {
                    const int vel = std::clamp(static_cast<int>(std::llround(nev->velocity * 127.0)), 1, 127);
                    me.status = static_cast<uint8_t>(0x90u | ch);
                    me.data1 = key;
                    me.data2 = static_cast<uint8_t>(vel);
                } else {
                    me.status = static_cast<uint8_t>(0x80u | ch);
                    me.data1 = key;
                    me.data2 = 0;
                }
                inMidiScratch_[static_cast<size_t>(numInMidi++)] = me;
            } else if (hdr->type == CLAP_EVENT_MIDI) {
                if (numInMidi >= static_cast<int>(inMidiScratch_.size())) {
                    continue;
                }
                const auto* mev = reinterpret_cast<const clap_event_midi_t*>(hdr);
                MidiEvent me{};
                me.absFrame = blockStartFrame + static_cast<int64_t>(hdr->time);
                me.absBeat = blockStartBeat + static_cast<double>(hdr->time) * bps;
                me.status = mev->data[0];
                me.data1 = mev->data[1];
                me.data2 = mev->data[2];
                inMidiScratch_[static_cast<size_t>(numInMidi++)] = me;
            }
        }
    }

    // 3. Process audio + MIDI through PreviewEngine.
    const float* inL = nullptr;
    const float* inR = nullptr;
    float* outL = nullptr;
    float* outR = nullptr;
    if (proc->audio_inputs_count > 0 && proc->audio_inputs && proc->audio_inputs[0].data32) {
        inL = proc->audio_inputs[0].data32[0];
        inR = (proc->audio_inputs[0].channel_count > 1) ? proc->audio_inputs[0].data32[1] : inL;
    }
    if (proc->audio_outputs_count > 0 && proc->audio_outputs && proc->audio_outputs[0].data32) {
        outL = proc->audio_outputs[0].data32[0];
        outR = (proc->audio_outputs[0].channel_count > 1) ? proc->audio_outputs[0].data32[1] : outL;
    }

    int numOutMidi = 0;
    engine_.processBlock(tInfo,
                         inL, inR, outL, outR,
                         static_cast<int>(proc->frames_count),
                         inMidiScratch_.data(), numInMidi,
                         outMidiScratch_.data(), static_cast<int>(outMidiScratch_.size()),
                         numOutMidi);

    // 3b. Sync transport/loop state back to host params on change only.
    {
        auto syncParamIfChanged = [&](clap_id id, double newVal) {
            const double prev = paramValues_[id].exchange(newVal, std::memory_order_relaxed);
            if (prev != newVal) {
                emitParamEvent(id, newVal, proc->out_events);
            }
        };
        syncParamIfChanged(kParamLoopPlaying, engine_.isLoopPlaying() ? 1.0 : 0.0);
        syncParamIfChanged(kParamPreviewActive, engine_.isActive() ? 1.0 : 0.0);
        if (engine_.isActive()) {
            syncParamIfChanged(kParamDivision, static_cast<double>(engine_.activeStep()));
        }
    }

    // 4. Maybe pin & dispatch zero-copy background exports (after processBlock captures current state).
    maybeStartPendingExports();

    // 5. Emit outgoing CLAP note / MIDI events (clamped to valid sample offset order).
    if (proc->out_events && proc->out_events->try_push && numOutMidi > 0) {
        const uint32_t maxOffset = (proc->frames_count > 0) ? (proc->frames_count - 1) : 0;
        for (int i = 0; i < numOutMidi; ++i) {
            const MidiEvent& me = outMidiScratch_[static_cast<size_t>(i)];
            const int64_t rel = me.absFrame - blockStartFrame;
            const uint32_t timeOffset = static_cast<uint32_t>(std::clamp<int64_t>(rel, 0, maxOffset));

            if (me.isNoteOn() || me.isNoteOff()) {
                clap_event_note_t nev{};
                nev.header.size = sizeof(nev);
                nev.header.time = timeOffset;
                nev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                nev.header.type = static_cast<uint16_t>(me.isNoteOn() ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF);
                nev.header.flags = 0;
                nev.note_id = -1;
                nev.port_index = 0;
                nev.channel = static_cast<int16_t>(me.channel());
                nev.key = static_cast<int16_t>(me.data1 & 0x7Fu);
                nev.velocity = me.isNoteOn() ? (static_cast<double>(me.data2) / 127.0) : 0.0;
                proc->out_events->try_push(proc->out_events, &nev.header);
            } else {
                clap_event_midi_t mev{};
                mev.header.size = sizeof(mev);
                mev.header.time = timeOffset;
                mev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                mev.header.type = CLAP_EVENT_MIDI;
                mev.header.flags = 0;
                mev.port_index = 0;
                mev.data[0] = me.status;
                mev.data[1] = me.data1;
                mev.data[2] = me.data2;
                proc->out_events->try_push(proc->out_events, &mev.header);
            }
        }
    }

    // 5. Publish waveform/MIDI scope snapshot at ~60 Hz (and on preview toggle).
    publishScopeIfDue(proc->frames_count, false);
    return CLAP_PROCESS_CONTINUE;
}

bool RetroCapPlugin::stateSave(const clap_ostream_t* stream) const noexcept {
    if (!stream || !stream->write) {
        return false;
    }
    char json[512];
    std::snprintf(
        json, sizeof(json),
        "{\"version\":1,"
        "\"division\":%.0f,"
        "\"beats\":%.0f,"
        "\"shiftBeats\":%.6f,"
        "\"previewMode\":%.0f,"
        "\"thru\":%.0f,"
        "\"snapMode\":%.0f,"
        "\"lengthMode\":%.0f,"
        "\"crossfadeMs\":%.3f,"
        "\"latencyCompMs\":%.3f,"
        "\"bufferSeconds\":%.0f,"
        "\"latchMode\":%.0f,"
        "\"bitwigBridge\":%.0f}",
        paramValues_[kParamDivision].load(std::memory_order_relaxed),
        paramValues_[kParamBeats].load(std::memory_order_relaxed),
        paramValues_[kParamShiftBeats].load(std::memory_order_relaxed),
        paramValues_[kParamPreviewMode].load(std::memory_order_relaxed),
        paramValues_[kParamThru].load(std::memory_order_relaxed),
        paramValues_[kParamSnapMode].load(std::memory_order_relaxed),
        paramValues_[kParamLengthMode].load(std::memory_order_relaxed),
        paramValues_[kParamCrossfadeMs].load(std::memory_order_relaxed),
        paramValues_[kParamLatencyCompMs].load(std::memory_order_relaxed),
        paramValues_[kParamBufferSeconds].load(std::memory_order_relaxed),
        paramValues_[kParamLatchMode].load(std::memory_order_relaxed),
        paramValues_[kParamBitwigBridge].load(std::memory_order_relaxed));
    return writeAll(stream, std::string(json));
}

bool RetroCapPlugin::stateLoad(const clap_istream_t* stream) noexcept {
    if (!stream || !stream->read) {
        return false;
    }
    std::string json;
    if (!readAll(stream, json) || json.empty()) {
        return false;
    }

    auto loadKey = [&](const char* key, clap_id id) {
        double val = 0.0;
        if (extractJsonNumber(json, key, val)) {
            paramValues_[id].store(clampParamValue(id, val), std::memory_order_relaxed);
        }
    };

    loadKey("division", kParamDivision);
    loadKey("beats", kParamBeats);
    loadKey("shiftBeats", kParamShiftBeats);
    loadKey("previewMode", kParamPreviewMode);
    loadKey("thru", kParamThru);
    loadKey("snapMode", kParamSnapMode);
    loadKey("lengthMode", kParamLengthMode);
    loadKey("crossfadeMs", kParamCrossfadeMs);
    loadKey("latencyCompMs", kParamLatencyCompMs);
    loadKey("bufferSeconds", kParamBufferSeconds);
    loadKey("latchMode", kParamLatchMode);
    paramValues_[kParamBitwigBridge].store(0.0, std::memory_order_relaxed);
    loadKey("bitwigBridge", kParamBitwigBridge);

    // Explicitly suppress phantom captures on project reload.
    paramValues_[kParamPreviewActive].store(0.0, std::memory_order_relaxed);
    paramValues_[kParamLoopPlaying].store(0.0, std::memory_order_relaxed);
    paramValues_[kParamCommitTrigger].store(0.0, std::memory_order_relaxed);
    if (engine_.isActive()) {
        engine_.cancelPreview();
    }
    syncEngineParams();
    syncBridgeOnMainThread();

    if (hostParams_ && hostParams_->rescan) {
        hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES);
    }
    return true;
}

} // namespace retrocap
