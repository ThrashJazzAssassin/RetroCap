#include "io/CaptureExporter.h"

#include "dsp/MusicalTime.h"
#include "io/MidiFileWriter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace retrocap {

namespace {

std::string getEnvVar(const char* name) {
#if defined(_WIN32)
    char* val = nullptr;
    size_t len = 0;
    if (_dupenv_s(&val, &len, name) == 0 && val != nullptr) {
        std::string out(val);
        std::free(val);
        return out;
    }
    return {};
#else
    const char* val = std::getenv(name);
    return (val && val[0]) ? std::string(val) : std::string{};
#endif
}

int64_t currentEpochMs() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

} // namespace

CaptureExporter::~CaptureExporter() {
    stop();
}

std::string CaptureExporter::defaultExportDirectory() {
#if defined(_WIN32)
    const std::string localAppData = getEnvVar("LOCALAPPDATA");
    if (!localAppData.empty()) {
        return (std::filesystem::path(localAppData) / "RetroCap" / "captures").string();
    }
#else
    const std::string xdgData = getEnvVar("XDG_DATA_HOME");
    if (!xdgData.empty()) {
        return (std::filesystem::path(xdgData) / "RetroCap" / "captures").string();
    }
    const std::string home = getEnvVar("HOME");
    if (!home.empty()) {
        return (std::filesystem::path(home) / ".local" / "share" / "RetroCap" / "captures").string();
    }
#endif
    return (std::filesystem::temp_directory_path() / "RetroCap" / "captures").string();
}

ExportResult CaptureExporter::runJobSync(const ExportJob& job, const std::string& exportDir) {
    ExportResult res{};
    res.commitId = job.commitId;
    res.bpm = (job.bpm > 1.0) ? job.bpm : 120.0;
    res.timeSigNum = (job.timeSigNum > 0) ? job.timeSigNum : 4;
    res.timeSigDen = (job.timeSigDen > 0) ? job.timeSigDen : 4;
    res.hostPlaying = job.hostPlaying;
    res.hostBeat = job.hostBeat;
    res.step = job.bounds.step;

    if (!job.bounds.valid || job.bounds.loopLengthFrames <= 0) {
        res.error = "Invalid capture bounds for export";
        return res;
    }

    if (!job.exportAudio && !job.exportMidi) {
        res.error = "Neither audio nor MIDI export requested";
        return res;
    }

    const double safeSr = (job.sampleRate > 1.0) ? job.sampleRate : 48000.0;
    const double safeBarBeats = (job.barBeats > 0.0) ? job.barBeats : barLengthBeats(res.timeSigNum, res.timeSigDen);
    const int64_t loopStart = job.bounds.loopStartFrame;
    const int64_t loopLen = job.bounds.loopLengthFrames;
    const int64_t loopEnd = loopStart + loopLen;

    const bool hasRingData = (job.audioRing != nullptr && job.audioRing->validFrames() > 0);
    int64_t exportStart = loopStart;
    int64_t exportEnd = loopEnd;

    switch (job.marginMode) {
        case ExportMarginMode::Full:
            if (hasRingData) {
                exportStart = std::min(job.audioRing->oldestFrame(), loopStart);
                exportEnd = std::max(job.audioRing->writeFrame(), loopEnd);
            }
            break;
        case ExportMarginMode::Margin4Bars: {
            const int64_t marginFrames = std::max<int64_t>(
                1,
                static_cast<int64_t>(std::llround(beatsToSamples(4.0 * safeBarBeats, res.bpm, safeSr))));
            exportStart = loopStart - marginFrames;
            exportEnd = loopEnd + marginFrames;
            if (hasRingData) {
                exportStart = std::max(exportStart, job.audioRing->oldestFrame());
                exportEnd = std::min(exportEnd, job.audioRing->writeFrame());
                exportStart = std::min(exportStart, loopStart);
                exportEnd = std::max(exportEnd, loopEnd);
            }
            break;
        }
        case ExportMarginMode::LoopOnly:
        default:
            exportStart = loopStart;
            exportEnd = loopEnd;
            break;
    }

    const int64_t exportNumFrames = std::max<int64_t>(1, exportEnd - exportStart);
    const int64_t loopStartOffsetFrames = std::clamp<int64_t>(loopStart - exportStart, 0, exportNumFrames - 1);

    res.loopStartBeats = samplesToBeats(static_cast<double>(loopStartOffsetFrames), res.bpm, safeSr);
    res.loopLengthBeats = samplesToBeats(static_cast<double>(loopLen), res.bpm, safeSr);
    res.playStartOffsetBeats = job.bounds.playStartOffsetBeats;
    res.playStartBeats = res.loopStartBeats + res.playStartOffsetBeats;

    const std::string targetDir = exportDir.empty() ? defaultExportDirectory() : exportDir;
    std::error_code ec;
    std::filesystem::create_directories(targetDir, ec);
    if (ec) {
        res.error = "Failed to create export directory: " + ec.message();
        return res;
    }

    char baseName[64];
    std::snprintf(baseName, sizeof(baseName), "retrocap_%lld_%llu",
                  static_cast<long long>(currentEpochMs()),
                  static_cast<unsigned long long>(job.commitId));
    const std::filesystem::path basePath = std::filesystem::path(targetDir) / baseName;

    std::string ioErr;
    if (job.exportAudio) {
        if (!job.audioRing) {
            res.error = "Audio ring pointer is null";
            return res;
        }
        WavWriteParams wp{};
        wp.filePath = basePath.string() + ".wav";
        wp.sampleRate = safeSr;
        wp.bpm = res.bpm;
        wp.timeSigNum = res.timeSigNum;
        wp.timeSigDen = res.timeSigDen;
        wp.format = job.wavFormat;
        wp.exportStartFrame = exportStart;
        wp.exportNumFrames = exportNumFrames;
        wp.loopStartOffsetFrames = loopStartOffsetFrames;
        wp.loopLengthFrames = loopLen;

        if (!writeWavFromRing(wp, *job.audioRing, &ioErr)) {
            res.error = ioErr;
            return res;
        }
        res.audioPath = wp.filePath;
        res.hasAudio = true;
    }

    if (job.exportMidi) {
        if (!job.midiRing) {
            res.error = "MIDI ring pointer is null";
            return res;
        }
        MidiWriteParams mp{};
        mp.filePath = basePath.string() + ".mid";
        mp.sampleRate = safeSr;
        mp.bpm = res.bpm;
        mp.timeSigNum = res.timeSigNum;
        mp.timeSigDen = res.timeSigDen;
        mp.exportStartFrame = exportStart;
        mp.exportNumFrames = exportNumFrames;
        mp.ppqn = 960;

        if (!writeMidiFromRing(mp, *job.midiRing, &ioErr)) {
            res.error = ioErr;
            return res;
        }
        res.midiPath = mp.filePath;
        res.hasMidi = true;
    }

    res.success = true;
    return res;
}

