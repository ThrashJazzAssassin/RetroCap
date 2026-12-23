#pragma once

#include "clap/RetroCapPlugin.h"
#include "dsp/LogScope.h"
#include "ui/OsFileDrag.h"
#include "ui/UiLayout.h"

#include <cstdint>

struct _XDisplay;
struct _cairo;
struct _cairo_surface;

namespace retrocap {

class CairoRenderer {
public:
    CairoRenderer() = default;
    ~CairoRenderer();

    bool attach(_XDisplay* display, unsigned long window, uint32_t width, uint32_t height) noexcept;
    void resize(uint32_t width, uint32_t height) noexcept;
    void shutdown() noexcept;

    void render(const LogScopeSnapshot& scope,
                const TrackBadgeInfo& track,
                float dpiScale,
                UiHitZone hoverZone,
                DragUiState dragState) noexcept;

private:
    struct Rgba {
        double r;
        double g;
        double b;
        double a;
    };

    void drawPill(const UiRect& rect,
                  const char* label,
                  bool active,
                  bool hovered,
                  Rgba activeColor) noexcept;
    void drawDragExportPill(const UiRect& rect,
                            DragUiState dragState,
                            bool hasLoop,
                            bool hovered) noexcept;
    void drawPlayPausePill(const UiRect& rect,
                           bool previewActive,
                           bool loopPlaying,
                           bool hovered) noexcept;
    void drawBeatsSlider(const UiRect& rect,
                         int beatsValue,
                         bool hovered) noexcept;

    _cairo_surface* surface_ = nullptr;
    _cairo* cr_ = nullptr;
    uint32_t width_ = 860;
    uint32_t height_ = 260;
};

} // namespace retrocap
