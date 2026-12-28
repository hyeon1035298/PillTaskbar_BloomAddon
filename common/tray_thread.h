// SPDX-License-Identifier: GPL-3.0-only
// Tray widgets need the taskbar window only to get started and while a flyout is open.
#pragma once

#include <windhawk_utils.h>

#include "taskbar_thread.h"

namespace bloom::tray {

inline UINT StartMessage() {
    static UINT message = RegisterWindowMessageW(L"Bloom.Tray.Start." WH_MOD_ID);
    return message;
}

// The first call takes the thread's dispatcher queue. The message carries no callable:
// only the widget's own start function can run here. Settings and shutdown use the queue.
template <void (*Start)()>
LRESULT CALLBACK Bootstrap(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, DWORD_PTR) {
    if (msg != StartMessage()) return DefSubclassProc(hwnd, msg, wp, lp);
    if (!WindhawkUtils::RemoveWindowSubclassFromAnyThread(hwnd, Bootstrap<Start>)) return FALSE;
    try {
        Start();
    } catch (...) {
        Wh_Log(L"tray start failed: %08X", winrt::to_hresult());
        return FALSE;
    }
    return TRUE;
}

template <void (*Start)()>
void StartOn(HWND taskbar) {
    if (!taskbar || !StartMessage() || !WindhawkUtils::SetWindowSubclassFromAnyThread(taskbar, Bootstrap<Start>, 0))
        return;
    SendMessageW(taskbar, StartMessage(), 0, 0);
}

// As for Windows' own tray windows, let the tray skip its hide check (timer 2)
// while a flyout holds it out. The foreground taskbar stays out by itself.
inline HWND held;  // taskbar thread
inline bool holding;
inline LRESULT CALLBACK KeepOut(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, DWORD_PTR) {
    constexpr UINT_PTR kTrayHideTimer = 2;
    if (hwnd == held) {
        if (msg == WM_NCDESTROY) held = nullptr;
        if (holding && msg == WM_TIMER && wp == kTrayHideTimer && GetForegroundWindow() != hwnd) return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

inline void HoldTaskbar(HWND taskbar) {
    holding = taskbar && held == taskbar;
    if (held == taskbar) return;
    if (held && !WindhawkUtils::RemoveWindowSubclassFromAnyThread(held, KeepOut)) return;
    held = nullptr;
    if (taskbar && WindhawkUtils::SetWindowSubclassFromAnyThread(taskbar, KeepOut, 0)) {
        held = taskbar;
        holding = true;
    }
}

// The runtime watches prefs.json. A busy taskbar needs just one pending read,
// however many writes come in while it is busy.
inline void PostPrefs(TaskbarThread& thread, void (*read)()) {
    static std::atomic<bool> posted;
    if (posted.exchange(true)) return;
    if (!thread.Post([read] {
            posted = false;
            read();
        }))
        posted = false;
}

// Use the existing widget tick for the occasional check for a missed notification.
inline void CheckPrefs(void (*read)()) {
    constexpr ULONGLONG kFallbackMs = 60000;
    ULONGLONG now = GetTickCount64();
    static ULONGLONG last = now;
    if (now - last < kFallbackMs) return;
    last = now;
    read();
}

}  // namespace bloom::tray
