// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <optional>

#include "popup_island.h"

#include "names.h"
#include "popups.h"

namespace bloom::widget {

HWND AtPoint(POINT point, PCWSTR name) {
    HWND top = GetAncestor(WindowFromPoint(point), GA_ROOT);
    wchar_t cls[128];
    return top && GetClassNameW(top, cls, ARRAYSIZE(cls)) && !wcscmp(cls, name) ? top : nullptr;
}

enum class Edge { Bottom, Top, Left, Right };

struct Placement {
    RECT bar;
    bool vertical;
};

// At a corner the nearest edge can be the wrong one. Prefer the orientation and inner
// boundary of the actual bar under the press. Overflow icons fall back to the work area.
Placement Place(POINT point, const MONITORINFO& monitor, UINT dpi) {
    const RECT& m = monitor.rcMonitor;
    const RECT& work = monitor.rcWork;
    LONG x = std::min(point.x - m.left, m.right - point.x);
    LONG y = std::min(point.y - m.top, m.bottom - point.y);
    bool side = x < y;
    RECT visible{};
    HWND bar = AtPoint(point, own::kPillClass);
    bool pill = bar != nullptr;
    if (!bar) bar = AtPoint(point, own::kTrayClass);
    if (!bar) bar = AtPoint(point, own::kSecondTrayClass);
    // A keyboard press names the resting cell; a posted click may name a slice already gone.
    // Only recover a visible pill covering that cell on this monitor.
    if (!bar) {
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, own::kPillClass, nullptr));) {
            const auto resting = ULONG_PTR(GetPropW(w, own::kPillDepth));
            const LONG depth = LOWORD(resting);
            if (!depth || !IsWindowVisible(w) || !GetWindowRect(w, &visible) ||
                MonitorFromWindow(w, MONITOR_DEFAULTTONULL) != MonitorFromPoint(point, MONITOR_DEFAULTTONULL))
                continue;
            if (HIWORD(resting)) {
                if (x >= depth || point.y < visible.top || point.y >= visible.bottom ||
                    std::abs(point.x - visible.left) > depth)
                    continue;
            } else if (y >= depth || point.x < visible.left || point.x >= visible.right ||
                       std::abs(point.y - visible.top) > depth)
                continue;
            bar = w;
            pill = true;
            break;
        }
    }
    if (bar && GetWindowRect(bar, &visible)) {
        side = visible.bottom - visible.top > visible.right - visible.left;
        if (pill) {
            // During a slide the HWND is only a clipped slice. Older pills expose no resting depth.
            const auto resting = ULONG_PTR(GetPropW(bar, own::kPillDepth));
            const LONG depth = LOWORD(resting);
            if (depth) side = HIWORD(resting) != 0;
            // The strip anchors the outside of the Bubble, not its painted edge.
            const LONG inset = std::lround(ui::kBubbleEdge * dpi / 96.0);
            RECT r = m;
            if (side) {
                if (point.x - m.left < m.right - point.x)
                    r.right = std::clamp((depth ? m.left + depth : visible.right) - inset, m.left + 1, m.right);
                else
                    r.left = std::clamp((depth ? m.right - depth : visible.left) + inset, m.left, m.right - 1);
            } else {
                if (point.y - m.top < m.bottom - point.y)
                    r.bottom = std::clamp((depth ? m.top + depth : visible.bottom) - inset, m.top + 1, m.bottom);
                else
                    r.top = std::clamp((depth ? m.bottom - depth : visible.top) + inset, m.top, m.bottom - 1);
            }
            return {r, side};
        }
    } else {
        bool horizontalInset = work.top > m.top || work.bottom < m.bottom;
        bool verticalInset = work.left > m.left || work.right < m.right;
        if (horizontalInset != verticalInset) side = verticalInset;
        // An overflow menu can put the icon well inside the work area.
        LONG inset = MulDiv(12, dpi, 96);
        visible = {point.x - inset, point.y - inset, point.x + inset, point.y + inset};
    }
    Edge edge = side ? (point.x - m.left < m.right - point.x ? Edge::Left : Edge::Right)
                     : (point.y - m.top < m.bottom - point.y ? Edge::Top : Edge::Bottom);
    LONG depth = MulDiv(40, dpi, 96);
    RECT r = m;
    switch (edge) {
        case Edge::Top:
            r.bottom = std::max({work.top, visible.bottom, m.top + depth});
            break;
        case Edge::Bottom:
            r.top = std::min({work.bottom, visible.top, m.bottom - depth});
            break;
        case Edge::Left:
            r.right = std::max({work.left, visible.right, m.left + depth});
            break;
        case Edge::Right:
            r.left = std::min({work.right, visible.left, m.right - depth});
            break;
    }
    return {r, side};
}

