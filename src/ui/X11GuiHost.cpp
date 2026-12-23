#include "ui/X11GuiHost.h"

#include "clap/ParamIds.h"
#include "clap/RetroCapPlugin.h"
#include "ui/LogAxis.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#include <X11/Xlib.h>

#undef None
#undef Success
#undef Status
#undef Above
#undef Below
#undef Always

namespace retrocap {

namespace {

int64_t guiNowMs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

} // namespace

X11GuiHost::X11GuiHost(RetroCapPlugin* plugin)
    : plugin_(plugin) {}

X11GuiHost::~X11GuiHost() {
    destroy();
}

bool X11GuiHost::isApiSupported(const char* api, bool isFloating) const noexcept {
    if (isFloating || !api) {
        return false;
    }
    return std::strcmp(api, CLAP_WINDOW_API_X11) == 0;
}

bool X11GuiHost::getPreferredApi(const char** api, bool* isFloating) const noexcept {
    if (api) {
        *api = CLAP_WINDOW_API_X11;
    }
    if (isFloating) {
        *isFloating = false;
    }
    return true;
}

bool X11GuiHost::create(const char* api, bool isFloating) noexcept {
    if (!isApiSupported(api, isFloating)) {
        return false;
    }
    if (display_ && window_) {
        return true;
    }

    display_ = XOpenDisplay(nullptr);
    if (!display_) {
        return false;
    }

    const int screen = DefaultScreen(display_);
    const Window root = RootWindow(display_, screen);
    const Window win = XCreateSimpleWindow(
        display_,
        root,
        0, 0,
        width_, height_,
        0,
        0,
        0x16181D);
    if (!win) {
        XCloseDisplay(display_);
        display_ = nullptr;
        return false;
    }

    window_ = static_cast<unsigned long>(win);
    XSelectInput(display_, win,
                 ExposureMask |
                 StructureNotifyMask |
                 ButtonPressMask |
                 ButtonReleaseMask |
                 PointerMotionMask |
                 LeaveWindowMask);

    if (!renderer_.attach(display_, window_, width_, height_)) {
        XDestroyWindow(display_, win);
        window_ = 0;
        XCloseDisplay(display_);
        display_ = nullptr;
        return false;
    }

    x11Fd_ = ConnectionNumber(display_);
    if (plugin_ && plugin_->hostPosixFd() && plugin_->hostPosixFd()->register_fd && x11Fd_ >= 0) {
        fdRegistered_ = plugin_->hostPosixFd()->register_fd(
            plugin_->host(), x11Fd_, CLAP_POSIX_FD_READ | CLAP_POSIX_FD_ERROR);
    }

    cachedScope_ = plugin_->latestScope();
    XFlush(display_);
    return true;
}

void X11GuiHost::destroy() noexcept {
    if (timerRegistered_ && plugin_ && plugin_->hostTimer() && plugin_->hostTimer()->unregister_timer) {
        plugin_->hostTimer()->unregister_timer(plugin_->host(), timerId_);
    }
    timerRegistered_ = false;
    timerId_ = CLAP_INVALID_ID;

    if (fdRegistered_ && plugin_ && plugin_->hostPosixFd() && plugin_->hostPosixFd()->unregister_fd) {
        plugin_->hostPosixFd()->unregister_fd(plugin_->host(), x11Fd_);
    }
    fdRegistered_ = false;
    x11Fd_ = -1;

    renderer_.shutdown();

    if (display_) {
        if (window_) {
            XDestroyWindow(display_, static_cast<Window>(window_));
            window_ = 0;
        }
        XCloseDisplay(display_);
        display_ = nullptr;
    }

    visible_ = false;
    draggingMain_ = false;
    dragStartedFromIdle_ = false;
    draggingShift_ = false;
    draggingBeats_ = false;
    draggingExport_ = false;
    dragThresholdMet_ = false;
    dragExportLaunched_ = false;
    pendingDragSeq_ = 0;
    pendingClickSeq_ = 0;
    dragUiState_ = DragUiState::Idle;
    dragFeedbackUntilMs_ = 0;
    dragLastStep_ = -1;
}

bool X11GuiHost::setScale(double scale) noexcept {
    if (scale > 0.25 && scale <= 4.0) {
        dpiScale_ = static_cast<float>(scale);
        renderNow();
        return true;
    }
    return false;
}

bool X11GuiHost::getSize(uint32_t* width, uint32_t* height) const noexcept {
    if (width) *width = width_;
    if (height) *height = height_;
    return true;
}

bool X11GuiHost::getResizeHints(clap_gui_resize_hints_t* hints) const noexcept {
    if (!hints) {
        return false;
    }
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = false;
    hints->aspect_ratio_width = 0;
    hints->aspect_ratio_height = 0;
    return true;
}

bool X11GuiHost::adjustSize(uint32_t* width, uint32_t* height) const noexcept {
    if (width) *width = std::max(kMinWidth, *width);
    if (height) *height = std::max(kMinHeight, *height);
    return true;
}

bool X11GuiHost::setSize(uint32_t width, uint32_t height) noexcept {
    width_ = std::max(kMinWidth, width);
    height_ = std::max(kMinHeight, height);
    if (display_ && window_) {
        XResizeWindow(display_, static_cast<Window>(window_), width_, height_);
        renderer_.resize(width_, height_);
        renderNow();
    }
    return true;
}

bool X11GuiHost::setParent(const clap_window_t* window) noexcept {
    if (!display_ || !window_ || !window || !window->x11) {
        return false;
    }
    XReparentWindow(display_, static_cast<Window>(window_), static_cast<Window>(window->x11), 0, 0);
    XFlush(display_);
    return true;
}

bool X11GuiHost::show() noexcept {
    if (!display_ || !window_) {
        return false;
    }
    XMapWindow(display_, static_cast<Window>(window_));
    visible_ = true;

    if (!timerRegistered_ && plugin_ && plugin_->hostTimer() && plugin_->hostTimer()->register_timer) {
        timerRegistered_ = plugin_->hostTimer()->register_timer(plugin_->host(), 16, &timerId_);
    }

    renderNow();
    XFlush(display_);
    return true;
}

bool X11GuiHost::hide() noexcept {
    if (!display_ || !window_) {
        return false;
    }
    if (timerRegistered_ && plugin_ && plugin_->hostTimer() && plugin_->hostTimer()->unregister_timer) {
        plugin_->hostTimer()->unregister_timer(plugin_->host(), timerId_);
        timerRegistered_ = false;
        timerId_ = CLAP_INVALID_ID;
    }
    visible_ = false;
    XUnmapWindow(display_, static_cast<Window>(window_));
    XFlush(display_);
    return true;
}

void X11GuiHost::onFd(int fd, clap_posix_fd_flags_t) noexcept {
    if (fd == x11Fd_) {
        pumpEvents();
    }
}

void X11GuiHost::setDragFeedback(DragUiState state, int64_t durationMs) noexcept {
    dragUiState_ = state;
    dragFeedbackUntilMs_ = (durationMs > 0) ? (guiNowMs() + durationMs) : 0;
    renderNow();
}

void X11GuiHost::tryLaunchOsDrag() noexcept {
    if (!plugin_ || !draggingExport_ || dragExportLaunched_ || pendingDragSeq_ == 0) {
        return;
    }
    ExportResult res{};
    if (!plugin_->tryConsumeDragExport(pendingDragSeq_, res)) {
        return;
    }

    pendingDragSeq_ = 0;
    draggingExport_ = false;
    dragThresholdMet_ = false;
    dragExportLaunched_ = true;

    std::vector<std::string> paths;
    if (res.success) {
        if (res.hasAudio && !res.audioPath.empty()) {
            paths.push_back(res.audioPath);
        }
        if (res.hasMidi && !res.midiPath.empty()) {
            paths.push_back(res.midiPath);
        }
    }

    if (paths.empty()) {
        dragExportLaunched_ = false;
        setDragFeedback(DragUiState::Empty, 900);
        return;
    }

    const FileDragOutcome outcome = startOsFileDragX11(display_, window_, paths);
    dragExportLaunched_ = false;
    if (outcome == FileDragOutcome::Dropped) {
        setDragFeedback(DragUiState::Dropped, 900);
    } else {
        setDragFeedback(DragUiState::Idle, 0);
    }
}

void X11GuiHost::onTimer(clap_id timerId) noexcept {
    if (timerId != timerId_ || !visible_) {
        return;
    }
    pumpEvents();
    if (plugin_) {
        plugin_->consumeScope(cachedScope_);
        if (dragFeedbackUntilMs_ != 0 && guiNowMs() >= dragFeedbackUntilMs_) {
            dragFeedbackUntilMs_ = 0;
            if (!draggingExport_ && pendingClickSeq_ == 0) {
                dragUiState_ = DragUiState::Idle;
            }
        }
        if (draggingExport_ && dragThresholdMet_) {
            tryLaunchOsDrag();
        }
        if (pendingClickSeq_ != 0) {
            ExportResult res{};
            if (plugin_->tryConsumeDragExport(pendingClickSeq_, res)) {
                pendingClickSeq_ = 0;
                const bool hasFiles = res.success && (!res.audioPath.empty() || !res.midiPath.empty());
                setDragFeedback(hasFiles ? DragUiState::Saved : DragUiState::Empty, 900);
            }
        }
    }
    renderNow();
}

void X11GuiHost::renderNow() noexcept {
    if (!display_ || !window_ || !plugin_) {
        return;
    }
    renderer_.render(cachedScope_, plugin_->trackBadge(), dpiScale_, hoverZone_, dragUiState_);
    XFlush(display_);
}

void X11GuiHost::pumpEvents() noexcept {
    if (!display_) {
        return;
    }
    bool needRedraw = false;
    while (XPending(display_) > 0) {
        XEvent ev{};
        XNextEvent(display_, &ev);
        switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) {
                    needRedraw = true;
                }
                break;
            case ConfigureNotify:
                width_ = std::max<uint32_t>(1, static_cast<uint32_t>(ev.xconfigure.width));
                height_ = std::max<uint32_t>(1, static_cast<uint32_t>(ev.xconfigure.height));
                renderer_.resize(width_, height_);
                needRedraw = true;
                break;
            case ButtonPress: {
                const float x = static_cast<float>(ev.xbutton.x) / dpiScale_;
                const float y = static_cast<float>(ev.xbutton.y) / dpiScale_;
                if (ev.xbutton.button == Button1) {
                    onMouseDown(x, y, false, ev.xbutton.time);
                    needRedraw = true;
                } else if (ev.xbutton.button == Button3) {
                    onMouseDown(x, y, true, ev.xbutton.time);
                    needRedraw = true;
                } else if (ev.xbutton.button == Button4) {
                    onMouseWheel(x, y, 120);
                    needRedraw = true;
                } else if (ev.xbutton.button == Button5) {
                    onMouseWheel(x, y, -120);
                    needRedraw = true;
                }
                break;
            }
            case ButtonRelease:
                if (ev.xbutton.button == Button1) {
                    onMouseUp();
                    needRedraw = true;
                }
                break;
            case MotionNotify:
                onMouseMove(static_cast<float>(ev.xmotion.x) / dpiScale_,
                            static_cast<float>(ev.xmotion.y) / dpiScale_);
                needRedraw = true;
                break;
            case LeaveNotify:
                if (!draggingMain_ && !draggingShift_ && !draggingBeats_) {
                    hoverZone_ = UiHitZone::None;
                    needRedraw = true;
                }
                break;
            default:
                break;
        }
    }
    if (needRedraw && visible_) {
        renderNow();
    }
}

