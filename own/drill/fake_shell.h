// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstring>
#include <map>

#include "isolation.h"

namespace drill::shell {

struct Monitor {
    HMONITOR handle;
    RECT bounds;
    HWND bar;
    UINT edge;
};
inline std::vector<Monitor> monitors;

struct Strip {
    DWORD pid;
    UINT edge;
    RECT rect{};
};
inline std::map<HWND, Strip> strips;
inline DWORD flags = ABS_ALWAYSONTOP;
inline unsigned requests = 0;
inline unsigned placements = 0;
inline unsigned unanswered = 0;
inline unsigned hideRequests = 0;
inline unsigned workWrites = 0;
inline bool rejectWork = false;
inline bool stayFixed = false;
inline bool broken = false;

// This window, unlike the shell, listens for a change to the work area. It keeps
// the old coordinates until its own message arrives, as an already maximized app can.
inline LRESULT CALLBACK App(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == kResizeZoom) {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitors.front().handle, &info)) return 0;
        const auto& r = info.rcWork;
        if (!SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                          SWP_NOZORDER | SWP_NOACTIVATE))
            return 0;
        return SetPropW(window, kZoomCount, HANDLE(UINT_PTR(GetPropW(window, kZoomCount)) + 1));
    }
    return DefWindowProcW(window, message, w, l);
}

inline bool ZoomApp() {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = App;
    cls.lpszClassName = kZoomWindow;
    if (!RegisterClassW(&cls)) return false;
    const auto& b = monitors.front().bounds;
    const auto app =
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kZoomWindow, nullptr, WS_POPUP | WS_VISIBLE, b.left,
                        b.top + 48, b.right - b.left, b.bottom - b.top - 48, nullptr, nullptr, cls.hInstance, nullptr);
    if (!app) return false;
    SetWindowLongPtrW(app, GWL_STYLE, GetWindowLongPtrW(app, GWL_STYLE) | WS_MAXIMIZE);
    return IsZoomed(app) && SetPropW(app, kZoomWindow, HANDLE(1));
}

inline BOOL CALLBACK Collect(HMONITOR monitor, HDC, RECT*, LPARAM) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return FALSE;
    if (info.dwFlags & MONITORINFOF_PRIMARY)
        monitors.insert(monitors.begin(), {monitor, info.rcMonitor, nullptr, ABE_BOTTOM});
    else
        monitors.push_back({monitor, info.rcMonitor, nullptr, ABE_RIGHT});
    return TRUE;
}

inline void Place(Monitor& m, bool reveal = false) {
    if (!m.bar) return;
    const int seen = !reveal && (flags & ABS_AUTOHIDE) ? 2 : 48;
    RECT r = m.bounds;
    if (m.edge == ABE_RIGHT) {
        r.left = r.right - seen;
        r.right = r.left + 48;
    } else if (m.edge == ABE_TOP) {
        r.bottom = r.top + seen;
        r.top = r.bottom - 48;
    } else {
        r.top = r.bottom - seen;
        r.bottom = r.top + 48;
    }
    // Position changes do not undo a region. Restoring one belongs to the bar or its guard.
    if (!SetWindowPos(m.bar, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                      SWP_NOACTIVATE | SWP_SHOWWINDOW))
        broken = true;
}

inline void Notify(bool created) {
    const UINT message = created ? RegisterWindowMessageW(L"TaskbarCreated") : WM_DISPLAYCHANGE;
    for (const auto* cls : {own::kHostClass, own::kTrayClass}) {
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, cls, nullptr));)
            if (Member(Pid(w)) && (cls == own::kHostClass || (created && GetPropW(w, own::kOursProp))))
                PostMessageW(w, message, 0, 0);
    }
}

inline void Prune() {
    std::erase_if(strips, [](const auto& entry) { return Pid(entry.first) != entry.second.pid; });
}

inline bool Reserve(HWND from, const Request& r) {
    const APPBARDATA& a = r.data;
    const DWORD pid = Pid(from);
    if (from != a.hWnd || !Member(pid) || a.cbSize != sizeof(a)) return false;
    Prune();
    if (r.message == ABM_NEW) {
        ++requests;
        return strips.emplace(from, Strip{pid, a.uEdge}).second;
    }
    auto i = strips.find(from);
    if (i == strips.end()) return false;
    if (r.message == ABM_REMOVE) {
        strips.erase(i);
        return true;
    }
    if (r.message == ABM_QUERYPOS) return !IsRectEmpty(&a.rc);
    if (r.message != ABM_SETPOS || IsRectEmpty(&a.rc)) return false;
    ++placements;
    i->second = {pid, a.uEdge, a.rc};
    return true;
}

