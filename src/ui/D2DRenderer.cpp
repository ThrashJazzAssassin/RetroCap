#include "ui/D2DRenderer.h"

#include "dsp/RepeatLadder.h"
#include "ui/LogAxis.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace retrocap {

namespace {

template <typename T>
void safeRelease(T*& ptr) noexcept {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

inline D2D1_RECT_F toD2D(const UiRect& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

D2D1_COLOR_F rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) noexcept {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

float muLaw(float peak) noexcept {
    const float p = std::clamp(peak, 0.0f, 1.0f);
    return std::log(1.0f + 255.0f * p) / std::log(256.0f);
}

void utf8ToWide(const char* src, wchar_t* dst, size_t dstChars) noexcept {
    if (!dst || dstChars == 0) {
        return;
    }
    dst[0] = L'\0';
    if (!src || !src[0]) {
        return;
    }
    MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, static_cast<int>(dstChars));
    dst[dstChars - 1] = L'\0';
}

} // namespace

D2DRenderer::~D2DRenderer() {
    shutdown();
}

bool D2DRenderer::initialize() noexcept {
    if (!d2dFactory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) {
            return false;
        }
    }
    if (!dwriteFactory_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                       __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(&dwriteFactory_)))) {
            return false;
        }
    }
    if (!titleFmt_) {
        dwriteFactory_->CreateTextFormat(L"Segoe UI", nullptr,
                                         DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                         DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL,
                                         13.0f, L"en-us", &titleFmt_);
        if (titleFmt_) {
            titleFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            titleFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    if (!pillFmt_) {
        dwriteFactory_->CreateTextFormat(L"Segoe UI", nullptr,
                                         DWRITE_FONT_WEIGHT_MEDIUM,
                                         DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL,
                                         11.0f, L"en-us", &pillFmt_);
        if (pillFmt_) {
            pillFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            pillFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    if (!axisFmt_) {
        dwriteFactory_->CreateTextFormat(L"Consolas", nullptr,
                                         DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL,
                                         10.0f, L"en-us", &axisFmt_);
        if (axisFmt_) {
            axisFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            axisFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
    return true;
}

void D2DRenderer::discardTarget() noexcept {
    safeRelease(brush_);
    safeRelease(target_);
}

void D2DRenderer::shutdown() noexcept {
    discardTarget();
    safeRelease(axisFmt_);
    safeRelease(pillFmt_);
    safeRelease(titleFmt_);
    safeRelease(dwriteFactory_);
    safeRelease(d2dFactory_);
}

bool D2DRenderer::ensureTarget(HWND hwnd) noexcept {
    if (target_) {
        return true;
    }
    if (!d2dFactory_ || !hwnd) {
        return false;
    }
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const D2D1_SIZE_U size = D2D1::SizeU(
        std::max<UINT32>(1, static_cast<UINT32>(rc.right - rc.left)),
        std::max<UINT32>(1, static_cast<UINT32>(rc.bottom - rc.top)));
    const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(hwnd, size);
    if (FAILED(d2dFactory_->CreateHwndRenderTarget(rtProps, hwndProps, &target_))) {
        return false;
    }
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (FAILED(target_->CreateSolidColorBrush(rgba(255, 255, 255), &brush_))) {
        discardTarget();
        return false;
    }
    return true;
}

void D2DRenderer::resize(uint32_t pixelW, uint32_t pixelH) noexcept {
    if (target_) {
        target_->Resize(D2D1::SizeU(std::max<UINT32>(1, pixelW), std::max<UINT32>(1, pixelH)));
    }
}

UiLayout D2DRenderer::computeLayout(float dipW, float dipH, bool showBitwigCommit) noexcept {
    return computeUiLayout(dipW, dipH, showBitwigCommit);
}

UiHitZone D2DRenderer::hitTest(const UiLayout& layout, float dipX, float dipY) noexcept {
    return hitTestUiLayout(layout, dipX, dipY);
}

int D2DRenderer::beatsSliderValueAtX(const UiLayout& layout, float dipX) noexcept {
    return retrocap::beatsSliderValueAtX(layout, dipX);
}

void D2DRenderer::drawBeatsSlider(const D2D1_RECT_F& rect,
                                  int beatsValue,
                                  bool hovered) noexcept {
    const int val = clampBeatsMultiplier(beatsValue);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, 4.0f, 4.0f);
    brush_->SetColor(hovered ? rgba(52, 57, 68) : rgba(36, 40, 48));
    target_->FillRoundedRectangle(rr, brush_);
    brush_->SetColor(hovered ? rgba(115, 125, 142) : rgba(68, 74, 86));
    target_->DrawRoundedRectangle(rr, brush_, 1.0f);

    const float trackL = rect.left + 8.0f;
    const float trackR = rect.right - 8.0f;
    const float trackW = std::max(1.0f, trackR - trackL);
    // Reversed: val = 8 -> left (0.0), val = 1 -> right (1.0).
    const float t = static_cast<float>(8 - val) / 7.0f;
    const float thumbX = trackL + t * trackW;

    // Filled progress bar right-to-left along the bottom half of the slider.
    const float barT = rect.bottom - 7.0f;
    const float barB = rect.bottom - 3.0f;
    brush_->SetColor(rgba(22, 24, 29));
    target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, barT, trackR, barB), 2.0f, 2.0f), brush_);
    brush_->SetColor(rgba(255, 174, 72));
    target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(std::min(trackR - 4.0f, thumbX), barT, trackR, barB), 2.0f, 2.0f), brush_);

    // 8 discrete quantised ticks (tick i = value 8 - i).
    for (int i = 0; i < 8; ++i) {
        const float tx = trackL + (static_cast<float>(i) / 7.0f) * trackW;
        brush_->SetColor((8 - i) <= val ? rgba(255, 224, 168, 0.9f) : rgba(110, 118, 134, 0.7f));
        target_->DrawLine(D2D1::Point2F(tx, barT - 1.5f), D2D1::Point2F(tx, barB + 1.0f), brush_, 1.0f);
    }

    // Active thumb indicator.
    brush_->SetColor(rgba(255, 240, 210));
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, (barT + barB) * 0.5f), 3.0f, 3.0f), brush_);

    if (pillFmt_) {
        wchar_t label[24];
        std::swprintf(label, 24, L"Beats: %d", val);
        brush_->SetColor(rgba(235, 240, 248));
        target_->DrawText(label, static_cast<UINT32>(wcslen(label)), pillFmt_,
                           D2D1::RectF(rect.left + 2.0f, rect.top, rect.right - 2.0f, barT), brush_);
    }
}

