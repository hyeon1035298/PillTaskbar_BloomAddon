// SPDX-License-Identifier: GPL-3.0-only
// Tells another process that a thread is stuck, without either of them waking up while all is well. The thread arms a
// named waitable timer when it begins to work and puts it off for good before it waits again; the kernel signals the
// timer only when the thread never got back to waiting. The guard sleeps on it like on any other handle.
#pragma once

#include <windows.h>

#include <string>

#include "names.h"

namespace own {

class Deadman {
public:
    // What the threads of an instance are called here.
    static constexpr const wchar_t* kThreads[] = {L"Pill", L"Front"};

    static std::wstring Name(DWORD process, const wchar_t* thread) {
        return L"Local\\PillTaskbar.Own." + std::to_wstring(process) + L".Stuck." + thread;
    }

    explicit Deadman(const wchar_t* thread)
        : timer_(CreateWaitableTimerW(nullptr, TRUE, Name(GetCurrentProcessId(), thread).c_str())) {
        Rest();
    }
    ~Deadman() { CloseHandle(timer_); }
    Deadman(const Deadman&) = delete;

    void Work(DWORD limitMs) { Set(-LONGLONG(limitMs) * 10000); }
    // Setting it anew, and not cancelling it, also takes back a signal that was given while the PC slept.
    void Rest() { Set(kNever); }

private:
    static constexpr LONGLONG kNever = 0x7000000000000000;  // an absolute time thousands of years on
    void Set(LONGLONG when) {
        LARGE_INTEGER due;
        due.QuadPart = when;
        SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE);
    }
    HANDLE timer_;
};

// A thread's message loop under `deadman`. Those of `handles` that are not null are waited on too: `signalled` gets the
// number of one that is, and has to take it away or arm it again.
template <size_t N, class F>
void RunMessages(Deadman& deadman, HANDLE (&handles)[N], F&& signalled) {
    for (;;) {
        HANDLE waits[N];
        size_t which[N];
        DWORD count = 0;
        for (size_t i = 0; i < N; i++)
            if (handles[i]) {
                waits[count] = handles[i];
                which[count++] = i;
            }
        deadman.Rest();
        const DWORD got = MsgWaitForMultipleObjectsEx(count, waits, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        deadman.Work(kStuckMs);
        if (got < WAIT_OBJECT_0 + count) signalled(which[got - WAIT_OBJECT_0]);
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) {
            if (m.message == WM_QUIT) return;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}

}  // namespace own
