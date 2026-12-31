// SPDX-License-Identifier: GPL-3.0-only
// The window's shadows for an add-on whose window is a XAML flyout over the taskbar. They were
// made for Bloom's `dew` style, hence the names; each theme passes its own DewForm.
// Each add-on keeps what is its own: the shadows' form and colours for its style and theme, and
// the WinEvent callback that hands its DewShade the moves of the flyout's window
// (DewShade::popup).
//
// The shadows are drawn in a window of their own that lies around the flyout's: layered, so
// only the shadows show, and passed through by the mouse, so a press on a shadow reaches what
// is under it, the taskbar's buttons among them. Room for them inside the flyout would take
// those presses and could not reach over the taskbar at all. The window stands over the
// flyout's and is clear where the glass is, so the glass does not blur its own shadows into
// itself.
//
// For mods: Wh_Log comes from windhawk_api.h, which the build includes first.
#pragma once

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.h>

#include "win_event_hooks.h"

namespace bloom {

// The window's corner where a DewForm gives no other: the shadows follow its curve.
inline constexpr double kDewWindow = 16;

// One shadow, in the terms of a CSS box-shadow and in DIPs: how far down it lies, how far it
// fades out from there (twice a Gaussian's deviation), and how much its shape is larger than the
// glass on each side (smaller when below 0).
struct DewCast {
    double down, blur, spread = 0;
};
inline constexpr DewCast kDewWide{28, 70}, kDewFoot{2, 8};
// How far the shadows' window reaches past a shadow's shape, in that shadow's blurs. At one blur
// the wide shadow still darkens white by about 3 levels, a straight cut that shows; here it is
// under half a level.
inline constexpr double kDewReach = 1.35;

// What casts: the window's corner and its two shadows, the wide one under it and the short one
// at its foot. A style with one shadow gives it as `wide` and leaves the foot's colour clear.
struct DewForm {
    double corner = kDewWindow;
    DewCast wide = kDewWide, foot = kDewFoot;
};

// The shadows' colours in a theme (0xAARRGGBB). Both are drawn in the wide one's colour; the
// foot's gives its alpha. One whose alpha is 0 is not drawn and takes no room.
struct DewShadows {
    uint32_t wide, foot;
};

// How many pixels the shadows take past each side of the window, `scale` pixels to a DIP.
inline RECT ShadeRoom(const DewForm& form, const DewShadows& ink, double scale) {
    RECT room{};
    for (auto [cast, colour] : {std::pair{form.wide, ink.wide}, std::pair{form.foot, ink.foot}}) {
        if (!(colour >> 24)) continue;
        double reach = cast.blur * kDewReach + cast.spread;
        LONG side = std::max(std::lround(reach * scale), 0L);
        room.left = std::max(room.left, side);
        room.right = std::max(room.right, side);
        room.top = std::max(room.top, std::lround((reach - cast.down) * scale));
        room.bottom = std::max(room.bottom, std::lround((reach + cast.down) * scale));
    }
    return room;
}

// Draws the shadows of a window of `width` by `height` pixels, whose glass lies a DIP inside its
// outline, into `bits`: premultiplied BGRA, the top row first, as large as the window with `room`
// round it. Clear on the glass. A shadow is the glass's shape blurred: the wide one's corners are
// lost in its blur, so it is the box's two blurred edges multiplied; the short one keeps the
// corners, as the blur of the distance to the rounded box. Against a true blur the wide one is
// within 2 of 255 levels at a corner of 16, and within 5 with a corner of 28 under a blur of 40.
inline void DrawShade(uint32_t* bits,
                      LONG width,
                      LONG height,
                      const RECT& room,
                      double scale,
                      const DewForm& form,
                      const DewShadows& ink) {
    SIZE size{width + room.left + room.right, height + room.top + room.bottom};
    // The glass in the bitmap, as its middle, its half size less the corner, and the corner.
    double cx = room.left + width / 2.0, cy = room.top + height / 2.0, corner = form.corner * scale;
    double hx = width / 2.0 - scale - corner, hy = height / 2.0 - scale - corner;
    // How far a point is outside the glass moved `down`; negative inside it.
    auto outside = [&](double x, double y, double down) {
        double qx = std::abs(x - cx) - hx, qy = std::abs(y - cy - down) - hy;
        return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - corner;
    };
    // What a blur that fades over `blur` leaves of a shape `beyond` its edge.
    auto left = [](double beyond, double blur) { return 0.5 * std::erfc(beyond / (blur / 2 * 1.4142135623730951)); };
    double wideBlur = form.wide.blur * scale, footBlur = form.foot.blur * scale;
    double wideSpread = form.wide.spread * scale, footSpread = form.foot.spread * scale;
    // The short shadow is left out past footReach from the glass. There it lies more than
    // 4.5 of its blurs out from its shape moved down (a distance changes by no more than the
    // move), where it leaves under half of erfc(6.36), about 1e-19: below 2^-54, which
    // `1 - foot` rounds to 1 exactly, so every pixel comes out as it would with it.
    double footReach = 4.5 * footBlur + form.foot.down * scale + footSpread;
    std::vector<double> across(size.cx), along(size.cy);
    for (LONG x = 0; x < size.cx; x++)
        across[x] = left(std::abs(x + 0.5 - cx) - hx - corner - wideSpread, wideBlur) -
                    left(std::abs(x + 0.5 - cx) + hx + corner + wideSpread, wideBlur);
    for (LONG y = 0; y < size.cy; y++) {
        double from = y + 0.5 - cy - form.wide.down * scale;
        along[y] = left(std::abs(from) - hy - corner - wideSpread, wideBlur) -
                   left(std::abs(from) + hy + corner + wideSpread, wideBlur);
    }
    double wideAlpha = (ink.wide >> 24) / 255.0, footAlpha = (ink.foot >> 24) / 255.0;
    double red = (ink.wide >> 16 & 0xFF), green = (ink.wide >> 8 & 0xFF), blue = (ink.wide & 0xFF);
    for (LONG y = 0; y < size.cy; y++) {
        for (LONG x = 0; x < size.cx; x++) {
            double beyond = outside(x + 0.5, y + 0.5, 0);
            double clear = std::clamp(beyond + 0.5, 0.0, 1.0);  // 0 on the glass
            uint32_t pixel = 0;
            if (clear > 0) {
                double wide = wideAlpha > 0 ? wideAlpha * across[x] * along[y] : 0;
                double foot = 0;
                if (footAlpha > 0 && beyond <= footReach)
                    foot = footAlpha * left(outside(x + 0.5, y + 0.5, form.foot.down * scale) - footSpread, footBlur);
                double a = (1 - (1 - wide) * (1 - foot)) * clear;
                pixel = uint32_t(a * 255 + 0.5) << 24 | uint32_t(a * red + 0.5) << 16 | uint32_t(a * green + 0.5) << 8 |
                        uint32_t(a * blue + 0.5);
            }
            bits[y * size.cx + x] = pixel;
        }
    }
}

// This thread's XAML popup windows: flyouts and tooltips.
template <class F>
void EachPopupWindow(F&& each) {
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND window, LPARAM param) -> BOOL {
            wchar_t name[32];
            if (GetClassNameW(window, name, ARRAYSIZE(name)) && wcscmp(name, L"Xaml_WindowedPopupClass") == 0)
                (*static_cast<std::remove_reference_t<F>*>(reinterpret_cast<void*>(param)))(window);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(static_cast<void*>(&each)));
}

