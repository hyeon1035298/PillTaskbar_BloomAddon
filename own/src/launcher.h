// SPDX-License-Identifier: GPL-3.0-only
// What a press on the pill starts in other programs: Windows' Start menu and panels, Bloom, an app.
#pragma once

#include <windows.h>

#include <atomic>
#include <memory>
#include <string>

#include "shell_slots.h"

namespace own::launcher {

inline constexpr wchar_t kBloom[] = L"%LOCALAPPDATA%\\BloomLauncher\\current\\Bloom.exe";

// Windows' own address of its notification center.
inline constexpr wchar_t kNotifications[] = L"ms-actioncenter:";

void ShowStart();
void ShowBloom();
HWND BloomWindow();

// An older Bloom only understands Show. Newer launchers mark even their hidden
// HWND, and replace the number each time they show or hide that same window.
inline constexpr wchar_t kBloomPress[] = L"Bloom.Launcher.Start";

inline UINT PressMessage() {
    static const UINT message = RegisterWindowMessageW(kBloomPress);
    return message;
}

struct BloomPress {
    HWND window = nullptr;
    LPARAM turn = 0;

    static BloomPress Read() {
        const HWND w = BloomWindow();
        return {w, w ? LPARAM(GetPropW(w, kBloomPress)) : 0};
    }

    bool operator==(const BloomPress&) const = default;

    // A positive turn brings forward; a negative one dismisses. Only the most
    // recent click on this pill can be confirmed, and only once.
    void Request(HWND pill, const BloomPress* down) {
        const auto now = Read();
        if (down && *down != now) return;
        if (!now.turn) return ShowBloom();
        DWORD pid = 0;
        if (now.turn < 0 || !PressMessage() || !GetWindowThreadProcessId(now.window, &pid)) return;
        *this = now;
        if (IsWindowVisible(window) && !IsIconic(window) && GetForegroundWindow() == window)
            turn = -turn;
        else
            AllowSetForegroundWindow(pid);
        if (!PostMessageW(window, PressMessage(), WPARAM(pill), turn)) *this = {};
    }

    bool Confirm(HWND target, LPARAM action) {
        if (!turn || window != target || turn != action) return false;
        *this = {};
        return true;
    }
};

// The search probe also checks the other optional buttons on that monitor in one pass.
enum class Action {
    kCheckSearch,
    kSearch,
    kStartMenu,
    kBarMenu,
    kDesktop,
    kSystem,
    kSystemMenu,
    kClockMenu,
    kTaskView,
    kWidgets
};
inline constexpr UINT kSearchReady = WM_APP + 76;
// The worker can outlive the pill. It owns the click, never the window or its contents.
struct SignPress {
    std::atomic<bool> pending{true};
    ULONGLONG until = GetTickCount64() + 2000;
    RECT cells{};
    DWORD pressed = 0;
    std::shared_ptr<shell_slots::Buttons> buttons;  // probe result or the buttons seen at press time
    bool Active() const { return pending && GetTickCount64() < until; }
};

void Shell(Action action, HMONITOR monitor, HWND source, UINT_PTR ticket = 0, std::shared_ptr<SignPress> press = {});
void Run(const std::wstring& app);       // its ID, or its program
void Open(const std::wstring& address);  // of a page or a panel of Windows

}  // namespace own::launcher