void X11GuiHost::onMouseDown(float dipX, float dipY, bool rightButton, unsigned long timeMs) noexcept {
    if (!plugin_) {
        return;
    }
    const UiLayout layout = computeUiLayout(static_cast<float>(width_) / dpiScale_,
                                            static_cast<float>(height_) / dpiScale_,
                                            cachedScope_.bitwigBridgeEnabled);
    const UiHitZone zone = hitTestUiLayout(layout, dipX, dipY);

    if (rightButton) {
        if (zone == UiHitZone::StripShiftRail) {
            plugin_->pushUiCommand({ UiCommandType::SetShiftBeats, kParamShiftBeats, 0, 0.0 });
        } else if (zone == UiHitZone::SliderBeats) {
            plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(kDefaultBeatsMultiplier) });
        } else {
            plugin_->pushUiCommand({ UiCommandType::Cancel, 0, 0, 0.0 });
        }
        return;
    }

    const unsigned long dt = (timeMs >= lastClickTimeMs_) ? (timeMs - lastClickTimeMs_) : 10000;
    const float dx = std::fabs(dipX - lastClickX_);
    const float dy = std::fabs(dipY - lastClickY_);
    lastClickTimeMs_ = timeMs;
    lastClickX_ = dipX;
    lastClickY_ = dipY;
    if (dt <= 400 && dx <= 5.0f && dy <= 5.0f) {
        onDoubleClick(dipX, dipY);
        lastClickTimeMs_ = 0;
        return;
    }

    switch (zone) {
        case UiHitZone::Btn1B:
            plugin_->pushUiCommand({ UiCommandType::SelectStep, kParamDivision, kStep1Bar, 0.0 });
            break;
        case UiHitZone::Btn2B:
            plugin_->pushUiCommand({ UiCommandType::SelectStep, kParamDivision, kStep2Bars, 0.0 });
            break;
        case UiHitZone::Btn4B:
            plugin_->pushUiCommand({ UiCommandType::SelectStep, kParamDivision, kStep4Bars, 0.0 });
            break;
        case UiHitZone::BtnHalve:
            plugin_->pushUiCommand({ UiCommandType::StepDelta, 0, -1, 0.0 });
            break;
        case UiHitZone::BtnDouble:
            plugin_->pushUiCommand({ UiCommandType::StepDelta, 0, +1, 0.0 });
            break;
        case UiHitZone::BtnPlayPause:
            plugin_->pushUiCommand({ UiCommandType::TogglePlayPause, kParamLoopPlaying, 0, 0.0 });
            break;
        case UiHitZone::BtnCancel:
            plugin_->pushUiCommand({ UiCommandType::Cancel, 0, 0, 0.0 });
            break;
        case UiHitZone::SliderBeats: {
            draggingBeats_ = true;
            const int next = beatsSliderValueAtX(layout, dipX);
            plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(next) });
            break;
        }
        case UiHitZone::BtnMode: {
            const int cur = static_cast<int>(plugin_->paramValueAtomic(kParamPreviewMode));
            const int next = (cur + 1) % 4;
            plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamPreviewMode, 0, static_cast<double>(next) });
            break;
        }
        case UiHitZone::BtnLatch: {
            const double cur = plugin_->paramValueAtomic(kParamLatchMode);
            plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamLatchMode, 0, (cur >= 0.5) ? 0.0 : 1.0 });
            break;
        }
        case UiHitZone::BtnThru: {
            const double cur = plugin_->paramValueAtomic(kParamThru);
            plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamThru, 0, (cur >= 0.5) ? 0.0 : 1.0 });
            break;
        }
        case UiHitZone::BtnDragExport: {
            pendingClickSeq_ = 0;
            pendingDragSeq_ = plugin_->requestDragExport();
            draggingExport_ = true;
            dragThresholdMet_ = false;
            dragExportLaunched_ = false;
            dragStartX_ = dipX;
            dragStartY_ = dipY;
            setDragFeedback(DragUiState::Exporting, 0);
            break;
        }
        case UiHitZone::BtnBitwigCommit: {
            plugin_->pushUiCommand({ UiCommandType::Commit, kParamCommitTrigger, 0, 1.0 });
            break;
        }
        case UiHitZone::BtnBitwigToggle: {
            const bool cur = plugin_->paramValueAtomic(kParamBitwigBridge) >= 0.5;
            plugin_->setBitwigBridgeEnabledFromUi(!cur);
            break;
        }
        case UiHitZone::StripMain: {
            const float stripL = layout.stripRect.left;
            const float stripW = layout.stripRect.right - layout.stripRect.left;
            const double ageBeats = pixelXToAge(dipX, cachedScope_.barBeats, stripL, stripW);
            const int step = ageToNearestStep(ageBeats, cachedScope_.barBeats);
            draggingMain_ = true;
            dragStartedFromIdle_ = !cachedScope_.previewActive;
            dragLastStep_ = step;
            plugin_->pushUiCommand({ UiCommandType::SelectStep, kParamDivision, step, 0.0 });
            break;
        }
        case UiHitZone::StripShiftRail: {
            draggingShift_ = true;
            dragStartX_ = dipX;
            dragStartShiftBeats_ = plugin_->paramValueAtomic(kParamShiftBeats);
            break;
        }
        default:
            break;
    }
}