// Count only a completed SETPOS on this monitor and edge, not simply ABM_NEW.
inline LRESULT Reserved(size_t index) {
    if (index >= monitors.size() || !monitors[index].bar) return -1;
    const auto& m = monitors[index];
    const RECT& b = m.bounds;
    int count = 0;
    for (const auto& [w, strip] : strips) {
        const RECT& r = strip.rect;
        if (IsRectEmpty(&r) || MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != m.handle) continue;
        if (MonitorFromWindow(w, MONITOR_DEFAULTTONULL) != m.handle) return -1;
        const bool fullWidth = r.left == b.left && r.right == b.right;
        const bool fullHeight = r.top == b.top && r.bottom == b.bottom;
        if ((strip.edge == ABE_BOTTOM && fullWidth && r.bottom == b.bottom && r.top > b.top) ||
            (strip.edge == ABE_TOP && fullWidth && r.top == b.top && r.bottom < b.bottom) ||
            (strip.edge == ABE_RIGHT && fullHeight && r.right == b.right && r.left > b.left) ||
            (strip.edge == ABE_LEFT && fullHeight && r.left == b.left && r.right < b.right)) {
            if (strip.edge != m.edge) return -1;
            ++count;
        }
    }
    return count;
}

inline bool Make(size_t index) {
    auto& m = monitors[index];
    m.bar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            index ? own::kSecondTrayClass : own::kTrayClass, L"Drill.Windows", WS_POPUP, 0, 0, 1, 1,
                            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m.bar || !SetPropW(m.bar, L"TaskbarMonitor", m.handle)) return false;
    Place(m);
    return !broken;
}

// The hole leaves the bounding rectangle unchanged. A rectangular substitute must fail the comparison.
inline bool Cutout(HWND bar) {
    RECT bounds{};
    if (!GetWindowRect(bar, &bounds)) return false;
    HRGN shape = CreateRectRgn(0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top);
    HRGN hole = CreateRectRgn(7, 11, 26, 33);
    const bool applied =
        shape && hole && CombineRgn(shape, shape, hole, RGN_DIFF) == COMPLEXREGION && SetWindowRgn(bar, shape, TRUE);
    if (hole) DeleteObject(hole);
    if (shape && !applied) DeleteObject(shape);
    return applied;
}

