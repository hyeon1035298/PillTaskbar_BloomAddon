// SPDX-License-Identifier: GPL-3.0-only
#include "guard.h"

#include <algorithm>

#include "deadman.h"
#include "names.h"
#include "process.h"

namespace own::guard {

namespace {

constexpr DWORD kCheckMs = 200;
constexpr int kStarts = 2;
constexpr SIZE_T kCanaryStack = 65536;

HWND g_window;
HANDLE g_stop, g_transfer;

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
        if (thread) {
            SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
            CloseHandle(thread);
        }
        return made;
    }();
    return id;
}

}  // namespace

HANDLE Start(const std::wstring& pillArguments, int deaths, DWORD owner, Deadman* ui, HANDLE ownerProcess) {
    g_window = nullptr;
    const DWORD pid = GetCurrentProcessId();
    const std::wstring self = std::to_wstring(pid);
    if (!g_stop) g_stop = CreateEventW(nullptr, TRUE, FALSE, StopName(pid).c_str());
    if (!g_transfer) g_transfer = CreateEventW(nullptr, TRUE, FALSE, TransferName(pid).c_str());
    if (!g_stop || !g_transfer || Stopping() || !Canary()) return nullptr;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, ReadyName(pid).c_str());
    if (!ready) return nullptr;
    const std::wstring own = SelfPath();
    const std::wstring path = own.substr(0, own.rfind(L'\\') + 1) + kGuardProgram;
    const auto arguments = self + L" " + std::to_wstring(Canary()) + L" " + std::to_wstring(deaths) + L" " +
                           std::to_wstring(owner) + L" " + pillArguments;
    const ULONGLONG until = GetTickCount64() + kStartMs;
    HANDLE guard = nullptr;
    for (int attempt = 0; attempt < kStarts; ++attempt) {
        if (attempt) WaitForSingleObject(g_stop, kCheckMs);
        if (Stopping() || (ownerProcess && WaitForSingleObject(ownerProcess, 0) != WAIT_TIMEOUT) ||
            GetTickCount64() >= until || !ResetEvent(ready))
            break;
        // CreateProcess itself can include a slow image check before the new guard opens our timer.
        if (ui) ui->Work(kStartMs);
        guard = StartKeeper(path, arguments);
        if (ui) ui->Work(kStuckMs);
        if (!guard) continue;
        // Do not start a second watcher while the first might still become ready. A slow launch is progress
        // only up to the deadline, and only this thread can renew its timer.
        HANDLE waits[] = {g_stop, guard, ready, ownerProcess};
        DWORD got = WAIT_TIMEOUT;
        while (got == WAIT_TIMEOUT) {
            if (ui) ui->Work(kStuckMs);
            const ULONGLONG now = GetTickCount64();
            if (now >= until) break;
            got = WaitForMultipleObjects(ownerProcess ? 4 : 3, waits, FALSE, std::min(kCheckMs, DWORD(until - now)));
        }
        DWORD actual = 0;
        HWND window = FindWindowW(kGuardClass, self.c_str());
        if (got == WAIT_OBJECT_0 + 2 && GetWindowThreadProcessId(window, &actual) && actual == GetProcessId(guard) &&
            WaitForSingleObject(guard, 0) == WAIT_TIMEOUT && !Stopping()) {
            g_window = window;
            break;
        }
        CloseHandle(guard);
        guard = nullptr;
        if (got != WAIT_OBJECT_0 + 1) break;
    }
    CloseHandle(ready);
    return guard;
}

void Tell(int number, int turn) {
    if (g_window) PostMessageW(g_window, kMsgPicture, WPARAM(number), turn);
}

void RequestStop(DWORD pill) {
    if (HANDLE stop = OpenEventW(EVENT_MODIFY_STATE, FALSE, StopName(pill).c_str())) {
        SetEvent(stop);
        CloseHandle(stop);
    }
}

bool Stopping() {
    return g_stop && WaitForSingleObject(g_stop, 0) != WAIT_TIMEOUT;
}

void Leave(int code) {
    if (code == kHandedOver && g_transfer) SetEvent(g_transfer);
    if (g_stop) SetEvent(g_stop);
    if (g_window) PostMessageW(g_window, kMsgLeaving, WPARAM(code), 0);
    g_window = nullptr;
}

void ReleaseOthers() {
    for (const wchar_t* name : {kGuardClass, kRecoveryClass})
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, name, nullptr));)
            if (w != g_window) PostMessageW(w, kMsgShown, 0, 0);
}

}  // namespace own::guard