// The flyout's own window: the smallest of this thread's popup windows that can hold its
// content. XAML can make the window larger than what it holds: explorer's leaves room for a
// shadow, a little above the content, more beside it and most below.
inline HWND PopupWindowOf(const winrt::Windows::UI::Xaml::FrameworkElement& content) {
    double scale = 1;
    try {
        if (auto root = content.XamlRoot()) scale = root.RasterizationScale();
    } catch (...) {
    }
    LONG width = std::lround(content.ActualWidth() * scale), height = std::lround(content.ActualHeight() * scale);
    HWND found = nullptr;
    LONG least = 0;
    EachPopupWindow([&](HWND window) {
        RECT r;
        if (!IsWindowVisible(window) || !GetWindowRect(window, &r) || r.right - r.left < width - 2 ||
            r.bottom - r.top < height - 2)
            return;
        LONG area = (r.right - r.left) * (r.bottom - r.top);
        if (found && area >= least) return;
        found = window;
        least = area;
    });
    return found;
}

// Whether `content` lies in the window at `r` on the screen, give or take a pixel of rounding,
// and then how far in from the window's edges (`inset`). Its place on the screen is its place
// in the taskbar's XAML root, which begins at the taskbar window's corner.
inline bool LiesIn(const winrt::Windows::UI::Xaml::FrameworkElement& content,
                   HWND taskbar,
                   const RECT& r,
                   RECT& inset) {
    RECT bar;
    try {
        auto root = content.XamlRoot();
        if (!root || !GetWindowRect(taskbar, &bar)) return false;
        double scale = root.RasterizationScale();
        auto box = content.TransformToVisual(nullptr).TransformBounds(
            {0, 0, float(content.ActualWidth()), float(content.ActualHeight())});
        RECT b{bar.left + std::lround(box.X * scale), bar.top + std::lround(box.Y * scale),
               bar.left + std::lround((box.X + box.Width) * scale),
               bar.top + std::lround((box.Y + box.Height) * scale)};
        if (b.left < r.left - 1 || b.top < r.top - 1 || b.right > r.right + 1 || b.bottom > r.bottom + 1) return false;
        inset = {std::max(b.left - r.left, 0L), std::max(b.top - r.top, 0L), std::max(r.right - b.right, 0L),
                 std::max(r.bottom - b.bottom, 0L)};
        return true;
    } catch (...) {
        return false;
    }
}