inline LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_COPYDATA && l) {
        const auto& data = *reinterpret_cast<const COPYDATASTRUCT*>(l);
        if (!data.lpData) return FALSE;
        if (data.dwData == kSetWork && data.cbData == sizeof(RECT)) {
            const auto& m = monitors.front();
            RECT next{};
            std::memcpy(&next, data.lpData, sizeof(next));
            RECT bar{};
            if (!GetWindowRect(m.bar, &bar)) return FALSE;
            const LONG height = bar.bottom - bar.top;
            const LONG top = next.top - m.bounds.top;
            const LONG before = LONG(UINT_PTR(GetPropW(window, kWorkTop)));
            if (window != m.bar || !Member(DWORD(w)) || !stayFixed || m.edge != ABE_TOP || next.left != m.bounds.left ||
                next.bottom != m.bounds.bottom ||
                m.bounds.right - next.right != LONG(UINT_PTR(GetPropW(window, kWorkRight))) ||
                !((before == height && top == 0) || (before == 0 && top == height))) {
                broken = true;
                return FALSE;
            }
            if (rejectWork) return FALSE;
            ++workWrites;
            return SetPropW(window, kWorkTop, HANDLE(UINT_PTR(top)));
        }
        if (data.dwData == kAppBar && data.cbData == sizeof(Request)) {
            Request request;
            std::memcpy(&request, data.lpData, sizeof(request));
            if (request.message == ABM_REMOVE && GetPropW(window, kSilentRemove)) {
                if (GetPropW(window, kSilentRemove) == HANDLE(1) && strips.contains(HWND(w)) &&
                    !Reserve(HWND(w), request))
                    broken = true;
                ++unanswered;
                return FALSE;
            }
            if (request.message == ABM_NEW && RemovePropW(window, kRefuseNew)) {
                ++requests;
                return FALSE;
            }
            // A delivered removal is acknowledged even if the strip is already gone.
            if (request.message == ABM_REMOVE && !strips.contains(HWND(w))) return TRUE;
            if (Reserve(HWND(w), request)) return TRUE;
            if (request.message == ABM_NEW && strips.contains(HWND(w))) return FALSE;
            broken = true;
            return FALSE;
        }
        // The scalar requests from windows_bar::State use 32-bit window handles.
        DWORD words[16];
        if (data.dwData || data.cbData != sizeof(words) || HWND(w) != window) return FALSE;
        std::memcpy(words, data.lpData, sizeof(words));
        // SHAppBarMessage includes the receiver even when it passes no shared rectangle.
        if (words[0] != 40 || words[1] != HandleToULong(window) || words[14] != GetCurrentProcessId()) return FALSE;
        if (words[10] == ABM_GETSTATE) return flags;
        if (words[10] != ABM_SETSTATE) return FALSE;
        ++hideRequests;
        if (stayFixed) return TRUE;
        flags = words[8];
        PostMessageW(window, WM_APP, 0, 0);
        return TRUE;
    }
    if (message == WM_APP) {
        for (auto& m : monitors) Place(m);
        return 0;
    }
    if (message == WM_APP + 1) {
        Sleep(20000);  // only this test job's simulated taskbar; no message handling
        return 0;
    }
    if (message == kRead) {
        Prune();
        switch (w) {
            case kFlags:
                return flags;
            case kRegistered:
                return LRESULT(strips.size());
            case kReserved:
                return Reserved(size_t(l));
            case kRequests:
                return requests;
            case kPlacements:
                return placements;
            case kUnanswered:
                return unanswered;
            case kHeight:
                if (strips.size() != 1) return -1;
                return strips.begin()->second.rect.bottom - strips.begin()->second.rect.top;
            case kHideRequests:
                return hideRequests;
            case kWorkWrites:
                return workWrites;
            case kBroken:
                return broken;
            default:
                return -1;
        }
    }
    if (message == kChange) {
        switch (w) {
            case kExternalHide:
                stayFixed = false;
                flags |= ABS_AUTOHIDE;
                Place(monitors.front());
                break;
            case kZoomApp:
                return ZoomApp();
            case kStayFixed:
                stayFixed = l != 0;
                return SetPropW(window, kWorkTop,
                                HANDLE(UINT_PTR(stayFixed && monitors.front().edge == ABE_TOP ? 48 : 0)));
            case kRejectWork:
                rejectWork = l != 0;
                return TRUE;
            case kTopGap:
            case kRightGap:
                if (l < 0 || !SetPropW(window, w == kTopGap ? kWorkTop : kWorkRight, HANDLE(l))) return FALSE;
                Notify(false);
                return TRUE;
            case kSecondary:
                if (monitors.size() < 2 || bool(monitors[1].bar) == bool(l)) return FALSE;
                if (l) {
                    if (!Make(1)) return FALSE;
                } else if (!DestroyWindow(std::exchange(monitors[1].bar, nullptr)))
                    return FALSE;
                break;
            case kStall:
                return PostMessageW(window, WM_APP + 1, 0, 0);
            case kLayout: {
                // A display can still have a taskbar HWND but no valid monitor for several seconds.
                const size_t index = size_t(l) / 2;
                if (index >= monitors.size() || !monitors[index].bar) return FALSE;
                auto& m = monitors[index];
                if (!SetPropW(m.bar, L"TaskbarMonitor", l % 2 ? HANDLE(m.handle) : INVALID_HANDLE_VALUE)) return FALSE;
                break;
            }
            case kTop:
                monitors.front().edge = ABE_TOP;
                Place(monitors.front());
                break;
            case kOtherBit:
                flags ^= ABS_ALWAYSONTOP;
                return TRUE;
            case kReveal:
            case kRetract:
            case kCutout:
                if (size_t(l) >= monitors.size() || !monitors[size_t(l)].bar) return FALSE;
                if (w == kCutout) return Cutout(monitors[size_t(l)].bar);
                Place(monitors[size_t(l)], w == kReveal);
                return TRUE;
            default:
                return FALSE;
        }
        Notify(false);
        return TRUE;
    }
    if (message == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

inline int Run(bool hidden) {
    if (FindWindowW(own::kSecondTrayClass, nullptr) || !EnumDisplayMonitors(nullptr, nullptr, Collect, 0) ||
        monitors.empty())
        return 1;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, own::kTrayClass, nullptr));)
        if (!Member(Pid(w)) || !GetPropW(w, own::kOursProp)) return 1;
    WNDCLASSW c{};
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpfnWndProc = Proc;
    for (const auto* cls : {own::kTrayClass, own::kSecondTrayClass}) {
        c.lpszClassName = cls;
        if (!RegisterClassW(&c)) return 1;
    }
    if (hidden) flags |= ABS_AUTOHIDE;
    if (!Make(0)) return 1;
    Notify(true);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    return broken ? 1 : 0;
}

}  // namespace drill::shell