void CaptureExporter::start(const std::string& exportDir,
                            std::function<void()> onUnpinRequired,
                            std::function<void(const ExportResult&)> onComplete) {
    stop();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        exportDir_ = exportDir.empty() ? defaultExportDirectory() : exportDir;
        onUnpinRequired_ = std::move(onUnpinRequired);
        onComplete_ = std::move(onComplete);
    }
    busy_.store(false, std::memory_order_release);
    jobInFlight_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&CaptureExporter::workerLoop, this);
}

void CaptureExporter::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        if (worker_.joinable()) {
            worker_.join();
        }
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    busy_.store(false, std::memory_order_release);
    jobInFlight_.store(false, std::memory_order_release);
}

void CaptureExporter::waitForIdle() {
    while (running_.load(std::memory_order_acquire) &&
           (busy_.load(std::memory_order_acquire) || jobInFlight_.load(std::memory_order_acquire))) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

bool CaptureExporter::submitFromAudioThread(const ExportJob& job) noexcept {
    if (!running_.load(std::memory_order_acquire)) {
        return false;
    }
    if (!queue_.push(job)) {
        return false;
    }
    busy_.store(true, std::memory_order_release);
    return true;
}

void CaptureExporter::workerLoop() {
    for (;;) {
        ExportJob job{};
        if (queue_.pop(job)) {
            jobInFlight_.store(true, std::memory_order_release);

            std::string dir;
            std::function<void()> unpinCb;
            std::function<void(const ExportResult&)> doneCb;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                dir = exportDir_;
                unpinCb = onUnpinRequired_;
                doneCb = onComplete_;
            }

            const ExportResult result = runJobSync(job, dir);

            // Signal audio thread to unpin immediately after ring reads finish (before IPC).
            if (unpinCb) {
                unpinCb();
            }
            if (doneCb) {
                doneCb(result);
            }

            jobInFlight_.store(false, std::memory_order_release);
            // If queue appears empty after popping, clear busy flag.
            ExportJob probe{};
            if (!queue_.pop(probe)) {
                busy_.store(false, std::memory_order_release);
            } else {
                // Re-run probed job immediately in next cycle.
                jobInFlight_.store(true, std::memory_order_release);
                const ExportResult nextRes = runJobSync(probe, dir);
                if (unpinCb) {
                    unpinCb();
                }
                if (doneCb) {
                    doneCb(nextRes);
                }
                jobInFlight_.store(false, std::memory_order_release);
                busy_.store(false, std::memory_order_release);
            }
            continue;
        }

        if (!running_.load(std::memory_order_acquire)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} // namespace retrocap