class Island {
    own::popup::Island host;
    winrt::com_ptr<IDesktopWindowXamlSourceNative2> keyboard;
    // The process has one strip. Revocation cannot recall a Changed already being delivered.
    inline static wux::XamlRoot::Changed_revoker resized;
    inline static unsigned request = 0;
#ifdef BLOOM_WIDGET_MEMORY
    using Target = Meter;
    static std::optional<Target> Showing() { return g_panel ? ShownMeter() : std::nullopt; }
    static bool Fading() { return g_panel && g_panel->dismissing; }
    static void Activate(Widget& w, Target target) { TogglePanel(w, target); }
#else
    enum class Target { kPanel };
    inline static bool fading = false;
    static std::optional<Target> Showing() { return g_panel ? std::optional{Target::kPanel} : std::nullopt; }
    static bool Fading() { return g_panel && fading; }
    static void Activate(Widget& w, Target) {
        TogglePanel(w);
        if (!g_panel) return;
        fading = false;
        g_panel->flyout.Closing([](wf::IInspectable const& sender, auto&&) {
            if (g_panel && g_panel->flyout == sender.try_as<wuxc::Flyout>()) fading = true;
        });
    }
#endif
    inline static Target pending{};
    struct Press {
        unsigned slot;
        std::optional<Target> open;
        bool twice;
    };
    std::optional<Press> down;
    std::optional<Target> toggled;

    static void Cancel() {
        ++request;
        resized.revoke();
    }

    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        // The anchor may temporarily be foreground. Alt+F4 dismisses the panel, not the engine.
        const bool pendingClose = resized && message == own::popups::DismissMessage() && HWND(wp) == window &&
                                  MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) == HMONITOR(lp);
        if (message == WM_CLOSE || pendingClose || own::popups::Dismiss(hwnd, message, wp, lp)) {
            Cancel();
            if (!g_unloading) {
                ClosePanel();
                if (message != WM_CLOSE) g_panelClosedAt = 0;  // A different control requested the dismissal.
            }
            return 0;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }

