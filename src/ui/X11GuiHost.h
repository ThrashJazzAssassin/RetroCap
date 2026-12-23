#pragma once

#include "clap/ext/gui.h"
#include "clap/ext/posix-fd-support.h"
#include "clap/ext/timer-support.h"
#include "dsp/LogScope.h"
#include "ui/CairoRenderer.h"

#include <cstdint>

struct _XDisplay;

namespace retrocap {

class RetroCapPlugin;

class X11GuiHost {
public:
    static constexpr uint32_t kDefaultWidth = 960;
    static constexpr uint32_t kDefaultHeight = 260;
    static constexpr uint32_t kMinWidth = 740;
    static constexpr uint32_t kMinHeight = 180;

    explicit X11GuiHost(RetroCapPlugin* plugin);
    ~X11GuiHost();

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

    void onFd(int fd, clap_posix_fd_flags_t flags) noexcept;
    void onTimer(clap_id timerId) noexcept;

private:
    void pumpEvents() noexcept;
    void renderNow() noexcept;
    void onMouseDown(float dipX, float dipY, bool rightButton, unsigned long timeMs) noexcept;
    void onMouseMove(float dipX, float dipY) noexcept;
    void onMouseUp() noexcept;
    void onDoubleClick(float dipX, float dipY) noexcept;
    void onMouseWheel(float dipX, float dipY, int delta) noexcept;
    void tryLaunchOsDrag() noexcept;
    void setDragFeedback(DragUiState state, int64_t durationMs) noexcept;

    RetroCapPlugin* plugin_ = nullptr;
    _XDisplay* display_ = nullptr;
    unsigned long window_ = 0;
    int x11Fd_ = -1;
    bool fdRegistered_ = false;
    clap_id timerId_ = CLAP_INVALID_ID;
    bool timerRegistered_ = false;
    bool visible_ = false;

    CairoRenderer renderer_{};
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

    unsigned long lastClickTimeMs_ = 0;
    float lastClickX_ = 0.0f;
    float lastClickY_ = 0.0f;
};

} // namespace retrocap