// The shadows of one flyout, from Show until Drop. The add-on calls Follow from its WinEvent
// callback when the window that moved is `popup`.
struct DewShade {
    HWND window = nullptr, popup = nullptr;  // the shadows' window, and the flyout's, which it follows
    HWND taskbar = nullptr;                  // the flyout's, whose XAML root holds the bubble
    winrt::Windows::UI::Xaml::FrameworkElement bubble{nullptr};  // the bubble, until it is found in the flyout's window
    RECT inset{};                                                // then how far in from that window's edges it lies
    DewShadows ink{};
    DewForm form;
    RECT drawn{};      // the flyout's window as the shadows were last laid around it
    double scale = 1;  // the flyout's pixels to a DIP
    HWINEVENTHOOK moves = nullptr;
    // They come in over kFadeMs once the window, which fades in itself, has begun to show:
    // before that they would stand around nothing.
    static constexpr double kFadeAfterMs = 110, kFadeMs = 170;
    BYTE alpha = 0;
    ULONGLONG shownAt = 0;
    winrt::Windows::System::DispatcherQueueTimer fade{nullptr};
    winrt::Windows::System::DispatcherQueueTimer::Tick_revoker fadeTick;

    DewShade() = default;
    DewShade(const DewShade&) = delete;
    DewShade& operator=(const DewShade&) = delete;
    ~DewShade() { Drop(); }