public:
    void Create(HINSTANCE app) {
        host.Create(app, L"Bloom.Widget.Anchor." WH_MOD_ID, Proc);
        strip = host.strip;
        keyboard = host.source.try_as<IDesktopWindowXamlSourceNative2>();
        wuxc::Canvas root;
        tray = wuxc::StackPanel();
        tray.Orientation(wuxc::Orientation::Horizontal);
        root.Children().Append(tray);
        host.Show(root);
    }

    void ButtonDown(unsigned slot, bool twice) {
        auto open = Showing();
        // Explorer may forward the press only after the dismissed panel has finished fading.
        if (!open && g_panelClosedAt && GetTickCount64() - g_panelClosedAt < 300) {
#ifdef BLOOM_WIDGET_MEMORY
            open = g_closedMeter;
#else
            open = Target::kPanel;
#endif
        }
        down = Press{slot, open, twice};
    }

    void Primary(POINT point, unsigned slot, bool keyboard) {
        const auto press = std::exchange(down, {});
        const auto closed = std::exchange(toggled, {});
        auto& w = *g_widgets.front();
#ifdef BLOOM_WIDGET_MEMORY
        if (slot >= w.icons.size()) return;
        const auto target = w.icons[slot].meter;
#else
        const auto target = Target::kPanel;
#endif
        const auto screen = MonitorFromPoint(point, MONITOR_DEFAULTTONULL);
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(screen, &monitor)) return;
        const bool moved = MonitorFromWindow(strip, MONITOR_DEFAULTTONULL) != screen;
        if (resized) {
            Cancel();
            if (!moved && pending == target) return;
        }
        const bool pill = AtPoint(point, own::kPillClass) != nullptr;
        const bool paired = !keyboard && press && press->slot == slot;
        // Windows can dismiss on button-down, long before NIN_SELECT. A pill never takes focus.
        if (!moved && paired && press->twice && closed == target) return;
        if (!moved && !pill && paired && press->open == target) {
            if (Showing() == target) ClosePanel();
            toggled = target;
            return;
        }
        if (moved || (pill && Fading())) ClosePanel();
        if (Showing() == target) {
            toggled = target;
            ClosePanel();
            return;
        }
        if (g_panel) return Activate(w, target);
        // Keep the shell's short dismissal grace only for a selection without a matching press.
        if (moved || pill || paired) g_panelClosedAt = 0;
        pending = target;
        const auto current = ++request;
        // Moving between monitors updates the per-monitor DPI synchronously. Recompute the
        // reserved strip before laying out the XAML anchor in DIPs on the new monitor.
        UINT dpi = GetDpiForWindow(strip);
        for (int pass = 0; pass < 2; ++pass) {
            auto [r, side] = Place(point, monitor, dpi);
            int width = r.right - r.left, height = r.bottom - r.top;
            if (!SetWindowPos(strip, nullptr, r.left, r.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE)) return;
            UINT actual = GetDpiForWindow(strip);
            if (pass == 0 && actual != dpi) {
                dpi = actual;
                continue;
            }
            if (!SetWindowPos(host.child, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE)) return;
            tray.Orientation(side ? wuxc::Orientation::Vertical : wuxc::Orientation::Horizontal);
#ifdef BLOOM_WIDGET_MEMORY
            LayoutWidget(w);
#else
            w.column = side;
            w.fitted = true;
#endif
            tray.UpdateLayout();
            if (!actual) return;
            const double scale = actual / 96.0;
            const double x = side ? width * 0.5 : point.x - r.left;
            const double y = side ? point.y - r.top : height * 0.5;
            wuxc::Canvas::SetLeft(tray, x / scale - tray.ActualWidth() * 0.5);
            wuxc::Canvas::SetTop(tray, y / scale - tray.ActualHeight() * 0.5);
            tray.UpdateLayout();
            break;
        }
        SetForegroundWindow(strip);
        SetFocus(host.child);
        // UpdateLayout settles the tray, but the island's root can still have the previous
        // monitor's scale and strip size. ShowFlyout measures to that root's edge.
        auto root = w.root.XamlRoot();
        if (!root || current != request) return;
        host.WhenReady(root, resized, [current] {
            try {
                if (current != request) return;
                Cancel();
                if (!g_unloading && !g_panel && !g_widgets.empty()) Activate(*g_widgets.front(), pending);
            } catch (...) {
                if (current == request) Cancel();
                ClosePanel();
            }
        });
    }

    void Dispatch(MSG& message) {
        BOOL taken = FALSE;
        if (keyboard && SUCCEEDED(keyboard->PreTranslateMessage(&message, &taken)) && taken) return;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    ~Island() {
        Cancel();
        keyboard = nullptr;
        tray = nullptr;
        try {
            if (host.source) {
                host.source.Content(nullptr);
                host.source.Close();
            }
        } catch (...) {
        }
        if (strip) DestroyWindow(std::exchange(strip, nullptr));
    }
};

}  // namespace bloom::widget
