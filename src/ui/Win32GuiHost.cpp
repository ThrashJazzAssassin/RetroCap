#include "ui/Win32GuiHost.h"

#include "clap/ParamIds.h"
#include "clap/RetroCapPlugin.h"
#include "ui/LogAxis.h"

#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace retrocap {

namespace {

int64_t guiNowMs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

const wchar_t* kWindowClassName = L"RetroCapClapWin32Gui";
constexpr UINT_PTR kScopeTimerId = 1;

HINSTANCE getPluginModuleHandle() noexcept {
    HMODULE mod = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&getPluginModuleHandle),
        &mod);
    return mod;
}

} // namespace

Win32GuiHost::Win32GuiHost(RetroCapPlugin* plugin)
    : plugin_(plugin) {}

Win32GuiHost::~Win32GuiHost() {
    destroy();
}

bool Win32GuiHost::ensureWindowClass() noexcept {
    HINSTANCE hInst = getPluginModuleHandle();
    WNDCLASSEXW wc{};
    if (GetClassInfoExW(hInst, kWindowClassName, &wc)) {
        return true;
    }
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Win32GuiHost::wndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClassName;
    return RegisterClassExW(&wc) != 0;
}

bool Win32GuiHost::isApiSupported(const char* api, bool isFloating) const noexcept {
    if (isFloating || !api) {
        return false;
    }
    return std::strcmp(api, CLAP_WINDOW_API_WIN32) == 0;
}

bool Win32GuiHost::getPreferredApi(const char** api, bool* isFloating) const noexcept {
    if (api) {
        *api = CLAP_WINDOW_API_WIN32;
    }
    if (isFloating) {
        *isFloating = false;
    }
    return true;
}

bool Win32GuiHost::create(const char* api, bool isFloating) noexcept {
    if (!isApiSupported(api, isFloating)) {
        return false;
    }
    if (hwnd_) {
        return true;
    }
    if (!ensureWindowClass() || !renderer_.initialize()) {
        return false;
    }
    HINSTANCE hInst = getPluginModuleHandle();
    hwnd_ = CreateWindowExW(
        0,
        kWindowClassName,
        L"RetroCap",
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        0, 0,
        static_cast<int>(width_),
        static_cast<int>(height_),
        GetDesktopWindow(),
        nullptr,
        hInst,
        this);
    if (!hwnd_) {
        return false;
    }
    cachedScope_ = plugin_->latestScope();
    return true;
}

void Win32GuiHost::destroy() noexcept {
    if (hwnd_) {
        if (timerId_) {
            KillTimer(hwnd_, timerId_);
            timerId_ = 0;
        }
        renderer_.shutdown();
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    } else {
        renderer_.shutdown();
    }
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
}

