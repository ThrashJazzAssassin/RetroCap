#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include "clap/RetroCapPlugin.h"
#include "dsp/LogScope.h"
#include "ui/OsFileDrag.h"
#include "ui/UiLayout.h"

namespace retrocap {

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer();

    bool initialize() noexcept;
    void shutdown() noexcept;
    void discardTarget() noexcept;

    void resize(uint32_t pixelW, uint32_t pixelH) noexcept;
    void render(HWND hwnd,
                const LogScopeSnapshot& scope,
                const TrackBadgeInfo& track,
                float dpiScale,
                UiHitZone hoverZone,
                DragUiState dragState) noexcept;

    static UiLayout computeLayout(float dipW, float dipH, bool showBitwigCommit = false) noexcept;
    static UiHitZone hitTest(const UiLayout& layout, float dipX, float dipY) noexcept;
    static int beatsSliderValueAtX(const UiLayout& layout, float dipX) noexcept;

private:
    bool ensureTarget(HWND hwnd) noexcept;
    void drawPill(const D2D1_RECT_F& rect,
                  const wchar_t* label,
                  bool active,
                  bool hovered,
                  D2D1_COLOR_F activeColor) noexcept;
    void drawDragExportPill(const D2D1_RECT_F& rect,
                            DragUiState dragState,
                            bool hasLoop,
                            bool hovered) noexcept;
    void drawPlayPausePill(const D2D1_RECT_F& rect,
                           bool previewActive,
                           bool loopPlaying,
                           bool hovered) noexcept;
    void drawBeatsSlider(const D2D1_RECT_F& rect,
                         int beatsValue,
                         bool hovered) noexcept;

    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    ID2D1HwndRenderTarget* target_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    IDWriteTextFormat* titleFmt_ = nullptr;
    IDWriteTextFormat* pillFmt_ = nullptr;
    IDWriteTextFormat* axisFmt_ = nullptr;
};

} // namespace retrocap
