// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <dwmapi.h>

#include <string>

#include "launcher.h"
#include "reveal.h"

namespace own::reveal {

enum class Kind { kOther, kLauncher, kCenter };

inline bool LauncherProgram(PCWSTR path) {
    wchar_t bloom[MAX_PATH];
    const DWORD n = ExpandEnvironmentStringsW(launcher::kBloom, bloom, ARRAYSIZE(bloom));
    if (!n || n > ARRAYSIZE(bloom)) return false;
    if (!_wcsicmp(path, bloom)) return true;
    const wchar_t* name = wcsrchr(bloom, L'\\');
    return name && !_wcsicmp(path, (std::wstring(bloom, name - bloom + 1) + L"bloom-app.exe").c_str());
}

inline bool ActionCenterThread(DWORD id) {
    HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (!thread) return false;
    PWSTR name = nullptr;
    const bool center = SUCCEEDED(GetThreadDescription(thread, &name)) && name && !wcscmp(name, L"ActionCenter");
    LocalFree(name);
    CloseHandle(thread);
    return center;
}

// Neither a title match nor a CoreWindow on its own identifies the foreground surface.
inline Kind Identify(HWND window, bool keepHidden) {
    DWORD pid = 0;
    const DWORD thread = GetWindowThreadProcessId(window, &pid);
    if (!thread || pid == GetCurrentProcessId()) return Kind::kOther;
    wchar_t text[32];
    const bool launcher = !keepHidden && GetWindowTextW(window, text, ARRAYSIZE(text)) == 5 && !wcscmp(text, L"Bloom");
    if (!launcher && (!GetClassNameW(window, text, ARRAYSIZE(text)) || wcscmp(text, L"Windows.UI.Core.CoreWindow") ||
                      !ActionCenterThread(thread)))
        return Kind::kOther;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return Kind::kOther;
    wchar_t path[MAX_PATH];
    DWORD length = ARRAYSIZE(path);
    const bool read = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!read) return Kind::kOther;
    if (launcher) return LauncherProgram(path) ? Kind::kLauncher : Kind::kOther;
    const wchar_t* name = wcsrchr(path, L'\\');
    return name && (!_wcsicmp(name + 1, L"ShellExperienceHost.exe") || !_wcsicmp(name + 1, L"ShellHost.exe"))
               ? Kind::kCenter
               : Kind::kOther;
}

// Toast banners share the thread name but not the center's work-area height.
// Test that height before applying the region, which can also select a different display.
inline bool Panel(HWND window, RECT& panel) {
    MONITORINFO info{sizeof(info)};
    if (!GetWindowRect(window, &panel) ||
        !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info) ||
        panel.right - panel.left <= 32 || (panel.bottom - panel.top) * 4 < (info.rcWork.bottom - info.rcWork.top) * 3)
        return false;
    RECT box{};
    const int region = GetWindowRgnBox(window, &box);
    if (region == NULLREGION) return false;
    if (region > NULLREGION) {
        OffsetRect(&box, panel.left, panel.top);
        panel = box;
    }
    return true;
}

class Foreground {
public:
    static constexpr UINT_PTR kTimer = 0x48494445;

    // The event can name a launcher before Windows reports it in front. Only
    // this short race and a live hold need a timer; ordinary apps never do.
    UINT Update(HWND front, HWND named, bool keepHidden, bool tick) {
        if (named) {
            waiting_ = named != front && Identify(named, keepHidden) == Kind::kLauncher ? named : nullptr;
            looks_ = kLooks;
        }
        if (waiting_ && (front == waiting_ || !IsWindow(waiting_) || (tick && !--looks_))) waiting_ = nullptr;
        if (front != window_ || named == front) {
            window_ = front;
            kind_ = front ? Identify(front, keepHidden) : Kind::kOther;
        }
        if (kind_ != Kind::kOther && (!IsWindowVisible(front) || IsIconic(front))) kind_ = Kind::kOther;
        if (waiting_) return kLookMs;
        if (kind_ == Kind::kLauncher) return autohide_rules::kTrayHideMs;
        return kind_ == Kind::kCenter ? kCenterMs : 0;
    }

    HMONITOR Monitor() {
        if (kind_ == Kind::kOther) return nullptr;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window_, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            return nullptr;
        if (kind_ == Kind::kLauncher) return MonitorFromWindow(window_, MONITOR_DEFAULTTOPRIMARY);
        return Panel(window_, panel_) ? MonitorFromRect(&panel_, MONITOR_DEFAULTTOPRIMARY) : nullptr;
    }

    bool Holds(HMONITOR monitor, Edge edge) const {
        if (kind_ == Kind::kLauncher) return true;
        MONITORINFO info{sizeof(info)};
        POINT point{};
        if (kind_ != Kind::kCenter || !GetMonitorInfoW(monitor, &info) || !GetCursorPos(&point)) return false;
        const RECT area = ToEdge(panel_, info.rcMonitor, edge);
        return PtInRect(&area, point) && !HeldAt(point);
    }

private:
    static constexpr UINT kLookMs = 50, kLooks = 10, kCenterMs = 150;
    HWND window_ = nullptr, waiting_ = nullptr;
    Kind kind_ = Kind::kOther;
    UINT looks_ = 0;
    RECT panel_{};
};

}  // namespace own::reveal
