#include "ui/CairoRenderer.h"

#include "dsp/RepeatLadder.h"
#include "ui/LogAxis.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include <X11/Xlib.h>
#include <cairo/cairo-xlib.h>

#undef None
#undef Success
#undef Status
#undef Above
#undef Below
#undef Always

namespace retrocap {

namespace {

constexpr double kPi = 3.14159265358979323846;

double clamp01(double v) noexcept {
    return std::clamp(v, 0.0, 1.0);
}

float muLaw(float peak) noexcept {
    const float p = std::clamp(peak, 0.0f, 1.0f);
    return std::log(1.0f + 255.0f * p) / std::log(256.0f);
}

void setColor(cairo_t* cr, uint8_t r, uint8_t g, uint8_t b, double a = 1.0) noexcept {
    cairo_set_source_rgba(cr, r / 255.0, g / 255.0, b / 255.0, a);
}

void addRoundedRectPath(cairo_t* cr, const UiRect& r, double radius) noexcept {
    const double x = r.left;
    const double y = r.top;
    const double w = std::max(0.0, static_cast<double>(r.right - r.left));
    const double h = std::max(0.0, static_cast<double>(r.bottom - r.top));
    const double rad = std::min(radius, std::min(w, h) * 0.5);

    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad, rad, -kPi * 0.5, 0.0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0.0, kPi * 0.5);
    cairo_arc(cr, x + rad, y + h - rad, rad, kPi * 0.5, kPi);
    cairo_arc(cr, x + rad, y + rad, rad, kPi, kPi * 1.5);
    cairo_close_path(cr);
}

void drawTextCentered(cairo_t* cr,
                      const UiRect& rect,
                      const char* text,
                      const char* family,
                      double fontSize,
                      cairo_font_weight_t weight) noexcept {
    if (!text || !text[0]) {
        return;
    }
    cairo_select_font_face(cr, family, CAIRO_FONT_SLANT_NORMAL, weight);
    cairo_set_font_size(cr, fontSize);
    cairo_text_extents_t ext{};
    cairo_text_extents(cr, text, &ext);
    const double cx = (rect.left + rect.right) * 0.5;
    const double cy = (rect.top + rect.bottom) * 0.5;
    const double tx = cx - (ext.width * 0.5 + ext.x_bearing);
    const double ty = cy - (ext.height * 0.5 + ext.y_bearing);
    cairo_move_to(cr, tx, ty);
    cairo_show_text(cr, text);
}

void drawTextLeftCentered(cairo_t* cr,
                          const UiRect& rect,
                          const char* text,
                          const char* family,
                          double fontSize,
                          cairo_font_weight_t weight) noexcept {
    if (!text || !text[0]) {
        return;
    }
    cairo_select_font_face(cr, family, CAIRO_FONT_SLANT_NORMAL, weight);
    cairo_set_font_size(cr, fontSize);
    cairo_text_extents_t ext{};
    cairo_text_extents(cr, text, &ext);
    const double cy = (rect.top + rect.bottom) * 0.5;
    const double ty = cy - (ext.height * 0.5 + ext.y_bearing);
    cairo_move_to(cr, rect.left, ty);
    cairo_show_text(cr, text);
}

} // namespace

CairoRenderer::~CairoRenderer() {
    shutdown();
}

bool CairoRenderer::attach(_XDisplay* display, unsigned long window, uint32_t width, uint32_t height) noexcept {
    shutdown();
    if (!display || window == 0) {
        return false;
    }
    width_ = std::max<uint32_t>(1, width);
    height_ = std::max<uint32_t>(1, height);
    Visual* visual = DefaultVisual(display, DefaultScreen(display));
    surface_ = cairo_xlib_surface_create(display,
                                         static_cast<Window>(window),
                                         visual,
                                         static_cast<int>(width_),
                                         static_cast<int>(height_));
    if (!surface_ || cairo_surface_status(surface_) != CAIRO_STATUS_SUCCESS) {
        shutdown();
        return false;
    }
    cr_ = cairo_create(surface_);
    if (!cr_ || cairo_status(cr_) != CAIRO_STATUS_SUCCESS) {
        shutdown();
        return false;
    }
    return true;
}

void CairoRenderer::resize(uint32_t width, uint32_t height) noexcept {
    width_ = std::max<uint32_t>(1, width);
    height_ = std::max<uint32_t>(1, height);
    if (surface_) {
        cairo_xlib_surface_set_size(surface_, static_cast<int>(width_), static_cast<int>(height_));
    }
}