bool Win32GuiHost::setScale(double scale) noexcept {
    if (scale > 0.25 && scale <= 4.0) {
        dpiScale_ = static_cast<float>(scale);
        if (hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }
    return false;
}

bool Win32GuiHost::getSize(uint32_t* width, uint32_t* height) const noexcept {
    if (width) *width = width_;
    if (height) *height = height_;
    return true;
}

bool Win32GuiHost::getResizeHints(clap_gui_resize_hints_t* hints) const noexcept {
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

bool Win32GuiHost::adjustSize(uint32_t* width, uint32_t* height) const noexcept {
    if (width) *width = std::max(kMinWidth, *width);
    if (height) *height = std::max(kMinHeight, *height);
    return true;
}

bool Win32GuiHost::setSize(uint32_t width, uint32_t height) noexcept {
    width_ = std::max(kMinWidth, width);
    height_ = std::max(kMinHeight, height);
    if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, 0, 0,
                     static_cast<int>(width_),
                     static_cast<int>(height_),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        renderer_.resize(width_, height_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    return true;
}

bool Win32GuiHost::setParent(const clap_window_t* window) noexcept {
    if (!hwnd_ || !window || !window->win32) {
        return false;
    }
    HWND parent = static_cast<HWND>(window->win32);
    SetParent(hwnd_, parent);
    return true;
}

bool Win32GuiHost::show() noexcept {
    if (!hwnd_) {
        return false;
    }
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    if (!timerId_) {
        timerId_ = SetTimer(hwnd_, kScopeTimerId, 16, nullptr); // ~60 Hz
    }
    return true;
}

bool Win32GuiHost::hide() noexcept {
    if (!hwnd_) {
        return false;
    }
    if (timerId_) {
        KillTimer(hwnd_, timerId_);
        timerId_ = 0;
    }
    ShowWindow(hwnd_, SW_HIDE);
    return true;
}

LRESULT CALLBACK Win32GuiHost::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* self = static_cast<Win32GuiHost*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    auto* self = reinterpret_cast<Win32GuiHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->handleMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Win32GuiHost::handleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kScopeTimerId && plugin_) {
                plugin_->consumeScope(cachedScope_);
                if (dragFeedbackUntilMs_ != 0 && guiNowMs() >= dragFeedbackUntilMs_) {
                    dragFeedbackUntilMs_ = 0;
                    if (!draggingExport_ && pendingClickSeq_ == 0) {
                        dragUiState_ = DragUiState::Idle;
                    }
                }
                if (draggingExport_ && dragThresholdMet_) {
                    if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0) {
                        pendingClickSeq_ = pendingDragSeq_;
                        pendingDragSeq_ = 0;
                        draggingExport_ = false;
                        dragThresholdMet_ = false;
                    } else {
                        tryLaunchOsDrag();
                    }
                }
                if (pendingClickSeq_ != 0) {
                    ExportResult res{};
                    if (plugin_->tryConsumeDragExport(pendingClickSeq_, res)) {
                        pendingClickSeq_ = 0;
                        const bool hasFiles = res.success && (!res.audioPath.empty() || !res.midiPath.empty());
                        setDragFeedback(hasFiles ? DragUiState::Saved : DragUiState::Empty, 900);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && hoverZone_ == UiHitZone::BtnDragExport) {
                SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_HAND)));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CAPTURECHANGED:
            if (!dragExportLaunched_) {
                draggingMain_ = false;
                draggingShift_ = false;
                draggingBeats_ = false;
            }
            return 0;
        case WM_PAINT:
            onPaint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            renderer_.resize(LOWORD(lp), HIWORD(lp));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            SetCapture(hwnd);
            onMouseDown(GET_X_LPARAM(lp) / dpiScale_, GET_Y_LPARAM(lp) / dpiScale_, false);
            return 0;
        case WM_RBUTTONDOWN:
            onMouseDown(GET_X_LPARAM(lp) / dpiScale_, GET_Y_LPARAM(lp) / dpiScale_, true);
            return 0;
        case WM_MOUSEMOVE:
            onMouseMove(GET_X_LPARAM(lp) / dpiScale_, GET_Y_LPARAM(lp) / dpiScale_);
            return 0;
        case WM_LBUTTONUP:
            ReleaseCapture();
            onMouseUp();
            return 0;
        case WM_LBUTTONDBLCLK:
            onDoubleClick(GET_X_LPARAM(lp) / dpiScale_, GET_Y_LPARAM(lp) / dpiScale_);
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(hwnd, &pt);
            onMouseWheel(pt.x / dpiScale_, pt.y / dpiScale_, GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void Win32GuiHost::setDragFeedback(DragUiState state, int64_t durationMs) noexcept {
    dragUiState_ = state;
    dragFeedbackUntilMs_ = (durationMs > 0) ? (guiNowMs() + durationMs) : 0;
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void Win32GuiHost::tryLaunchOsDrag() noexcept {
    if (!plugin_ || !draggingExport_ || dragExportLaunched_ || pendingDragSeq_ == 0) {
        return;
    }
    ExportResult res{};
    if (!plugin_->tryConsumeDragExport(pendingDragSeq_, res)) {
        return;
    }

    const uint64_t seq = pendingDragSeq_;
    (void)seq;
    pendingDragSeq_ = 0;
    draggingExport_ = false;
    dragThresholdMet_ = false;
    dragExportLaunched_ = true;

    ReleaseCapture();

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

    const FileDragOutcome outcome = startOsFileDragWin32(paths);
    dragExportLaunched_ = false;
    if (outcome == FileDragOutcome::Dropped) {
        setDragFeedback(DragUiState::Dropped, 900);
    } else {
        setDragFeedback(DragUiState::Idle, 0);
    }
}

void Win32GuiHost::onPaint() noexcept {
    PAINTSTRUCT ps{};
    BeginPaint(hwnd_, &ps);
    if (plugin_) {
        renderer_.render(hwnd_, cachedScope_, plugin_->trackBadge(), dpiScale_, hoverZone_, dragUiState_);
    }
    EndPaint(hwnd_, &ps);
}

void Win32GuiHost::onMouseDown(float dipX, float dipY, bool rightButton) noexcept {
    if (!plugin_) {
        return;
    }
    const UiLayout layout = D2DRenderer::computeLayout(width_ / dpiScale_, height_ / dpiScale_,
                                                       cachedScope_.bitwigBridgeEnabled);
    const UiHitZone zone = D2DRenderer::hitTest(layout, dipX, dipY);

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
            const int next = D2DRenderer::beatsSliderValueAtX(layout, dipX);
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

void Win32GuiHost::onMouseMove(float dipX, float dipY) noexcept {
    if (!plugin_) {
        return;
    }
    const UiLayout layout = D2DRenderer::computeLayout(width_ / dpiScale_, height_ / dpiScale_,
                                                       cachedScope_.bitwigBridgeEnabled);
    hoverZone_ = D2DRenderer::hitTest(layout, dipX, dipY);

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
        const int next = D2DRenderer::beatsSliderValueAtX(layout, dipX);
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
        // 120 px = 4 beats shift sensitivity.
        const double deltaBeats = (static_cast<double>(dx) / 120.0) * 4.0;
        const double nextShift = std::clamp(dragStartShiftBeats_ + deltaBeats, -256.0, 16.0);
        plugin_->pushUiCommand({ UiCommandType::SetShiftBeats, kParamShiftBeats, 0, nextShift });
    }
}

void Win32GuiHost::onMouseUp() noexcept {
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

void Win32GuiHost::onDoubleClick(float dipX, float dipY) noexcept {
    if (!plugin_) {
        return;
    }
    const UiLayout layout = D2DRenderer::computeLayout(width_ / dpiScale_, height_ / dpiScale_,
                                                       cachedScope_.bitwigBridgeEnabled);
    const UiHitZone zone = D2DRenderer::hitTest(layout, dipX, dipY);
    if (zone == UiHitZone::StripShiftRail) {
        plugin_->pushUiCommand({ UiCommandType::SetShiftBeats, kParamShiftBeats, 0, 0.0 });
    } else if (zone == UiHitZone::SliderBeats) {
        plugin_->pushUiCommand({ UiCommandType::SetParamValue, kParamBeats, 0, static_cast<double>(kDefaultBeatsMultiplier) });
    }
}

void Win32GuiHost::onMouseWheel(float dipX, float dipY, int delta) noexcept {
    if (!plugin_ || delta == 0) {
        return;
    }
    const int dir = (delta > 0) ? 1 : -1;
    const UiLayout layout = D2DRenderer::computeLayout(width_ / dpiScale_, height_ / dpiScale_,
                                                       cachedScope_.bitwigBridgeEnabled);
    const UiHitZone zone = D2DRenderer::hitTest(layout, dipX, dipY);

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
