// SPDX-License-Identifier: GPL-3.0-only
#include "windows_bar.h"

#include <shellapi.h>

#include <algorithm>

#include "names.h"

namespace own::windows_bar {

namespace {

// On Windows' first taskbar: the user's own ABM_GETSTATE, plus one so that it is never 0.
constexpr wchar_t kUserState[] = L"PillTaskbar.Own.UserState";

// SHAppBarMessage, loaded when it is needed: the guard calls it at most once, at its end.
UINT_PTR AppBar(DWORD message, LPARAM value = 0) {
    static auto call = reinterpret_cast<decltype(&SHAppBarMessage)>(
        GetProcAddress(LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "SHAppBarMessage"));
    APPBARDATA data{sizeof(data)};
    data.hWnd = Main();
    data.lParam = value;
    return call ? call(message, &data) : 0;
}

// Not MonitorFromWindow first: a hidden taskbar's window lies mostly on the monitor beyond its edge, if there is one.
HMONITOR MonitorOf(HWND bar) {
    if (auto monitor = HMONITOR(GetPropW(bar, L"TaskbarMonitor"))) return monitor;
    return MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST);
}

// SetWindowRgn waits for the taskbar's thread, which answers nobody while it slides its window, so the region is there
// when the slide has ended and not before.
void Veil(HWND bar) {
    if (Veiled(bar)) return;
    HRGN nothing = CreateRectRgn(0, 0, 0, 0);
    if (!SetWindowRgn(bar, nothing, TRUE)) DeleteObject(nothing);
}

void Unveil(HWND bar) {
    if (Veiled(bar)) SetWindowRgn(bar, nullptr, TRUE);
}

}  // namespace

bool Is(HWND window) {
    wchar_t name[64];
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return false;
    return (!wcscmp(name, kTrayClass) || !wcscmp(name, kSecondTrayClass)) && !GetPropW(window, kOursProp);
}

std::vector<HWND> Find() {
    std::vector<HWND> found;
    for (const wchar_t* name : {kTrayClass, kSecondTrayClass})
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, name, nullptr));)
            if (Is(w)) found.push_back(w);
    return found;
}

HWND Main() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, kTrayClass, nullptr));)
        if (Is(w)) return w;
    return nullptr;
}

Edge EdgeOn(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    const RECT& m = info.rcMonitor;
    RECT r;
    for (HWND bar : Find()) {
        if (MonitorOf(bar) != monitor || !GetWindowRect(bar, &r) || IsRectEmpty(&r)) continue;
        if (r.bottom - r.top > r.right - r.left)
            return r.left + r.right < m.left + m.right ? Edge::kLeft : Edge::kRight;
        return r.top + r.bottom < m.top + m.bottom ? Edge::kTop : Edge::kBottom;
    }
    return Edge::kBottom;
}

bool Out(HWND bar) {
    RECT r, seen;
    MONITORINFO info{sizeof(info)};
    if (!IsWindowVisible(bar) || !GetWindowRect(bar, &r)) return false;
    GetMonitorInfoW(MonitorOf(bar), &info);
    if (!IntersectRect(&seen, &r, &info.rcMonitor)) return false;
    // The line that stays at the edge is two pixels, a small part of any taskbar's height.
    return std::min(seen.right - seen.left, seen.bottom - seen.top) * 4 > std::min(r.right - r.left, r.bottom - r.top);
}

bool Veiled(HWND bar) {
    RECT box;
    return GetWindowRgnBox(bar, &box) == NULLREGION;
}

void Keep(HWND bar) {
    if (Out(bar))
        Veil(bar);
    else
        Unveil(bar);
}

void KeepAll() {
    for (HWND bar : Find()) Keep(bar);
}

void PutAway() {
    HWND bar = Main();
    if (!bar) return;
    const UINT_PTR now = AppBar(ABM_GETSTATE);
    if (!GetPropW(bar, kUserState)) SetPropW(bar, kUserState, HANDLE(now + 1));
    if (!(now & ABS_AUTOHIDE)) AppBar(ABM_SETSTATE, LPARAM(now | ABS_AUTOHIDE));
}

void BringBack() {
    HWND bar = Main();
    if (const auto kept = UINT_PTR(bar ? GetPropW(bar, kUserState) : nullptr)) {
        RemovePropW(bar, kUserState);
        if (!((kept - 1) & ABS_AUTOHIDE)) AppBar(ABM_SETSTATE, LPARAM(kept - 1));
    }
    for (HWND b : Find()) Unveil(b);
}

bool UserHides() {
    HWND bar = Main();
    if (!bar) return false;
    const auto kept = UINT_PTR(GetPropW(bar, kUserState));
    return (kept ? kept - 1 : AppBar(ABM_GETSTATE)) & ABS_AUTOHIDE;
}

}  // namespace own::windows_bar