void CairoRenderer::shutdown() noexcept {
    if (cr_) {
        cairo_destroy(cr_);
        cr_ = nullptr;
    }
    if (surface_) {
        cairo_surface_destroy(surface_);
        surface_ = nullptr;
    }
}

void CairoRenderer::drawPill(const UiRect& rect,
                             const char* label,
                             bool active,
                             bool hovered,
                             Rgba activeColor) noexcept {
    addRoundedRectPath(cr_, rect, 4.0);
    if (active) {
        cairo_set_source_rgba(cr_, activeColor.r, activeColor.g, activeColor.b, activeColor.a);
        cairo_fill(cr_);
        setColor(cr_, 16, 18, 22);
    } else {
        if (hovered) {
            setColor(cr_, 58, 63, 74);
        } else {
            setColor(cr_, 40, 44, 52);
        }
        cairo_fill_preserve(cr_);
        if (hovered) {
            setColor(cr_, 110, 118, 134);
        } else {
            setColor(cr_, 68, 74, 86);
        }
        cairo_set_line_width(cr_, 1.0);
        cairo_stroke(cr_);
        setColor(cr_, 220, 225, 234);
    }
    drawTextCentered(cr_, rect, label, "Sans", 11.0, CAIRO_FONT_WEIGHT_NORMAL);
}

void CairoRenderer::drawPlayPausePill(const UiRect& rect,
                                      bool previewActive,
                                      bool loopPlaying,
                                      bool hovered) noexcept {
    const bool playing = previewActive && loopPlaying;
    const bool activeBg = previewActive;

    addRoundedRectPath(cr_, rect, 4.0);
    if (playing) {
        setColor(cr_, 95, 212, 138);
        cairo_fill(cr_);
    } else if (previewActive) {
        setColor(cr_, 240, 175, 65);
        cairo_fill(cr_);
    } else {
        if (hovered) {
            setColor(cr_, 58, 63, 74);
        } else {
            setColor(cr_, 40, 44, 52);
        }
        cairo_fill_preserve(cr_);
        if (hovered) {
            setColor(cr_, 110, 118, 134);
        } else {
            setColor(cr_, 68, 74, 86);
        }
        cairo_set_line_width(cr_, 1.0);
        cairo_stroke(cr_);
    }

    const double cx = (rect.left + rect.right) * 0.5;
    const double cy = (rect.top + rect.bottom) * 0.5;
    if (activeBg) {
        setColor(cr_, 16, 18, 22);
    } else {
        setColor(cr_, 220, 225, 234);
    }

    if (playing) {
        cairo_rectangle(cr_, cx - 4.5, cy - 5.0, 3.0, 10.0);
        cairo_rectangle(cr_, cx + 1.5, cy - 5.0, 3.0, 10.0);
        cairo_fill(cr_);
    } else {
        cairo_move_to(cr_, cx - 3.5, cy - 5.0);
        cairo_line_to(cr_, cx + 5.0, cy);
        cairo_line_to(cr_, cx - 3.5, cy + 5.0);
        cairo_close_path(cr_);
        cairo_fill(cr_);
    }
}

