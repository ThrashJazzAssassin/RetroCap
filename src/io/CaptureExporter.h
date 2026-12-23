#pragma once

#include "dsp/AudioRingBuffer.h"
#include "dsp/MidiRingBuffer.h"
#include "dsp/PreviewEngine.h"
#include "dsp/SpscQueue.h"
#include "io/WavWriter.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace retrocap {

enum class ExportMarginMode : int {
    Full = 0,
    Margin4Bars = 1,
    LoopOnly = 2
};

enum class ExportPurpose : uint8_t {
    DragDrop = 0,
    BitwigCommit = 1
};

// POD-friendly job struct so audio-thread submission is strictly zero-allocation.
struct ExportJob {
    const AudioRingBuffer* audioRing = nullptr;
    const MidiRingBuffer* midiRing = nullptr;
    CaptureExportBounds bounds{};
    double sampleRate = 48000.0;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    double barBeats = 4.0;
    bool exportAudio = false;
    bool exportMidi = false;
    ExportMarginMode marginMode = ExportMarginMode::Full;
    WavFormat wavFormat = WavFormat::Float32;
    ExportPurpose purpose = ExportPurpose::BitwigCommit;
    double crossfadeMs = 0.0;
    int beatsMultiplier = kDefaultBeatsMultiplier;
    bool rotateToDownbeat = false;
    bool hostPlaying = false;
    double hostBeat = 0.0;
    uint64_t commitId = 0;
};

struct ExportResult {
    bool success = false;
    ExportPurpose purpose = ExportPurpose::BitwigCommit;
    uint64_t commitId = 0;
    std::string audioPath;
    std::string midiPath;
    bool hasAudio = false;
    bool hasMidi = false;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    double loopStartBeats = 0.0;
    double loopLengthBeats = 0.0;
    double playStartBeats = 0.0;
    double playStartOffsetBeats = 0.0;
    bool hostPlaying = false;
    double hostBeat = 0.0;
    int step = kStep4Bars;
    std::string error;
};

class CaptureExporter {
public:
    CaptureExporter() = default;
    ~CaptureExporter();

    CaptureExporter(const CaptureExporter&) = delete;
    CaptureExporter& operator=(const CaptureExporter&) = delete;

    static std::string defaultExportDirectory();
    static ExportResult runJobSync(const ExportJob& job, const std::string& exportDir);

    void start(const std::string& exportDir,
               std::function<void()> onUnpinRequired,
               std::function<void(const ExportResult&)> onComplete);
    void stop();
    void waitForIdle();

    // Wait-free RT-safe submission. Returns false if the queue is full or exporter isn't running.
    bool submitFromAudioThread(const ExportJob& job) noexcept;

    bool isBusy() const noexcept { return busy_.load(std::memory_order_acquire); }
    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }

private:
    void workerLoop();

    SpscQueue<ExportJob, 8> queue_{};
    std::atomic<bool> running_{ false };
    std::atomic<bool> busy_{ false };
    std::atomic<bool> jobInFlight_{ false };

    std::string exportDir_;
    std::function<void()> onUnpinRequired_;
    std::function<void(const ExportResult&)> onComplete_;

    std::thread worker_;
    std::mutex stateMutex_;
};

} // namespace retrocap
