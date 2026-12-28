// SPDX-License-Identifier: GPL-3.0-only
#include "guard.h"

#include "names.h"
#include "process.h"

namespace own::guard {

namespace {

constexpr DWORD kStartMs = 5000, kLeaveMs = 500;
constexpr SIZE_T kCanaryStack = 65536;

HWND g_window;

// Waits for nothing. When the process is ended from outside, each of its threads ends by itself: this one, without
// windows, is over some milliseconds before the thread whose windows have to be cleared away. The guard waits for it
// and shows its copy while the pill is still there.
DWORD Canary() {
    static const DWORD id = [] {
        DWORD made = 0;
        HANDLE thread = CreateThread(
            nullptr, kCanaryStack,
            [](void*) -> DWORD {
                Sleep(INFINITE);
                return 0;
            },
            nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, &made);
        SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
        CloseHandle(thread);
        return made;
    }();
    return id;
}

}  // namespace

HANDLE Start(const std::wstring& pillArguments, int deaths) {
    const std::wstring self = std::to_wstring(GetCurrentProcessId());
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, ReadyName(GetCurrentProcessId()).c_str());
    const std::wstring own = SelfPath();
    const std::wstring path = own.substr(0, own.rfind(L'\\') + 1) + kGuardProgram;
    HANDLE guard = StartProgram(
        path, self + L" " + std::to_wstring(Canary()) + L" " + std::to_wstring(deaths) + L" " + pillArguments);
    if (guard) {
        HANDLE either[] = {ready, guard};
        if (WaitForMultipleObjects(2, either, FALSE, kStartMs) != WAIT_OBJECT_0) {
            CloseHandle(guard);
            guard = nullptr;
        }
    }
    CloseHandle(ready);
    g_window = guard ? FindWindowW(kGuardClass, self.c_str()) : nullptr;
    return guard;
}

void Tell(int number, int turn) {
    if (g_window) PostMessageW(g_window, kMsgPicture, WPARAM(number), turn);
}

void Leave(int code) {
    if (g_window) SendMessageTimeoutW(g_window, kMsgLeaving, WPARAM(code), 0, SMTO_ABORTIFHUNG, kLeaveMs, nullptr);
    g_window = nullptr;
}

void ReleaseOthers() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, kGuardClass, nullptr));)
        if (w != g_window) PostMessageW(w, kMsgShown, 0, 0);
}

}  // namespace own::guard