void X11GuiHost::onMouseMove(float dipX, float dipY) noexcept {
    if (!plugin_) {
        return;
    }
    const UiLayout layout = computeUiLayout(static_cast<float>(width_) / dpiScale_,
                                            static_cast<float>(height_) / dpiScale_,
                                            cachedScope_.bitwigBridgeEnabled);
    hoverZone_ = hitTestUiLayout(layout, dipX, dipY);

    if (draggingExport_) {
        const float dx = dipX - dragStartX_;
        const float dy = dipY - dragStartY_;
        if (!dragThresholdMet_ && std::hypot(dx, dy) >= 4.0f) {
            dragThresholdMet_ = true;
        }
        if (dragThresholdMet_) {
            tryLaunchOsDrag();
        }
        return;
    }

    if (draggingBeats_) {
        const int next = beatsSliderValueAtX(layout, dipX);
        const int cur = static_cast<int>(plugin_->paramValueAtomic(kParamBeats));
        if (next != cur) {
            plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(next) });
        }
    } else if (draggingMain_) {
        const float stripL = layout.stripRect.left;
        const float stripW = layout.stripRect.right - layout.stripRect.left;
        const double ageBeats = pixelXToAge(dipX, cachedScope_.barBeats, stripL, stripW);
        const int step = ageToNearestStep(ageBeats, cachedScope_.barBeats);
        if (step != dragLastStep_) {
            dragLastStep_ = step;
            plugin_->pushUiCommand({ UiCommandType::SelectStep, kParamDivision, step, 0.0 });
        }
    } else if (draggingShift_) {
        const float dx = dipX - dragStartX_;
        const double deltaBeats = (static_cast<double>(dx) / 120.0) * 4.0;
        const double nextShift = std::clamp(dragStartShiftBeats_ + deltaBeats, -256.0, 16.0);
        plugin_->pushUiCommand({ UiCommandType::SetShiftBeats, kParamShiftBeats, 0, nextShift });
    }
}