void D2DRenderer::drawPill(const D2D1_RECT_F& rect,
                           const wchar_t* label,
                           bool active,
                           bool hovered,
                           D2D1_COLOR_F activeColor) noexcept {
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, 4.0f, 4.0f);
    if (active) {
        brush_->SetColor(activeColor);
        target_->FillRoundedRectangle(rr, brush_);
    } else {
        brush_->SetColor(hovered ? rgba(58, 63, 74) : rgba(40, 44, 52));
        target_->FillRoundedRectangle(rr, brush_);
        brush_->SetColor(hovered ? rgba(110, 118, 134) : rgba(68, 74, 86));
        target_->DrawRoundedRectangle(rr, brush_, 1.0f);
    }
    if (pillFmt_) {
        brush_->SetColor(active ? rgba(16, 18, 22) : rgba(220, 225, 234));
        target_->DrawText(label, static_cast<UINT32>(wcslen(label)), pillFmt_, rect, brush_);
    }
}

void D2DRenderer::drawPlayPausePill(const D2D1_RECT_F& rect,
                                    bool previewActive,
                                    bool loopPlaying,
                                    bool hovered) noexcept {
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, 4.0f, 4.0f);
    const bool playing = previewActive && loopPlaying;
    const bool activeBg = previewActive;

    if (playing) {
        brush_->SetColor(rgba(95, 212, 138));
        target_->FillRoundedRectangle(rr, brush_);
    } else if (previewActive) {
        brush_->SetColor(rgba(240, 175, 65));
        target_->FillRoundedRectangle(rr, brush_);
    } else {
        brush_->SetColor(hovered ? rgba(58, 63, 74) : rgba(40, 44, 52));
        target_->FillRoundedRectangle(rr, brush_);
        brush_->SetColor(hovered ? rgba(110, 118, 134) : rgba(68, 74, 86));
        target_->DrawRoundedRectangle(rr, brush_, 1.0f);
    }

    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    brush_->SetColor(activeBg ? rgba(16, 18, 22) : rgba(220, 225, 234));

    if (playing) {
        // Two crisp vertical pause bars.
        target_->FillRectangle(D2D1::RectF(cx - 4.5f, cy - 5.0f, cx - 1.5f, cy + 5.0f), brush_);
        target_->FillRectangle(D2D1::RectF(cx + 1.5f, cy - 5.0f, cx + 4.5f, cy + 5.0f), brush_);
    } else if (d2dFactory_) {
        // Crisp 3-point play triangle.
        ID2D1PathGeometry* geo = nullptr;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo))) {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(geo->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(cx - 3.5f, cy - 5.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(cx + 5.0f, cy));
                sink->AddLine(D2D1::Point2F(cx - 3.5f, cy + 5.0f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                safeRelease(sink);
                target_->FillGeometry(geo, brush_);
            }
            safeRelease(geo);
        }
    }
}

