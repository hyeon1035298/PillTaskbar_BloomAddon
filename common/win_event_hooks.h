// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <winrt/base.h>

#include <mutex>
#include <vector>

namespace bloom::events {

// An out-of-context hook belongs to the thread that installed it. Keep the
// registration even if the flyout that owned it has already gone away.
struct Registration {
    HWINEVENTHOOK hook;
    DWORD thread;
    winrt::handle owner;
};
inline std::mutex lock;
inline std::vector<Registration> hooks;

inline HWINEVENTHOOK Watch(DWORD first, DWORD last, WINEVENTPROC proc, DWORD pid = 0, DWORD thread = 0) {
    DWORD id = GetCurrentThreadId();
    winrt::handle owner{OpenThread(SYNCHRONIZE, FALSE, id)};
    if (!owner) return nullptr;
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return nullptr;
    // No allocation after Windows has taken the callback.
    hooks.push_back({nullptr, id, std::move(owner)});
    auto hook = SetWinEventHook(first, last, nullptr, proc, pid, thread, WINEVENT_OUTOFCONTEXT);
    if (hook)
        hooks.back().hook = hook;
    else
        hooks.pop_back();
    return hook;
}

// A thread ID may have been reused. Only its original handle proves exit.
inline bool Remove(const Registration& entry) {
    DWORD state = WaitForSingleObject(entry.owner.get(), 0);
    return state == WAIT_OBJECT_0 ||
           (state == WAIT_TIMEOUT && entry.thread == GetCurrentThreadId() && UnhookWinEvent(entry.hook));
}

inline bool Drop(HWINEVENTHOOK hook) {
    if (!hook) return true;
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    bool done = true;
    std::erase_if(hooks, [&](auto& e) {
        if (e.hook != hook) return false;
        done = Remove(e);
        return done;
    });
    return done;
}

// Retry on the taskbar thread. The runtime thread can only confirm exit.
inline bool Finish() {
    std::unique_lock guard(lock, std::try_to_lock);
    if (!guard) return false;
    std::erase_if(hooks, Remove);
    return hooks.empty();
}

}  // namespace bloom::events