void X11GuiHost::onMouseUp() noexcept {
    if (draggingExport_) {
        if (!dragExportLaunched_) {
            pendingClickSeq_ = pendingDragSeq_;
            pendingDragSeq_ = 0;
            if (pendingClickSeq_ != 0 && plugin_) {
                ExportResult res{};
                if (plugin_->tryConsumeDragExport(pendingClickSeq_, res)) {
                    pendingClickSeq_ = 0;
                    const bool hasFiles = res.success && (!res.audioPath.empty() || !res.midiPath.empty());
                    setDragFeedback(hasFiles ? DragUiState::Saved : DragUiState::Empty, 900);
                }
            }
        }
        draggingExport_ = false;
        dragThresholdMet_ = false;
        dragExportLaunched_ = false;
    }
    if (draggingMain_ && plugin_) {
        const bool latch = plugin_->paramValueAtomic(kParamLatchMode) >= 0.5;
        if (!latch && dragStartedFromIdle_ && !cachedScope_.captureFrozen) {
            plugin_->pushUiCommand({ UiCommandType::Cancel, 0, 0, 0.0 });
        }
    }
    draggingMain_ = false;
    dragStartedFromIdle_ = false;
    draggingShift_ = false;
    draggingBeats_ = false;
    dragLastStep_ = -1;
}

