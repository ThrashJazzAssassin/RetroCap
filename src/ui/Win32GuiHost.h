#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "clap/ext/gui.h"
#include "dsp/LogScope.h"
#include "ui/D2DRenderer.h"

#include <cstdint>

namespace retrocap {

class RetroCapPlugin;

class Win32GuiHost {
public:
    static constexpr uint32_t kDefaultWidth = 960;
    static constexpr uint32_t kDefaultHeight = 260;
    static constexpr uint32_t kMinWidth = 740;
    static constexpr uint32_t kMinHeight = 180;

    explicit Win32GuiHost(RetroCapPlugin* plugin);
    ~Win32GuiHost();

    bool isApiSupported(const char* api, bool isFloating) const noexcept;
    bool getPreferredApi(const char** api, bool* isFloating) const noexcept;
    bool create(const char* api, bool isFloating) noexcept;
    void destroy() noexcept;
    bool setScale(double scale) noexcept;
    bool getSize(uint32_t* width, uint32_t* height) const noexcept;
    bool canResize() const noexcept { return true; }
    bool getResizeHints(clap_gui_resize_hints_t* hints) const noexcept;
    bool adjustSize(uint32_t* width, uint32_t* height) const noexcept;
    bool setSize(uint32_t width, uint32_t height) noexcept;
    bool setParent(const clap_window_t* window) noexcept;
    bool show() noexcept;
    bool hide() noexcept;

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void onPaint() noexcept;
    void onMouseDown(float dipX, float dipY, bool rightButton) noexcept;
    void onMouseMove(float dipX, float dipY) noexcept;
    void onMouseUp() noexcept;
    void onMouseWheel(float dipX, float dipY, int delta) noexcept;
    void onDoubleClick(float dipX, float dipY) noexcept;
    void tryLaunchOsDrag() noexcept;
    void setDragFeedback(DragUiState state, int64_t durationMs) noexcept;
    bool ensureWindowClass() noexcept;

    RetroCapPlugin* plugin_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT_PTR timerId_ = 0;
    D2DRenderer renderer_{};
    LogScopeSnapshot cachedScope_{};

    uint32_t width_ = kDefaultWidth;
    uint32_t height_ = kDefaultHeight;
    float dpiScale_ = 1.0f;

    UiHitZone hoverZone_ = UiHitZone::None;
    bool draggingMain_ = false;
    bool dragStartedFromIdle_ = false;
    bool draggingShift_ = false;
    bool draggingBeats_ = false;
    bool draggingExport_ = false;
    bool dragThresholdMet_ = false;
    bool dragExportLaunched_ = false;
    uint64_t pendingDragSeq_ = 0;
    uint64_t pendingClickSeq_ = 0;
    float dragStartX_ = 0.0f;
    float dragStartY_ = 0.0f;
    double dragStartShiftBeats_ = 0.0;
    int dragLastStep_ = -1;
    DragUiState dragUiState_ = DragUiState::Idle;
    int64_t dragFeedbackUntilMs_ = 0;
};

} // namespace retrocap
