// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <commctrl.h>
#include <winrt/base.h>

namespace bloom {

// Taskbar thread only. A retrieved WM_TIMER can outlive KillTimer and even
// the DLL. It names only a private window and a generation, never a TIMERPROC.
class TaskbarTimers {
    struct Slot {
        UINT_PTR id;
        TIMERPROC tick;
    };
    Slot slots_[10]{};  // center, focus, launcher, pinned start, chat, remake, edges, song, call, figures
    UINT_PTR next_ = 0;
    HWND window_ = nullptr;

    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<TaskbarTimers*>(data);
        if (msg == WM_TIMER && !lp) {
            for (auto slot : self.slots_) {
                if (slot.id == wp && slot.tick) {
                    slot.tick(hwnd, msg, wp, GetTickCount());
                    break;
                }
            }
            return 0;
        }
        if (msg == WM_NCDESTROY) {
            RemoveWindowSubclass(hwnd, Proc, id);
            for (auto& slot : self.slots_) slot = {};
            self.window_ = nullptr;
            --winrt::get_module_lock();
        }
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

public:
    UINT_PTR Start(UINT ms, TIMERPROC tick) {
        if (!window_) {
            HWND w = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
            if (!w) return 0;
            if (!SetWindowSubclass(w, Proc, 1, reinterpret_cast<DWORD_PTR>(this))) {
                DestroyWindow(w);
                return 0;
            }
            ++winrt::get_module_lock();  // released only by the window's last message
            window_ = w;
        }
        for (auto& slot : slots_) {
            if (slot.id) continue;
            if (!++next_) ++next_;
            if (!SetTimer(window_, next_, ms, nullptr)) return 0;
            slot = {next_, tick};
            return next_;
        }
        return 0;
    }

    void Cancel(UINT_PTR& id) {
        if (!id) return;
        for (auto& slot : slots_) {
            if (slot.id != id) continue;
            slot = {};
            KillTimer(window_, id);
            break;
        }
        id = 0;
    }

    void Stop() {
        if (!window_) return;
        for (auto& slot : slots_) {
            if (slot.id) KillTimer(window_, slot.id);
            slot = {};
        }
        DestroyWindow(window_);
    }
};

}  // namespace bloom