void D2DRenderer::drawDragExportPill(const D2D1_RECT_F& rect,
                                     DragUiState dragState,
                                     bool hasLoop,
                                     bool hovered) noexcept {
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, 4.0f, 4.0f);
    D2D1_COLOR_F bg = hovered ? rgba(52, 86, 82) : rgba(36, 58, 56);
    D2D1_COLOR_F border = hovered ? rgba(96, 214, 184) : rgba(62, 134, 118);
    D2D1_COLOR_F fg = rgba(215, 244, 236);
    const wchar_t* label = L"Drag";

    if (dragState == DragUiState::Exporting) {
        bg = rgba(240, 175, 65);
        border = rgba(255, 210, 115);
        fg = rgba(16, 18, 22);
        label = L"Export...";
    } else if (dragState == DragUiState::Dropped) {
        bg = rgba(72, 208, 160);
        border = rgba(110, 232, 188);
        fg = rgba(16, 18, 22);
        label = L"Dropped";
    } else if (dragState == DragUiState::Saved) {
        bg = rgba(88, 196, 255);
        border = rgba(140, 218, 255);
        fg = rgba(16, 18, 22);
        label = L"Saved";
    } else if (dragState == DragUiState::Empty) {
        bg = rgba(120, 62, 62);
        border = rgba(200, 96, 96);
        fg = rgba(245, 225, 225);
        label = L"Empty";
    } else if (hasLoop) {
        bg = hovered ? rgba(96, 220, 188) : rgba(72, 200, 168);
        border = bg;
        fg = rgba(16, 18, 22);
    }

    brush_->SetColor(bg);
    target_->FillRoundedRectangle(rr, brush_);
    brush_->SetColor(border);
    target_->DrawRoundedRectangle(rr, brush_, 1.0f);

    // 6-dot (2x3) drag grip handle on the left edge when idle.
    const float textLeftOffset = (dragState == DragUiState::Idle) ? 14.0f : 2.0f;
    if (dragState == DragUiState::Idle) {
        const float cx = rect.left + 8.0f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        brush_->SetColor(fg);
        for (int row = -1; row <= 1; ++row) {
            for (int col = 0; col < 2; ++col) {
                const float dx = cx + static_cast<float>(col) * 3.5f - 1.5f;
                const float dy = cy + static_cast<float>(row) * 3.8f;
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 1.05f, 1.05f), brush_);
            }
        }
    }

    if (pillFmt_) {
        brush_->SetColor(fg);
        target_->DrawText(label, static_cast<UINT32>(wcslen(label)), pillFmt_,
                           D2D1::RectF(rect.left + textLeftOffset, rect.top, rect.right - 2.0f, rect.bottom),
                           brush_);
    }
}

