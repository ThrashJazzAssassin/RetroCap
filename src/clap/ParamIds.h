#pragma once

#include "clap/ext/params.h"
#include "dsp/RepeatLadder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace retrocap {

enum ParamId : clap_id {
    kParamPreviewActive = 0,
    kParamDivision = 1,
    kParamBeats = 2,
    kParamShiftBeats = 3,
    kParamPreviewMode = 4,
    kParamThru = 5,
    kParamSnapMode = 6,
    kParamLengthMode = 7,
    kParamCrossfadeMs = 8,
    kParamLatencyCompMs = 9,
    kParamBufferSeconds = 10,
    kParamLatchMode = 11,
    kParamCommitTrigger = 12,
    kParamLoopPlaying = 13,
    kParamBitwigBridge = 14,
    kParamCount = 15
};

struct ParamMeta {
    clap_id id;
    const char* name;
    const char* module;
    uint32_t flags;
    double minValue;
    double maxValue;
    double defaultValue;
};

inline const std::array<ParamMeta, kParamCount>& paramMetadataTable() noexcept {
    static const std::array<ParamMeta, kParamCount> kTable = {{
        { kParamPreviewActive, "Preview Active", "Transport",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          0.0, 1.0, 0.0 },
        { kParamDivision, "Division", "Loop",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          0.0, static_cast<double>(kNumLadderSteps - 1), static_cast<double>(kStep4Bars) },
        { kParamBeats, "Beats", "Loop",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          1.0, 8.0, static_cast<double>(kDefaultBeatsMultiplier) },
        { kParamShiftBeats, "Shift Beats", "Loop",
          CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          -256.0, 16.0, 0.0 },
        { kParamPreviewMode, "Preview Mode", "Routing",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          0.0, 3.0, 0.0 },
        { kParamThru, "Thru", "Routing",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          0.0, 1.0, 0.0 },
        { kParamSnapMode, "Snap Mode", "Loop",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 2.0, 0.0 },
        { kParamLengthMode, "Length Mode", "Loop",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 3.0, 0.0 },
        { kParamCrossfadeMs, "Crossfade ms", "Loop",
          CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 500.0, 15.0 },
        { kParamLatencyCompMs, "Latency Comp ms", "Settings",
          CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 200.0, 0.0 },
        { kParamBufferSeconds, "Buffer Seconds", "Settings",
          CLAP_PARAM_IS_STEPPED,
          64.0, 272.0, 176.0 },
        { kParamLatchMode, "Latch Mode", "Transport",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 1.0, 1.0 },
        { kParamCommitTrigger, "Commit Trigger", "Bitwig",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 1.0, 0.0 },
        { kParamLoopPlaying, "Loop Play", "Transport",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_REQUIRES_PROCESS,
          0.0, 1.0, 0.0 },
        { kParamBitwigBridge, "Bitwig Bridge", "Bitwig",
          CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE,
          0.0, 1.0, 0.0 },
    }};
    return kTable;
}

inline const ParamMeta* findParamMeta(clap_id id) noexcept {
    if (id < kParamCount) {
        return &paramMetadataTable()[id];
    }
    return nullptr;
}

inline double clampParamValue(clap_id id, double value) noexcept {
    const ParamMeta* meta = findParamMeta(id);
    if (!meta) {
        return value;
    }
    const double clamped = std::clamp(value, meta->minValue, meta->maxValue);
    if ((meta->flags & CLAP_PARAM_IS_STEPPED) != 0) {
        return std::round(clamped);
    }
    return clamped;
}

inline bool formatParamValue(clap_id id, double value, char* buf, uint32_t cap) noexcept {
    if (!buf || cap == 0) {
        return false;
    }
    const double v = clampParamValue(id, value);
    switch (id) {
        case kParamPreviewActive:
        case kParamThru:
        case kParamCommitTrigger:
        case kParamBitwigBridge:
            std::snprintf(buf, cap, "%s", (v >= 0.5) ? "On" : "Off");
            return true;
        case kParamDivision:
            std::snprintf(buf, cap, "%s", stepLabel(static_cast<int>(v)));
            return true;
        case kParamBeats:
            std::snprintf(buf, cap, "%d bt", static_cast<int>(v));
            return true;
        case kParamShiftBeats:
            std::snprintf(buf, cap, "%+.2f bt", v);
            return true;
        case kParamPreviewMode: {
            static constexpr const char* kModes[4] = { "Auto", "Audio", "MIDI", "Both" };
            std::snprintf(buf, cap, "%s", kModes[std::clamp(static_cast<int>(v), 0, 3)]);
            return true;
        }
        case kParamSnapMode: {
            static constexpr const char* kSnaps[3] = { "Off", "Beat", "Bar" };
            std::snprintf(buf, cap, "%s", kSnaps[std::clamp(static_cast<int>(v), 0, 2)]);
            return true;
        }
        case kParamLengthMode: {
            static constexpr const char* kLenModes[4] = { "Sync", "Grid", "End", "Now" };
            std::snprintf(buf, cap, "%s", kLenModes[std::clamp(static_cast<int>(v), 0, 3)]);
            return true;
        }
        case kParamCrossfadeMs:
        case kParamLatencyCompMs:
            std::snprintf(buf, cap, "%.1f ms", v);
            return true;
        case kParamBufferSeconds:
            std::snprintf(buf, cap, "%d s", static_cast<int>(v));
            return true;
        case kParamLatchMode:
            std::snprintf(buf, cap, "%s", (v >= 0.5) ? "Latch" : "Hold");
            return true;
        case kParamLoopPlaying:
            std::snprintf(buf, cap, "%s", (v >= 0.5) ? "Play" : "Pause");
            return true;
        default:
            return false;
    }
}

inline bool parseParamText(clap_id id, const char* text, double& outValue) noexcept {
    if (!text) {
        return false;
    }
    const ParamMeta* meta = findParamMeta(id);
    if (!meta) {
        return false;
    }
    char* end = nullptr;
    const double parsed = std::strtod(text, &end);
    if (end != text) {
        outValue = clampParamValue(id, parsed);
        return true;
    }
    return false;
}

} // namespace retrocap