void X11GuiHost::onDoubleClick(float dipX, float dipY) noexcept {
    if (!plugin_) {
        return;
    }
    const UiLayout layout = computeUiLayout(static_cast<float>(width_) / dpiScale_,
                                            static_cast<float>(height_) / dpiScale_,
                                            cachedScope_.bitwigBridgeEnabled);
    const UiHitZone zone = hitTestUiLayout(layout, dipX, dipY);
    if (zone == UiHitZone::StripShiftRail) {
        plugin_->pushUiCommand({ UiCommandType::SetShiftBeats, kParamShiftBeats, 0, 0.0 });
    } else if (zone == UiHitZone::SliderBeats) {
        plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(kDefaultBeatsMultiplier) });
    }
}

void X11GuiHost::onMouseWheel(float dipX, float dipY, int delta) noexcept {
    if (!plugin_ || delta == 0) {
        return;
    }
    const int dir = (delta > 0) ? 1 : -1;
    const UiLayout layout = computeUiLayout(static_cast<float>(width_) / dpiScale_,
                                            static_cast<float>(height_) / dpiScale_,
                                            cachedScope_.bitwigBridgeEnabled);
    const UiHitZone zone = hitTestUiLayout(layout, dipX, dipY);

    if (zone == UiHitZone::SliderBeats) {
        const int cur = static_cast<int>(plugin_->paramValueAtomic(kParamBeats));
        const int next = std::clamp(cur + dir, 1, 8);
        plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(next) });
    } else if (zone == UiHitZone::BtnXFade) {
        const double cur = plugin_->paramValueAtomic(kParamCrossfadeMs);
        const double next = std::clamp(cur + dir * 5.0, 0.0, 500.0);
        plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamCrossfadeMs, 0, next });
    } else if (zone == UiHitZone::StripShiftRail) {
        const double cur = plugin_->paramValueAtomic(kParamShiftBeats);
        const double next = std::clamp(cur + dir * 0.5, -256.0, 16.0);
        plugin_->pushUiCommand({ UiCommandType::SetShiftBeats, kParamShiftBeats, 0, next });
    }
}

} // namespace retrocap
