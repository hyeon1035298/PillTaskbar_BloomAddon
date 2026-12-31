// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <shellapi.h>

#include <string>

#include "edge.h"
#include "names.h"

namespace own::tray {
inline HWND Main();
inline bool State(HWND bar, DWORD message, DWORD& flags);
}  // namespace own::tray

namespace own::tray::region {

// An empty region hides pixels, not the strip reserved for maximized windows. Keep a loan on
// that same HWND, under the veil's ownership and lock. Never replay it on a replacement shell.
inline constexpr wchar_t kWorkMonitor[] = L"PillTaskbar.Own.Veil.WorkMonitor";
inline constexpr wchar_t kWorkEdge[] = L"PillTaskbar.Own.Veil.WorkEdge";

struct WorkEdge {
    HMONITOR monitor{};
    MONITORINFO info{sizeof(info), {}, {}, 0};
    Edge edge{};
    LONG RECT::* side{};
    LONG fixed{};

    enum class Layout { kUnavailable, kOther, kFullEdge };

    // A main tray must still span a primary edge, a secondary one its own display.
    // Neither a display role change nor an overlapping sliver authorizes a write.
    Layout Read(HWND bar) {
        DWORD shell = 0, pid = 0;
        RECT r{};
        if (!GetWindowThreadProcessId(GetShellWindow(), &shell) || !GetWindowThreadProcessId(bar, &pid))
            return Layout::kUnavailable;
        if (shell != pid) return Layout::kOther;
        if (!GetWindowRect(bar, &r) || IsRectEmpty(&r)) return Layout::kUnavailable;
        monitor = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return Layout::kUnavailable;
        wchar_t name[64];
        if (!GetClassNameW(bar, name, ARRAYSIZE(name))) return Layout::kUnavailable;
        if (wcscmp(name, (info.dwFlags & MONITORINFOF_PRIMARY) ? kTrayClass : kSecondTrayClass)) return Layout::kOther;
        const HANDLE owner = GetPropW(bar, L"TaskbarMonitor");
        if (owner && owner != monitor) return Layout::kOther;
        const RECT& m = info.rcMonitor;
        if (r.left == m.left && r.right == m.right) {
            if (r.top == m.top && r.bottom < m.bottom) {
                edge = Edge::kTop;
                side = &RECT::top;
                fixed = r.bottom;
            } else if (r.bottom == m.bottom && r.top > m.top) {
                edge = Edge::kBottom;
                side = &RECT::bottom;
                fixed = r.top;
            }
        } else if (r.top == m.top && r.bottom == m.bottom) {
            if (r.left == m.left && r.right < m.right) {
                edge = Edge::kLeft;
                side = &RECT::left;
                fixed = r.right;
            } else if (r.right == m.right && r.left > m.left) {
                edge = Edge::kRight;
                side = &RECT::right;
                fixed = r.left;
            }
        }
        if (!side) return Layout::kOther;
        RECT clipped{};
        if (!IntersectRect(&clipped, &info.rcWork, &m) || !EqualRect(&clipped, &info.rcWork))
            return Layout::kUnavailable;
        return Layout::kFullEdge;
    }

    // Screen-relative boundaries are positive even to the left of or above the primary display.
    HANDLE Mark() const {
        const LONG origin = edge == Edge::kLeft || edge == Edge::kRight ? info.rcMonitor.left : info.rcMonitor.top;
        return HANDLE((UINT_PTR(fixed - origin) << 2) | UINT_PTR(edge));
    }

    // A DPI change can move the inner boundary. The loan follows the monitor and edge,
    // but Set still requires an exact match between the fresh measurement and the write.
    bool Matches(HWND bar, HANDLE mark) const {
        return mark && (UINT_PTR(mark) & 3) == UINT_PTR(edge) && GetPropW(bar, kWorkMonitor) == monitor;
    }