void CairoRenderer::drawBeatsSlider(const UiRect& rect,
                                    int beatsValue,
                                    bool hovered) noexcept {
    const int val = clampBeatsMultiplier(beatsValue);
    addRoundedRectPath(cr_, rect, 4.0);
    if (hovered) {
        setColor(cr_, 52, 57, 68);
    } else {
        setColor(cr_, 36, 40, 48);
    }
    cairo_fill_preserve(cr_);
    if (hovered) {
        setColor(cr_, 115, 125, 142);
    } else {
        setColor(cr_, 68, 74, 86);
    }
    cairo_set_line_width(cr_, 1.0);
    cairo_stroke(cr_);

    const double trackL = rect.left + 8.0;
    const double trackR = rect.right - 8.0;
    const double trackW = std::max(1.0, trackR - trackL);
    // Reversed: val = 8 -> left (0.0), val = 1 -> right (1.0).
    const double t = static_cast<double>(8 - val) / 7.0;
    const double thumbX = trackL + t * trackW;

    const float barT = rect.bottom - 7.0f;
    const float barB = rect.bottom - 3.0f;
    addRoundedRectPath(cr_, { static_cast<float>(trackL), barT, static_cast<float>(trackR), barB }, 2.0);
    setColor(cr_, 22, 24, 29);
    cairo_fill(cr_);

    addRoundedRectPath(cr_, { static_cast<float>(std::min(trackR - 4.0, thumbX)), barT, static_cast<float>(trackR), barB }, 2.0);
    setColor(cr_, 255, 174, 72);
    cairo_fill(cr_);

    // 8 discrete quantised ticks (tick i = value 8 - i).
    cairo_set_line_width(cr_, 1.0);
    for (int i = 0; i < 8; ++i) {
        const double tx = trackL + (static_cast<double>(i) / 7.0) * trackW;
        if ((8 - i) <= val) {
            setColor(cr_, 255, 224, 168, 0.9);
        } else {
            setColor(cr_, 110, 118, 134, 0.7);
        }
        cairo_move_to(cr_, tx, barT - 1.5);
        cairo_line_to(cr_, tx, barB + 1.0);
        cairo_stroke(cr_);
    }

    // Active thumb dot.
    setColor(cr_, 255, 240, 210);
    cairo_arc(cr_, thumbX, (barT + barB) * 0.5, 3.0, 0.0, 2.0 * kPi);
    cairo_fill(cr_);

    char label[24];
    std::snprintf(label, sizeof(label), "Beats: %d", val);
    setColor(cr_, 235, 240, 248);
    drawTextCentered(cr_, { rect.left + 2.0f, rect.top, rect.right - 2.0f, barT },
                     label, "Sans", 11.0, CAIRO_FONT_WEIGHT_NORMAL);
}

void CairoRenderer::drawDragExportPill(const UiRect& rect,
                                       DragUiState dragState,
                                       bool hasLoop,
                                       bool hovered) noexcept {
    Rgba bg = hovered ? Rgba{ 52.0 / 255.0, 86.0 / 255.0, 82.0 / 255.0, 1.0 }
                      : Rgba{ 36.0 / 255.0, 58.0 / 255.0, 56.0 / 255.0, 1.0 };
    Rgba border = hovered ? Rgba{ 96.0 / 255.0, 214.0 / 255.0, 184.0 / 255.0, 1.0 }
                          : Rgba{ 62.0 / 255.0, 134.0 / 255.0, 118.0 / 255.0, 1.0 };
    Rgba fg = { 215.0 / 255.0, 244.0 / 255.0, 236.0 / 255.0, 1.0 };
    const char* label = "Drag";

    if (dragState == DragUiState::Exporting) {
        bg = { 240.0 / 255.0, 175.0 / 255.0, 65.0 / 255.0, 1.0 };
        border = { 1.0, 210.0 / 255.0, 115.0 / 255.0, 1.0 };
        fg = { 16.0 / 255.0, 18.0 / 255.0, 22.0 / 255.0, 1.0 };
        label = "Export...";
    } else if (dragState == DragUiState::Dropped) {
        bg = { 72.0 / 255.0, 208.0 / 255.0, 160.0 / 255.0, 1.0 };
        border = { 110.0 / 255.0, 232.0 / 255.0, 188.0 / 255.0, 1.0 };
        fg = { 16.0 / 255.0, 18.0 / 255.0, 22.0 / 255.0, 1.0 };
        label = "Dropped";
    } else if (dragState == DragUiState::Saved) {
        bg = { 88.0 / 255.0, 196.0 / 255.0, 1.0, 1.0 };
        border = { 140.0 / 255.0, 218.0 / 255.0, 1.0, 1.0 };
        fg = { 16.0 / 255.0, 18.0 / 255.0, 22.0 / 255.0, 1.0 };
        label = "Saved";
    } else if (dragState == DragUiState::Empty) {
        bg = { 120.0 / 255.0, 62.0 / 255.0, 62.0 / 255.0, 1.0 };
        border = { 200.0 / 255.0, 96.0 / 255.0, 96.0 / 255.0, 1.0 };
        fg = { 245.0 / 255.0, 225.0 / 255.0, 225.0 / 255.0, 1.0 };
        label = "Empty";
    } else if (hasLoop) {
        bg = hovered ? Rgba{ 96.0 / 255.0, 220.0 / 255.0, 188.0 / 255.0, 1.0 }
                     : Rgba{ 72.0 / 255.0, 200.0 / 255.0, 168.0 / 255.0, 1.0 };
        border = bg;
        fg = { 16.0 / 255.0, 18.0 / 255.0, 22.0 / 255.0, 1.0 };
    }

    addRoundedRectPath(cr_, rect, 4.0);
    cairo_set_source_rgba(cr_, bg.r, bg.g, bg.b, bg.a);
    cairo_fill_preserve(cr_);
    cairo_set_source_rgba(cr_, border.r, border.g, border.b, border.a);
    cairo_set_line_width(cr_, 1.0);
    cairo_stroke(cr_);

    const float textLeftOffset = (dragState == DragUiState::Idle) ? 14.0f : 2.0f;
    if (dragState == DragUiState::Idle) {
        const double cx = rect.left + 8.0;
        const double cy = (rect.top + rect.bottom) * 0.5;
        cairo_set_source_rgba(cr_, fg.r, fg.g, fg.b, fg.a);
        for (int row = -1; row <= 1; ++row) {
            for (int col = 0; col < 2; ++col) {
                const double dx = cx + static_cast<double>(col) * 3.5 - 1.5;
                const double dy = cy + static_cast<double>(row) * 3.8;
                cairo_arc(cr_, dx, dy, 1.05, 0.0, 2.0 * kPi);
                cairo_fill(cr_);
            }
        }
    }

    cairo_set_source_rgba(cr_, fg.r, fg.g, fg.b, fg.a);
    drawTextCentered(cr_, { rect.left + textLeftOffset, rect.top, rect.right - 2.0f, rect.bottom },
                     label, "Sans", 11.0, CAIRO_FONT_WEIGHT_NORMAL);
}

