#pragma once

#include "dsp/RepeatLadder.h"

#include <algorithm>
#include <cmath>

namespace retrocap {

struct UiRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

inline bool pointInRect(const UiRect& r, float x, float y) noexcept {
    return r.right > r.left && r.bottom > r.top &&
           x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

enum class UiHitZone : int {
    None = 0,
    Btn1B,
    Btn2B,
    Btn4B,
    BtnHalve,
    BtnDouble,
    BtnPlayPause,
    BtnCancel,
    SliderBeats,
    BtnMode,
    BtnLatch,
    BtnThru,
    BtnXFade,
    BtnDragExport,
    BtnBitwigCommit,
    BtnBitwigToggle,
    StripMain,
    StripShiftRail
};

struct UiLayout {
    float width = 960.0f;
    float height = 260.0f;
    UiRect headerRect{};
    UiRect stripRect{};
    UiRect mainZoneRect{};
    UiRect shiftRailRect{};

    UiRect btn1B{};
    UiRect btn2B{};
    UiRect btn4B{};
    UiRect btnHalve{};
    UiRect btnDouble{};
    UiRect btnPlayPause{};
    UiRect btnCancel{};
    UiRect beatsSliderRect{};
    UiRect btnMode{};
    UiRect btnLatch{};
    UiRect btnThru{};
    UiRect btnXFade{};
    UiRect btnDragExport{};
    UiRect btnBitwigCommit{};
    UiRect btnBitwigToggle{};
};

inline UiLayout computeUiLayout(float dipW, float dipH, bool showBitwigCommit = false) noexcept {
    UiLayout l{};
    l.width = std::max(320.0f, dipW);
    l.height = std::max(140.0f, dipH);

    constexpr float kHeaderH = 38.0f;
    constexpr float kPad = 8.0f;
    constexpr float kBtnH = 22.0f;
    constexpr float kBtnY = (kHeaderH - kBtnH) * 0.5f;
    constexpr float kGap = 3.0f;

    l.headerRect = { 0.0f, 0.0f, l.width, kHeaderH };
    l.stripRect = { kPad, kHeaderH + 4.0f, l.width - kPad, l.height - kPad };

    const float stripH = std::max(60.0f, l.stripRect.bottom - l.stripRect.top);
    const float splitY = l.stripRect.top + stripH * 0.72f;
    l.mainZoneRect = { l.stripRect.left, l.stripRect.top, l.stripRect.right, splitY };
    l.shiftRailRect = { l.stripRect.left, splitY, l.stripRect.right, l.stripRect.bottom };

    // Pack header pills right-to-left so they stay anchored cleanly on resize.
    float rx = l.width - kPad;
    auto pushRight = [&](float w) -> UiRect {
        const UiRect r = { rx - w, kBtnY, rx, kBtnY + kBtnH };
        rx -= (w + kGap);
        return r;
    };

    l.btnBitwigToggle = pushRight(26.0f);
    if (showBitwigCommit) {
        l.btnBitwigCommit = pushRight(46.0f);
    }
    rx -= 4.0f;
    l.btnDragExport   = pushRight(64.0f);
    rx -= 4.0f;
    l.btnXFade        = pushRight(44.0f);
    l.btnThru         = pushRight(36.0f);
    l.btnLatch        = pushRight(40.0f);
    l.btnMode         = pushRight(40.0f);
    l.beatsSliderRect = pushRight(96.0f);
    rx -= 4.0f;
    l.btnCancel       = pushRight(44.0f);
    l.btnPlayPause    = pushRight(28.0f);
    l.btnDouble       = pushRight(26.0f);
    l.btnHalve        = pushRight(26.0f);
    l.btn4B           = pushRight(26.0f);
    l.btn2B           = pushRight(26.0f);
    l.btn1B           = pushRight(26.0f);

    return l;
}

inline UiHitZone hitTestUiLayout(const UiLayout& layout, float dipX, float dipY) noexcept {
    if (pointInRect(layout.btn1B, dipX, dipY)) return UiHitZone::Btn1B;
    if (pointInRect(layout.btn2B, dipX, dipY)) return UiHitZone::Btn2B;
    if (pointInRect(layout.btn4B, dipX, dipY)) return UiHitZone::Btn4B;
    if (pointInRect(layout.btnHalve, dipX, dipY)) return UiHitZone::BtnHalve;
    if (pointInRect(layout.btnDouble, dipX, dipY)) return UiHitZone::BtnDouble;
    if (pointInRect(layout.btnPlayPause, dipX, dipY)) return UiHitZone::BtnPlayPause;
    if (pointInRect(layout.btnCancel, dipX, dipY)) return UiHitZone::BtnCancel;
    if (pointInRect(layout.beatsSliderRect, dipX, dipY)) return UiHitZone::SliderBeats;
    if (pointInRect(layout.btnMode, dipX, dipY)) return UiHitZone::BtnMode;
    if (pointInRect(layout.btnLatch, dipX, dipY)) return UiHitZone::BtnLatch;
    if (pointInRect(layout.btnThru, dipX, dipY)) return UiHitZone::BtnThru;
    if (pointInRect(layout.btnXFade, dipX, dipY)) return UiHitZone::BtnXFade;
    if (pointInRect(layout.btnDragExport, dipX, dipY)) return UiHitZone::BtnDragExport;
    if (pointInRect(layout.btnBitwigCommit, dipX, dipY)) return UiHitZone::BtnBitwigCommit;
    if (pointInRect(layout.btnBitwigToggle, dipX, dipY)) return UiHitZone::BtnBitwigToggle;
    if (pointInRect(layout.mainZoneRect, dipX, dipY)) return UiHitZone::StripMain;
    if (pointInRect(layout.shiftRailRect, dipX, dipY)) return UiHitZone::StripShiftRail;
    return UiHitZone::None;
}

inline int beatsSliderValueAtX(const UiLayout& layout, float dipX) noexcept {
    const float trackL = layout.beatsSliderRect.left + 8.0f;
    const float trackR = layout.beatsSliderRect.right - 8.0f;
    const float trackW = std::max(1.0f, trackR - trackL);
    const float t = std::clamp((dipX - trackL) / trackW, 0.0f, 1.0f);
    // Reversed to match right-to-left strip: left = 8, right = 1.
    return clampBeatsMultiplier(8 - static_cast<int>(std::lround(t * 7.0f)));
}

} // namespace retrocap