    // A changed work area is enough for the next maximize, but open maximized windows
    // cache the old rectangle. A broadcast would also ask Explorer to reserve its strip again.
    void TellMaximized(HWND bar) const {
        struct Change {
            HWND bar, desktop;
            HMONITOR monitor;
        } change{bar, GetShellWindow(), monitor};
        EnumWindows(
            [](HWND window, LPARAM data) -> BOOL {
                const auto& area = *reinterpret_cast<const Change*>(data);
                DWORD pid = 0;
                if (window != area.bar && window != area.desktop && IsWindowVisible(window) && IsZoomed(window) &&
                    !IsIconic(window) && MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == area.monitor &&
                    GetWindowThreadProcessId(window, &pid) && pid != GetCurrentProcessId())
                    SendNotifyMessageW(window, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
                return TRUE;
            },
            LPARAM(&change));
    }

    enum class Write { kRefused, kConfirmed, kUnverified };

    Write Set(HWND bar, LONG boundary) const {
        RECT next = info.rcWork;
        next.*side = boundary;
        WorkEdge now;
        if (IsRectEmpty(&next) || now.Read(bar) != Layout::kFullEdge || now.monitor != monitor ||
            now.Mark() != Mark() || !EqualRect(&now.info.rcMonitor, &info.rcMonitor) ||
            !EqualRect(&now.info.rcWork, &info.rcWork))
            return Write::kRefused;
        // No profile write or WM_SETTINGCHANGE broadcast. The rectangle selects exactly one monitor.
        if (!SystemParametersInfoW(SPI_SETWORKAREA, 0, &next, 0)) return Write::kRefused;
        MONITORINFO after{sizeof(after), {}, {}, 0};
        if (!GetMonitorInfoW(monitor, &after)) return Write::kUnverified;
        if (after.rcWork.*side != boundary) return Write::kRefused;
        if (info.rcWork.*side != boundary) TellMaximized(bar);
        return Write::kConfirmed;
    }
};

inline void ForgetWorkArea(HWND bar) {
    RemovePropW(bar, kWorkEdge);
    RemovePropW(bar, kWorkMonitor);
}

// A compatibility host can recover a stand-in without having the bar's process DPI awareness.
// Window bounds, the monitor and the submitted work rectangle must all be in physical pixels.
struct PhysicalPixels {
    DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~PhysicalPixels() {
        if (previous) SetThreadDpiAwarenessContext(previous);
    }
};

inline bool RestoreWorkArea(HWND bar) {
    const HANDLE mark = GetPropW(bar, kWorkEdge);
    if (mark) {
        DWORD flags = 0;
        // Windows has one auto-hide state. Only the primary tray accepts the state message.
        if (!State(Main(), ABM_GETSTATE, flags)) return false;
        if (!(flags & ABS_AUTOHIDE)) {
            PhysicalPixels pixels;
            WorkEdge area;
            if (!pixels.previous) return false;
            const auto layout = area.Read(bar);
            if (layout == WorkEdge::Layout::kUnavailable) return false;
            // A later reservation on this edge wins. Rebuild the other three sides from today's
            // work area, not a saved rectangle: unrelated toolbars can appear during the loan.
            if (layout == WorkEdge::Layout::kFullEdge && area.Matches(bar, mark) &&
                area.info.rcWork.*area.side == area.info.rcMonitor.*area.side &&
                area.Set(bar, area.fixed) != WorkEdge::Write::kConfirmed)
                return false;
        }
    }
    if (mark || GetPropW(bar, kWorkMonitor)) ForgetWorkArea(bar);
    return true;
}

// An HRGN belongs to its process. Keep the window-relative pixels on the HWND instead, so even the host
// can put them back after losing both processes. Leave unusually complex regions to Windows.
inline constexpr wchar_t kCount[] = L"PillTaskbar.Own.Veil.Rectangles";
inline constexpr DWORD kMaxRects = 64;

inline std::wstring Part(DWORD index) {
    return L"PillTaskbar.Own.Veil.Coordinate." + std::to_wstring(index);
}

struct Region {
    HRGN handle = CreateRectRgn(0, 0, 0, 0);
    Region() = default;
    Region(const Region&) = delete;
    Region& operator=(const Region&) = delete;
    ~Region() {
        if (handle) DeleteObject(handle);
    }
    bool Apply(HWND bar) {
        if (!handle || !SetWindowRgn(bar, handle, TRUE)) return false;
        handle = nullptr;  // Windows owns it from here.
        return true;
    }
};

inline void Forget(HWND bar) {
    const auto count = UINT_PTR(GetPropW(bar, kCount));
    if (!count) return;
    if (count <= kMaxRects)
        for (DWORD i = 0; i < count * 4; ++i) RemovePropW(bar, Part(i).c_str());
    RemovePropW(bar, kCount);
}

inline bool Save(HWND bar, HRGN shape) {
    struct {
        RGNDATAHEADER header;
        RECT rects[kMaxRects];
    } data{};
    if (!GetRegionData(shape, sizeof(data), reinterpret_cast<RGNDATA*>(&data))) return false;
    const DWORD count = data.header.nCount;
    // The count goes first so an interrupted save can be cleaned up before any new veil.
    if (!count || count > kMaxRects || !SetPropW(bar, kCount, HANDLE(UINT_PTR(count)))) return false;
    DWORD index = 0;
    for (DWORD i = 0; i < count; ++i) {
        const RECT& r = data.rects[i];
        for (LONG coordinate : {r.left, r.top, r.right, r.bottom}) {
            // GDI coordinates are signed; reserve zero for a missing property without scaling or clipping.
            const DWORD value = DWORD(coordinate) ^ 0x80000000u;
            if (!value || !SetPropW(bar, Part(index++).c_str(), HANDLE(UINT_PTR(value)))) return false;
        }
    }
    return true;
}

inline bool Restore(HWND bar) {
    const auto count = UINT_PTR(GetPropW(bar, kCount));
    if (!count) return SetWindowRgn(bar, nullptr, TRUE) != 0;
    if (count > kMaxRects) return false;
    Region shape, part;
    if (!shape.handle || !part.handle) return false;
    DWORD index = 0;
    for (DWORD i = 0; i < count; ++i) {
        RECT r;
        for (LONG* coordinate : {&r.left, &r.top, &r.right, &r.bottom}) {
            const HANDLE value = GetPropW(bar, Part(index++).c_str());
            if (!value) return false;
            *coordinate = LONG(DWORD(UINT_PTR(value)) ^ 0x80000000u);
        }
        if (IsRectEmpty(&r) || !SetRectRgn(part.handle, r.left, r.top, r.right, r.bottom) ||
            CombineRgn(shape.handle, shape.handle, part.handle, RGN_OR) == ERROR)
            return false;
    }
    // Rebuilding a complex shape takes several calls. Do not overwrite a new region supplied meanwhile.
    RECT box;
    return GetWindowRgnBox(bar, &box) != NULLREGION || shape.Apply(bar);
}

}  // namespace own::tray::region