    // Once the flyout holding `content` has opened from `bar`. `moved` is the add-on's WinEvent
    // callback, `queue` the thread's, which times the fade (without one the shadows show at once).
    // `shape` is the window's corner and shadows in its style, `of` their colours.
    void Show(const winrt::Windows::UI::Xaml::FrameworkElement& content,
              HWND bar,
              DewShadows of,
              WINEVENTPROC moved,
              const winrt::Windows::System::DispatcherQueue& queue,
              const DewForm& shape = {}) {
        Drop();
        popup = PopupWindowOf(content);
        if (!popup) {
            Wh_Log(L"no flyout window to lay the shadows around");
            return;
        }
        window =
            CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            L"STATIC", nullptr, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
        if (!window) {
            Wh_Log(L"no shadow window: %u", GetLastError());
            return;
        }
        ink = of;
        form = shape;
        bubble = content;
        taskbar = bar;
        try {
            if (auto root = content.XamlRoot()) scale = root.RasterizationScale();
        } catch (...) {
        }
        moves = events::Watch(EVENT_OBJECT_HIDE, EVENT_OBJECT_LOCATIONCHANGE, moved, GetCurrentProcessId(),
                              GetCurrentThreadId());
        shownAt = GetTickCount64();
        if (queue) {
            fade = queue.CreateTimer();
            fade.Interval(std::chrono::milliseconds(16));
            fadeTick = fade.Tick(winrt::auto_revoke, [this](auto&&, auto&&) { Fade(); });
            fade.Start();
        } else {
            alpha = 255;
        }
        Follow();
    }

    // The flyout's window moved, changed size or went.
    void Follow() {
        if (!window) return;
        RECT r;
        if (!IsWindowVisible(popup) || !GetWindowRect(popup, &r)) {
            ShowWindow(window, SW_HIDE);
            drawn = {};
            return;
        }
        if (EqualRect(&r, &drawn)) return;
        // As it opens the window can stand apart from the bubble until XAML moves it there.
        if (bubble) {
            if (!LiesIn(bubble, taskbar, r, inset)) return;
            bubble = nullptr;
        }
        Draw({r.left + inset.left, r.top + inset.top, r.right - inset.right, r.bottom - inset.bottom});
        drawn = r;
    }

    void Drop() {
        if (fade) fade.Stop();
        fadeTick.revoke();
        fade = nullptr;
        events::Drop(moves);
        if (window) DestroyWindow(window);
        moves = nullptr;
        window = popup = taskbar = nullptr;
        bubble = nullptr;
        inset = drawn = {};
        alpha = 0;
    }

private:
    void Fade() {
        double done = std::clamp((double(GetTickCount64() - shownAt) - kFadeAfterMs) / kFadeMs, 0.0, 1.0);
        alpha = BYTE(255 * done * done * (3 - 2 * done) + 0.5);
        if (window) {
            BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
            UpdateLayeredWindow(window, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
        }
        if (done >= 1 && fade) fade.Stop();
    }

    // The shadows of the bubble at `r` on the screen (DrawShade), laid around it.
    void Draw(const RECT& r) {
        LONG width = r.right - r.left, height = r.bottom - r.top;
        // No further than the monitor's edge, so they do not lie on the next monitor.
        RECT room = ShadeRoom(form, ink, scale);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) {
            room.left = std::clamp(r.left - mi.rcMonitor.left, 0L, room.left);
            room.top = std::clamp(r.top - mi.rcMonitor.top, 0L, room.top);
            room.right = std::clamp(mi.rcMonitor.right - r.right, 0L, room.right);
            room.bottom = std::clamp(mi.rcMonitor.bottom - r.bottom, 0L, room.bottom);
        }
        SIZE size{width + room.left + room.right, height + room.top + room.bottom};
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB};
        void* memory = nullptr;
        HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &memory, nullptr, 0);
        if (!bitmap) return;
        DrawShade(static_cast<uint32_t*>(memory), width, height, room, scale, form, ink);

        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, bitmap);
        POINT at{r.left - room.left, r.top - room.top}, source{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
        UpdateLayeredWindow(window, nullptr, &at, &size, dc, &source, 0, &blend, ULW_ALPHA);
        SelectObject(dc, old);
        DeleteDC(dc);
        DeleteObject(bitmap);
        if (!IsWindowVisible(window))
            SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
};

}  // namespace bloom