void CairoRenderer::render(const LogScopeSnapshot& scope,
                           const TrackBadgeInfo& track,
                           float dpiScale,
                           UiHitZone hoverZone,
                           DragUiState dragState) noexcept {
    if (!cr_ || !surface_) {
        return;
    }

    const float scale = (dpiScale > 0.25f && dpiScale <= 4.0f) ? dpiScale : 1.0f;
    const UiLayout layout = computeUiLayout(static_cast<float>(width_) / scale,
                                            static_cast<float>(height_) / scale,
                                            scope.bitwigBridgeEnabled);

    cairo_push_group(cr_);
    cairo_save(cr_);
    cairo_scale(cr_, scale, scale);

    // Clear background
    setColor(cr_, 22, 24, 29);
    cairo_paint(cr_);

    // ---- Header bar ----
    setColor(cr_, 29, 32, 38);
    cairo_rectangle(cr_, layout.headerRect.left, layout.headerRect.top,
                    layout.headerRect.right - layout.headerRect.left,
                    layout.headerRect.bottom - layout.headerRect.top);
    cairo_fill(cr_);
    setColor(cr_, 48, 53, 62);
    cairo_set_line_width(cr_, 1.0);
    cairo_move_to(cr_, 0.0, layout.headerRect.bottom);
    cairo_line_to(cr_, layout.width, layout.headerRect.bottom);
    cairo_stroke(cr_);

    float tx = 10.0f;
    setColor(cr_, 240, 244, 248);
    drawTextLeftCentered(cr_, { tx, 0.0f, tx + 64.0f, layout.headerRect.bottom },
                         "RetroCap", "Sans", 13.0, CAIRO_FONT_WEIGHT_BOLD);
    tx += 70.0f;

    if (track.hasName && track.name[0] != '\0') {
        const double cy = layout.headerRect.bottom * 0.5;
        setColor(cr_, track.r, track.g, track.b);
        cairo_arc(cr_, tx + 4.0, cy, 4.0, 0.0, 2.0 * kPi);
        cairo_fill(cr_);
        tx += 12.0f;

        cairo_save(cr_);
        const float maxR = std::min(tx + 120.0f, layout.btn1B.left - 8.0f);
        if (maxR > tx) {
            cairo_rectangle(cr_, tx, 0.0, maxR - tx, layout.headerRect.bottom);
            cairo_clip(cr_);
            setColor(cr_, 165, 173, 186);
            drawTextLeftCentered(cr_, { tx, 0.0f, maxR, layout.headerRect.bottom },
                                 track.name, "Sans", 12.0, CAIRO_FONT_WEIGHT_BOLD);
        }
        cairo_restore(cr_);
        tx += 92.0f;
    }

    const Rgba accent{ 88.0 / 255.0, 196.0 / 255.0, 255.0 / 255.0, 1.0 };
    const Rgba amber{ 255.0 / 255.0, 174.0 / 255.0, 72.0 / 255.0, 1.0 };
    const Rgba frozenAmber{ 240.0 / 255.0, 175.0 / 255.0, 65.0 / 255.0, 1.0 };
    const Rgba green{ 130.0 / 255.0, 210.0 / 255.0, 145.0 / 255.0, 1.0 };
    const Rgba red{ 240.0 / 255.0, 96.0 / 255.0, 96.0 / 255.0, 1.0 };

    if (scope.captureFrozen && (tx + 54.0f < layout.btn1B.left)) {
        drawPill({ tx, 9.0f, tx + 52.0f, 29.0f }, "FROZEN", true, false, frozenAmber);
    }

    drawPill(layout.btn1B, "1B", scope.previewActive && scope.activeStep == kStep1Bar, hoverZone == UiHitZone::Btn1B, accent);
    drawPill(layout.btn2B, "2B", scope.previewActive && scope.activeStep == kStep2Bars, hoverZone == UiHitZone::Btn2B, accent);
    drawPill(layout.btn4B, "4B", scope.previewActive && scope.activeStep == kStep4Bars, hoverZone == UiHitZone::Btn4B, accent);
    drawPill(layout.btnHalve, "\xC3\xB7""2", false, hoverZone == UiHitZone::BtnHalve, accent);
    drawPill(layout.btnDouble, "\xC3\x97""2", false, hoverZone == UiHitZone::BtnDouble, accent);
    drawPlayPausePill(layout.btnPlayPause, scope.previewActive, scope.loopPlaying,
                      hoverZone == UiHitZone::BtnPlayPause);
    drawPill(layout.btnCancel, "Cancel", false, hoverZone == UiHitZone::BtnCancel, red);

    drawBeatsSlider(layout.beatsSliderRect, scope.beatsMultiplier, hoverZone == UiHitZone::SliderBeats);

    static constexpr const char* kModeLabels[4] = { "Auto", "A", "M", "A+M" };
    drawPill(layout.btnMode, kModeLabels[std::clamp(scope.previewMode, 0, 3)],
             scope.previewMode != 0, hoverZone == UiHitZone::BtnMode, accent);
    drawPill(layout.btnLatch, scope.latchMode ? "Latch" : "Hold", scope.latchMode, hoverZone == UiHitZone::BtnLatch, green);
    drawPill(layout.btnThru, "Thru", scope.thru, hoverZone == UiHitZone::BtnThru, amber);

    char xfadeText[20];
    std::snprintf(xfadeText, sizeof(xfadeText), "%.0fms", scope.crossfadeMs);
    drawPill(layout.btnXFade, xfadeText, false, hoverZone == UiHitZone::BtnXFade, accent);

    drawDragExportPill(layout.btnDragExport, dragState, scope.previewActive,
                       hoverZone == UiHitZone::BtnDragExport);

    const Rgba teal{ 72.0 / 255.0, 200.0 / 255.0, 168.0 / 255.0, 1.0 };
    double commitPulse = 0.0;
    if (scope.bitwigBridgeEnabled) {
        if (scope.committing) {
            const double tSec = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            commitPulse = 0.5 + 0.5 * std::sin(tSec * 2.5 * 2.0 * kPi);
            const Rgba pulseColor{
                (72.0 + (255.0 - 72.0) * commitPulse) / 255.0,
                (200.0 + (180.0 - 200.0) * commitPulse) / 255.0,
                (168.0 + (72.0 - 168.0) * commitPulse) / 255.0,
                1.0
            };
            drawPill(layout.btnBitwigCommit, "Clip...", true, hoverZone == UiHitZone::BtnBitwigCommit, pulseColor);
        } else {
            drawPill(layout.btnBitwigCommit, "\xE2\x86\x92""Clip", scope.bridgeLinked, hoverZone == UiHitZone::BtnBitwigCommit, teal);
        }
    }

    const Rgba bwGreen{ 90.0 / 255.0, 215.0 / 255.0, 130.0 / 255.0, 1.0 };
    const Rgba bwColor = scope.bridgeLinked ? bwGreen : frozenAmber;
    drawPill(layout.btnBitwigToggle, "BW", scope.bitwigBridgeEnabled, hoverZone == UiHitZone::BtnBitwigToggle, bwColor);

    // ---- 64-bar logarithmic strip background ----
    addRoundedRectPath(cr_, layout.stripRect, 6.0);
    setColor(cr_, 16, 18, 22);
    cairo_fill(cr_);

    const float stripL = layout.stripRect.left;
    const float stripW = layout.stripRect.right - layout.stripRect.left;
    const float mainT = layout.mainZoneRect.top;
    const float mainB = layout.mainZoneRect.bottom;
    const float mainH = mainB - mainT;
    const float mainMidY = mainT + mainH * 0.5f;

    // Vertical log gridlines & labels
    const double barBeats = (scope.barBeats > 0.0) ? scope.barBeats : 4.0;
    float minLabelLeft = layout.stripRect.right - 36.0f;
    cairo_set_line_width(cr_, 1.0);
    for (int s = 4; s < kNumLadderSteps; ++s) {
        const double b = stepBaseBeats(s, barBeats);
        const float gx = ageToPixelX(b, barBeats, stripL, stripW);
        const bool isBar = (s >= kStep1Bar);
        if (isBar) {
            setColor(cr_, 52, 58, 70, 0.9);
        } else {
            setColor(cr_, 36, 40, 48, 0.7);
        }
        cairo_move_to(cr_, gx, mainT);
        cairo_line_to(cr_, gx, layout.shiftRailRect.bottom);
        cairo_stroke(cr_);

        if (s >= 6) {
            constexpr float halfW = 24.0f;
            const float boxL = std::max(stripL + 2.0f, gx - halfW);
            const float boxR = boxL + halfW * 2.0f;
            if (boxR <= minLabelLeft) {
                char lbl[24];
                formatStepLabel(s, scope.beatsMultiplier, lbl, sizeof(lbl));
                setColor(cr_, 120, 128, 142);
                drawTextCentered(cr_, { boxL, mainT + 2.0f, boxR, mainT + 16.0f },
                                 lbl, "Monospace", 10.0, CAIRO_FONT_WEIGHT_NORMAL);
                minLabelLeft = boxL - 2.0f;
            }
        }
    }

    // Active waveform (mirrored perceptual mu-law)
    const float binW = stripW / static_cast<float>(LogScopeSnapshot::kNumBins);
    const float halfWaveH = (mainH - 22.0f) * 0.45f;
    if (scope.previewingAudio) {
        setColor(cr_, 88, 196, 255, 0.85);
    } else {
        setColor(cr_, 76, 130, 168, 0.70);
    }
    for (int i = 0; i < LogScopeSnapshot::kNumBins; ++i) {
        const float mag = muLaw(scope.peakBins[i]);
        if (mag <= 0.004f) {
            continue;
        }
        const float x = stripL + static_cast<float>(i) * binW;
        const float h = std::max(1.0f, mag * halfWaveH);
        cairo_rectangle(cr_, x, mainMidY - h, std::max(1.0f, binW - 0.25f), h * 2.0f);
    }
    cairo_fill(cr_);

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
            const double alpha = clamp01(0.45 + 0.45 * (static_cast<double>(n.velocity) / 127.0));
            setColor(cr_, 255, 184, 77, alpha);
            cairo_rectangle(cr_, x0, y - noteH * 0.5f, x1 - x0, noteH);
            cairo_fill(cr_);
        }
    }

    // Active loop region highlight & playhead
    if (scope.previewActive) {
        const float lx0 = ageToPixelX(scope.loopStartAgeBeats, barBeats, stripL, stripW);
        const float lx1 = ageToPixelX(scope.loopEndAgeBeats, barBeats, stripL, stripW);
        const float phX = ageToPixelX(scope.playheadAgeBeats, barBeats, stripL, stripW);

        if (lx1 < layout.stripRect.right - 1.0f) {
            setColor(cr_, 240, 175, 65, 0.10);
            cairo_rectangle(cr_, lx1, mainT, layout.stripRect.right - lx1, mainH);
            cairo_fill(cr_);
        }

        if (!scope.loopPlaying) {
            setColor(cr_, 240, 175, 65, 0.12);
            cairo_rectangle(cr_, lx0, mainT, std::max(0.0f, lx1 - lx0), mainH);
            cairo_fill(cr_);

            setColor(cr_, 240, 175, 65, 0.75);
            cairo_set_line_width(cr_, 1.5);
            cairo_rectangle(cr_, lx0, mainT + 0.5f, std::max(0.0f, lx1 - lx0), std::max(0.0f, mainH - 1.0f));
            cairo_stroke(cr_);
        } else {
            setColor(cr_, 88, 196, 255, 0.18);
            cairo_rectangle(cr_, lx0, mainT, std::max(0.0f, lx1 - lx0), mainH);
            cairo_fill(cr_);

            if (scope.committing) {
                setColor(cr_, 72, 215, 172, 0.55 + 0.40 * commitPulse);
                cairo_set_line_width(cr_, 2.5);
            } else {
                setColor(cr_, 88, 196, 255, 0.95);
                cairo_set_line_width(cr_, 1.5);
            }
            cairo_rectangle(cr_, lx0, mainT + 0.5f, std::max(0.0f, lx1 - lx0), std::max(0.0f, mainH - 1.0f));
            cairo_stroke(cr_);
        }

        if (scope.loopPlaying) {
            setColor(cr_, 255, 255, 255, 0.95);
        } else {
            setColor(cr_, 240, 175, 65, 0.80);
        }
        cairo_set_line_width(cr_, 2.0);
        cairo_move_to(cr_, phX, mainT);
        cairo_line_to(cr_, phX, mainB);
        cairo_stroke(cr_);
    }

    // NOW edge label
    setColor(cr_, 220, 230, 245);
    drawTextCentered(cr_, { layout.stripRect.right - 34.0f, mainT + 2.0f, layout.stripRect.right - 2.0f, mainT + 16.0f },
                     "NOW", "Monospace", 10.0, CAIRO_FONT_WEIGHT_NORMAL);

    // ---- Bottom 28% Window Shift rail ----
    setColor(cr_, 26, 29, 36, 0.95);
    cairo_rectangle(cr_, layout.shiftRailRect.left, layout.shiftRailRect.top,
                    layout.shiftRailRect.right - layout.shiftRailRect.left,
                    layout.shiftRailRect.bottom - layout.shiftRailRect.top);
    cairo_fill(cr_);

    setColor(cr_, 52, 58, 70);
    cairo_set_line_width(cr_, 1.0);
    cairo_move_to(cr_, layout.shiftRailRect.left, layout.shiftRailRect.top);
    cairo_line_to(cr_, layout.shiftRailRect.right, layout.shiftRailRect.top);
    cairo_stroke(cr_);

    const float railMidY = (layout.shiftRailRect.top + layout.shiftRailRect.bottom) * 0.5f;
    char shiftText[128];
    if (scope.previewActive) {
        char activeLbl[24];
        formatStepLabel(scope.activeStep, scope.beatsMultiplier, activeLbl, sizeof(activeLbl));
        const char* stateSuffix = !scope.loopPlaying ? "   |   PAUSED"
                                : (!scope.hostPlaying ? "   |   FREE PLAY" : "");
        std::snprintf(shiftText, sizeof(shiftText), "WINDOW SHIFT: %+.2f bt   |   %s  %.1f BPM%s",
                      scope.shiftBeats,
                      activeLbl,
                      scope.bpm,
                      stateSuffix);
    } else {
        std::snprintf(shiftText, sizeof(shiftText), "WINDOW SHIFT RAIL (drag while previewing)   |   %.1f BPM   |   Click strip to loop, drag 'Drag' to DAW",
                      scope.bpm);
    }
    if (hoverZone == UiHitZone::StripShiftRail) {
        setColor(cr_, 235, 240, 248);
    } else {
        setColor(cr_, 145, 155, 170);
    }
    drawTextCentered(cr_, { layout.shiftRailRect.left, railMidY - 10.0f, layout.shiftRailRect.right, railMidY + 10.0f },
                     shiftText, "Sans", 11.0, CAIRO_FONT_WEIGHT_NORMAL);

    // Outer strip border
    addRoundedRectPath(cr_, layout.stripRect, 6.0);
    setColor(cr_, 58, 64, 76);
    cairo_set_line_width(cr_, 1.0);
    cairo_stroke(cr_);

    cairo_restore(cr_);
    cairo_pop_group_to_source(cr_);
    cairo_paint(cr_);
    cairo_surface_flush(surface_);
}

} // namespace retrocap
