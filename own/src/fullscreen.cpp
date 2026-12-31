// SPDX-License-Identifier: GPL-3.0-only
#include "fullscreen.h"

#include <algorithm>

namespace own::fullscreen {

namespace {

constexpr UINT kSettleMs = 50;

struct Watch {
    DWORD process, thread;
    HWINEVENTHOOK hook;
};

// Out-of-context WinEvents and AppBar callbacks both run on the bar thread.
thread_local std::map<HWND, Watch> watches;
thread_local HWND host;
thread_local bool pending;

}  // namespace

void Changed() {
    // Coalesce a resize burst without pushing its deadline back on every frame.
    if (host && !pending) pending = SetTimer(host, kTimer, kSettleMs, nullptr) != 0;
}

bool Take() {
    if (!pending) return false;
    KillTimer(host, kTimer);
    pending = false;
    return true;
}

static void CALLBACK Moved(HWINEVENTHOOK hook, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (object != OBJID_WINDOW || child != CHILDID_SELF || pending) return;
    const auto at = watches.find(window);
    if (at != watches.end() && at->second.hook == hook) Changed();
}

bool Current(HWND window) {
    const auto at = watches.find(window);
    if (at == watches.end()) return true;  // the hook is optional
    DWORD process = 0;
    return GetWindowThreadProcessId(window, &process) == at->second.thread && process == at->second.process;
}

void Follow(HWND owner, HWND window, DWORD process, DWORD thread) {
    host = owner;
    if (!window || !process || !thread) return;
    if (auto at = watches.find(window); at != watches.end()) {
        if (at->second.process == process && at->second.thread == thread) return;
        UnhookWinEvent(at->second.hook);
        watches.extract(at);
    }
    if (auto hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, Moved, process,
                                    thread, WINEVENT_OUTOFCONTEXT))
        watches.emplace(window, Watch{process, thread, hook});
}

void Keep(HWND front, const std::map<HMONITOR, HWND>& covered) {
    std::erase_if(watches, [&](const auto& entry) {
        if (entry.first == front ||
            std::any_of(covered.begin(), covered.end(), [&](const auto& pair) { return pair.second == entry.first; }))
            return false;
        UnhookWinEvent(entry.second.hook);
        return true;
    });
}

void Stop() {
    Take();
    host = nullptr;
    Keep(nullptr, {});
}

}  // namespace own::fullscreen