void D2DRenderer::render(HWND hwnd,
                         const LogScopeSnapshot& scope,
                         const TrackBadgeInfo& track,
                         float dpiScale,
                         UiHitZone hoverZone,
                         DragUiState dragState) noexcept {
    if (!ensureTarget(hwnd)) {
        return;
    }

    target_->SetDpi(dpiScale * 96.0f, dpiScale * 96.0f);
    const D2D1_SIZE_F size = target_->GetSize();
    const UiLayout layout = computeLayout(size.width, size.height, scope.bitwigBridgeEnabled);

    target_->BeginDraw();
    target_->Clear(rgba(22, 24, 29));

    // ---- Header bar ----
    brush_->SetColor(rgba(29, 32, 38));
    target_->FillRectangle(toD2D(layout.headerRect), brush_);
    brush_->SetColor(rgba(48, 53, 62));
    target_->DrawLine(D2D1::Point2F(0.0f, layout.headerRect.bottom),
                      D2D1::Point2F(layout.width, layout.headerRect.bottom),
                      brush_, 1.0f);

    float tx = 10.0f;
    if (titleFmt_) {
        const wchar_t* title = L"RetroCap";
        brush_->SetColor(rgba(240, 244, 248));
        target_->DrawText(title, 8, titleFmt_, D2D1::RectF(tx, 0.0f, tx + 64.0f, layout.headerRect.bottom), brush_);
        tx += 70.0f;
    }

    if (track.hasName && track.name[0] != '\0') {
        const float cy = layout.headerRect.bottom * 0.5f;
        brush_->SetColor(rgba(track.r, track.g, track.b));
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + 4.0f, cy), 4.0f, 4.0f), brush_);
        tx += 12.0f;
        wchar_t wTrack[CLAP_NAME_SIZE];
        utf8ToWide(track.name, wTrack, CLAP_NAME_SIZE);
        brush_->SetColor(rgba(165, 173, 186));
        if (titleFmt_) {
            target_->DrawText(wTrack, static_cast<UINT32>(wcslen(wTrack)), titleFmt_,
                               D2D1::RectF(tx, 0.0f, std::min(tx + 120.0f, layout.btn1B.left - 8.0f),
                                           layout.headerRect.bottom),
                               brush_);
        }
        tx += 92.0f;
    }

    if (scope.captureFrozen && (tx + 54.0f < layout.btn1B.left)) {
        const D2D1_RECT_F badge = D2D1::RectF(tx, 9.0f, tx + 52.0f, 29.0f);
        drawPill(badge, L"FROZEN", true, false, rgba(240, 175, 65));
    }

    const D2D1_COLOR_F accent = rgba(88, 196, 255);
    const D2D1_COLOR_F amber = rgba(255, 174, 72);

    drawPill(toD2D(layout.btn1B), L"1B", scope.previewActive && scope.activeStep == kStep1Bar, hoverZone == UiHitZone::Btn1B, accent);
    drawPill(toD2D(layout.btn2B), L"2B", scope.previewActive && scope.activeStep == kStep2Bars, hoverZone == UiHitZone::Btn2B, accent);
    drawPill(toD2D(layout.btn4B), L"4B", scope.previewActive && scope.activeStep == kStep4Bars, hoverZone == UiHitZone::Btn4B, accent);
    drawPill(toD2D(layout.btnHalve), L"\u00F72", false, hoverZone == UiHitZone::BtnHalve, accent);
    drawPill(toD2D(layout.btnDouble), L"\u00D72", false, hoverZone == UiHitZone::BtnDouble, accent);
    drawPlayPausePill(toD2D(layout.btnPlayPause), scope.previewActive, scope.loopPlaying,
                      hoverZone == UiHitZone::BtnPlayPause);
    drawPill(toD2D(layout.btnCancel), L"Cancel", false, hoverZone == UiHitZone::BtnCancel, rgba(240, 96, 96));

    drawBeatsSlider(toD2D(layout.beatsSliderRect), scope.beatsMultiplier, hoverZone == UiHitZone::SliderBeats);

    static constexpr const wchar_t* kModeLabels[4] = { L"Auto", L"A", L"M", L"A+M" };
    drawPill(toD2D(layout.btnMode), kModeLabels[std::clamp(scope.previewMode, 0, 3)],
             scope.previewMode != 0, hoverZone == UiHitZone::BtnMode, accent);
    drawPill(toD2D(layout.btnLatch), scope.latchMode ? L"Latch" : L"Hold", scope.latchMode, hoverZone == UiHitZone::BtnLatch, rgba(130, 210, 145));
    drawPill(toD2D(layout.btnThru), L"Thru", scope.thru, hoverZone == UiHitZone::BtnThru, amber);

    wchar_t xfadeText[20];
    std::swprintf(xfadeText, 20, L"%.0fms", scope.crossfadeMs);
    drawPill(toD2D(layout.btnXFade), xfadeText, false, hoverZone == UiHitZone::BtnXFade, accent);

    drawDragExportPill(toD2D(layout.btnDragExport), dragState, scope.previewActive,
                       hoverZone == UiHitZone::BtnDragExport);

    float commitPulse = 0.0f;
    if (scope.bitwigBridgeEnabled) {
        if (scope.committing) {
            const double tSec = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            commitPulse = 0.5f + 0.5f * static_cast<float>(std::sin(tSec * 2.5 * 6.28318530717958647692));
            const uint8_t pr = static_cast<uint8_t>(72 + (255 - 72) * commitPulse);
            const uint8_t pg = static_cast<uint8_t>(200 + (180 - 200) * commitPulse);
            const uint8_t pb = static_cast<uint8_t>(168 + (72 - 168) * commitPulse);
            drawPill(toD2D(layout.btnBitwigCommit), L"Clip...", true,
                     hoverZone == UiHitZone::BtnBitwigCommit, rgba(pr, pg, pb));
        } else {
            drawPill(toD2D(layout.btnBitwigCommit), L"\u2192Clip", scope.bridgeLinked,
                     hoverZone == UiHitZone::BtnBitwigCommit, rgba(72, 200, 168));
        }
    }

    const D2D1_COLOR_F bwColor = scope.bridgeLinked ? rgba(90, 215, 130) : rgba(240, 175, 65);
    drawPill(toD2D(layout.btnBitwigToggle), L"BW", scope.bitwigBridgeEnabled,
             hoverZone == UiHitZone::BtnBitwigToggle, bwColor);

    // ---- 64-bar logarithmic strip background ----
    const D2D1_ROUNDED_RECT stripRR = D2D1::RoundedRect(toD2D(layout.stripRect), 6.0f, 6.0f);
    brush_->SetColor(rgba(16, 18, 22));
    target_->FillRoundedRectangle(stripRR, brush_);

    const float stripL = layout.stripRect.left;
    const float stripW = layout.stripRect.right - layout.stripRect.left;
    const float mainT = layout.mainZoneRect.top;
    const float mainB = layout.mainZoneRect.bottom;
    const float mainH = mainB - mainT;
    const float mainMidY = mainT + mainH * 0.5f;

    // Vertical log gridlines & labels
    const double barBeats = (scope.barBeats > 0.0) ? scope.barBeats : 4.0;
    float minLabelLeft = layout.stripRect.right - 36.0f;
    for (int s = 4; s < kNumLadderSteps; ++s) {
        const double b = stepBaseBeats(s, barBeats);
        const float gx = ageToPixelX(b, barBeats, stripL, stripW);
        const bool isBar = (s >= kStep1Bar);
        brush_->SetColor(isBar ? rgba(52, 58, 70, 0.9f) : rgba(36, 40, 48, 0.7f));
        target_->DrawLine(D2D1::Point2F(gx, mainT), D2D1::Point2F(gx, layout.shiftRailRect.bottom), brush_, 1.0f);

        if (axisFmt_ && s >= 6) {
            constexpr float halfW = 24.0f;
            const float boxL = std::max(stripL + 2.0f, gx - halfW);
            const float boxR = boxL + halfW * 2.0f;
            if (boxR <= minLabelLeft) {
                char utf8Lbl[24];
                formatStepLabel(s, scope.beatsMultiplier, utf8Lbl, sizeof(utf8Lbl));
                wchar_t lbl[24];
                utf8ToWide(utf8Lbl, lbl, 24);
                brush_->SetColor(rgba(120, 128, 142));
                target_->DrawText(lbl, static_cast<UINT32>(wcslen(lbl)), axisFmt_,
                                   D2D1::RectF(boxL, mainT + 2.0f, boxR, mainT + 16.0f), brush_);
                minLabelLeft = boxL - 2.0f;
            }
        }
    }

    // Active waveform (mirrored perceptual mu-law)
    const float binW = stripW / static_cast<float>(LogScopeSnapshot::kNumBins);
    const float halfWaveH = (mainH - 22.0f) * 0.45f;
    brush_->SetColor(scope.previewingAudio ? rgba(88, 196, 255, 0.85f) : rgba(76, 130, 168, 0.70f));
    for (int i = 0; i < LogScopeSnapshot::kNumBins; ++i) {
        const float mag = muLaw(scope.peakBins[i]);
        if (mag <= 0.004f) {
            continue;
        }
        const float x = stripL + static_cast<float>(i) * binW;
        const float h = std::max(1.0f, mag * halfWaveH);
        target_->FillRectangle(D2D1::RectF(x, mainMidY - h, x + std::max(1.0f, binW - 0.25f), mainMidY + h), brush_);
    }

    // Auto-fitted MIDI piano-roll overlay
    if (scope.noteCount > 0) {
        const float pitchSpan = static_cast<float>(std::max(1, static_cast<int>(scope.maxPitch) - static_cast<int>(scope.minPitch)));
        const float noteH = std::clamp((mainH - 24.0f) / (pitchSpan + 1.0f), 2.5f, 8.0f);
        for (int i = 0; i < scope.noteCount; ++i) {
            const ScopeNote& n = scope.notes[i];
            const float x0 = stripL + n.startNormX * stripW;
            const float x1 = std::max(x0 + 2.0f, stripL + n.endNormX * stripW);
            const float t = (static_cast<float>(n.pitch) - static_cast<float>(scope.minPitch)) / pitchSpan;
            const float y = (mainB - 8.0f) - t * (mainH - 28.0f);
            const float alpha = 0.45f + 0.45f * (static_cast<float>(n.velocity) / 127.0f);
            brush_->SetColor(rgba(255, 184, 77, alpha));
            target_->FillRectangle(D2D1::RectF(x0, y - noteH * 0.5f, x1, y + noteH * 0.5f), brush_);
        }
    }

    // Active loop region highlight & playhead
    if (scope.previewActive) {
        const float lx0 = ageToPixelX(scope.loopStartAgeBeats, barBeats, stripL, stripW);
        const float lx1 = ageToPixelX(scope.loopEndAgeBeats, barBeats, stripL, stripW);
        const float phX = ageToPixelX(scope.playheadAgeBeats, barBeats, stripL, stripW);

        // Subtle tint over post-roll / grace tail to the right of loopEnd.
        if (lx1 < layout.stripRect.right - 1.0f) {
            brush_->SetColor(rgba(240, 175, 65, 0.10f));
            target_->FillRectangle(D2D1::RectF(lx1, mainT, layout.stripRect.right, mainB), brush_);
        }

        // Loop bracket box.
        if (!scope.loopPlaying) {
            brush_->SetColor(rgba(240, 175, 65, 0.12f));
            target_->FillRectangle(D2D1::RectF(lx0, mainT, lx1, mainB), brush_);
            brush_->SetColor(rgba(240, 175, 65, 0.75f));
            target_->DrawRectangle(D2D1::RectF(lx0, mainT + 0.5f, lx1, mainB - 0.5f), brush_, 1.5f);
        } else {
            brush_->SetColor(rgba(88, 196, 255, 0.18f));
            target_->FillRectangle(D2D1::RectF(lx0, mainT, lx1, mainB), brush_);
            if (scope.committing) {
                brush_->SetColor(rgba(72, 215, 172, 0.55f + 0.40f * commitPulse));
                target_->DrawRectangle(D2D1::RectF(lx0, mainT + 0.5f, lx1, mainB - 0.5f), brush_, 2.5f);
            } else {
                brush_->SetColor(rgba(88, 196, 255, 0.95f));
                target_->DrawRectangle(D2D1::RectF(lx0, mainT + 0.5f, lx1, mainB - 0.5f), brush_, 1.5f);
            }
        }

        // Playhead line.
        brush_->SetColor(scope.loopPlaying ? rgba(255, 255, 255, 0.95f) : rgba(240, 175, 65, 0.80f));
        target_->DrawLine(D2D1::Point2F(phX, mainT), D2D1::Point2F(phX, mainB), brush_, 2.0f);
    }

    // NOW edge label
    if (axisFmt_) {
        brush_->SetColor(rgba(220, 230, 245));
        target_->DrawText(L"NOW", 3, axisFmt_,
                           D2D1::RectF(layout.stripRect.right - 34.0f, mainT + 2.0f, layout.stripRect.right - 2.0f, mainT + 16.0f),
                           brush_);
    }

    // ---- Bottom 28% Window Shift rail ----
    brush_->SetColor(rgba(26, 29, 36, 0.95f));
    target_->FillRectangle(toD2D(layout.shiftRailRect), brush_);
    brush_->SetColor(rgba(52, 58, 70));
    target_->DrawLine(D2D1::Point2F(layout.shiftRailRect.left, layout.shiftRailRect.top),
                      D2D1::Point2F(layout.shiftRailRect.right, layout.shiftRailRect.top),
                      brush_, 1.0f);

    const float railMidY = (layout.shiftRailRect.top + layout.shiftRailRect.bottom) * 0.5f;
    wchar_t shiftText[96];
    if (scope.previewActive) {
        char activeLbl[24];
        formatStepLabel(scope.activeStep, scope.beatsMultiplier, activeLbl, sizeof(activeLbl));
        const wchar_t* stateSuffix = !scope.loopPlaying ? L"   |   PAUSED"
                                   : (!scope.hostPlaying ? L"   |   FREE PLAY" : L"");
        std::swprintf(shiftText, 96, L"WINDOW SHIFT: %+.2f bt   |   %hs  %.1f BPM%ls",
                      scope.shiftBeats,
                      activeLbl,
                      scope.bpm,
                      stateSuffix);
    } else {
        std::swprintf(shiftText, 96, L"WINDOW SHIFT RAIL (drag while previewing)   |   %.1f BPM   |   Click strip to loop, drag 'Drag' to DAW",
                      scope.bpm);
    }
    if (pillFmt_) {
        brush_->SetColor(hoverZone == UiHitZone::StripShiftRail ? rgba(235, 240, 248) : rgba(145, 155, 170));
        target_->DrawText(shiftText, static_cast<UINT32>(wcslen(shiftText)), pillFmt_,
                           D2D1::RectF(layout.shiftRailRect.left, railMidY - 10.0f,
                                       layout.shiftRailRect.right, railMidY + 10.0f),
                           brush_);
    }

    // Outer strip border
    brush_->SetColor(rgba(58, 64, 76));
    target_->DrawRoundedRectangle(stripRR, brush_, 1.0f);

    const HRESULT hr = target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discardTarget();
    }
}

} // namespace retrocap
