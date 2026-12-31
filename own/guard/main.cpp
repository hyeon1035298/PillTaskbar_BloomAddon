// SPDX-License-Identifier: GPL-3.0-only
// PillGuard.exe: holds a copy of the pill ready in a window of its own, out of sight, and waits for the pill's process
// to end, however it ends, or for one of its threads to get stuck. Then it shows the copy at once and starts the pill
// again; the copy goes when the new pill can be seen. After too many ends in a row Windows' taskbar comes back instead.
//
// Usage: PillGuard.exe <process> <a thread of it> <deaths before> <host PID or 0> <arguments of the pill>
//        PillGuard.exe <host PID> --island-recovery
#include <windows.h>

#include <map>
#include <memory>
#include <string>

#include "deadman.h"
#include "guard.h"
#include "names.h"
#include "picture.h"
#include "process.h"
#include "sheet.h"
#include "windows_bar.h"

namespace {

using namespace own;

constexpr int kMostDeaths = 3;                       // after so many in a row Windows' taskbar stays
constexpr ULONGLONG kSettledMs = 60000;              // a pill that stood this long starts the count anew
constexpr UINT kReplaceMs = 5000 + guard::kStartMs;  // allow the replacement to arm its own guard
constexpr UINT_PTR kReplaceTimer = 1;
constexpr UINT kRetryMs = 1000;
constexpr UINT kSlowRetryMs = 8000;

struct Copy {
    std::unique_ptr<Picture> picture;
    std::unique_ptr<Sheet> sheet;
    std::unique_ptr<Canvas> scratch;
    RECT saved{};
    int turn = -1;
    PictureHead::Material material{};
};

DWORD g_pill;
HANDLE g_stop, g_transfer;
std::map<int, Copy> g_copies;
bool g_showing, g_restoring, g_ending;
UINT g_created;
ULONGLONG g_retryAt;

void Show(Copy& copy) {
    // The writer may have stopped inside Clear(). Never read its live pixels during recovery.
    if (!copy.picture->Head().shown || !copy.sheet) return;
    MONITORINFO info{sizeof(info)};
    RECT part{};
    if (GetMonitorInfoW(MonitorFromRect(&copy.saved, MONITOR_DEFAULTTONULL), &info) &&
        IntersectRect(&part, &copy.saved, &info.rcMonitor) && EqualRect(&part, &copy.saved))
        copy.sheet->Seen(true);
}

void Take(int number, int turn) {
    Copy& copy = g_copies[number];
    if (copy.turn != turn) {
        copy.picture = turn < 0 ? nullptr : Picture::Open(g_pill, number, turn);
        copy.turn = turn;
    }
    if (!copy.picture) return (void)g_copies.erase(number);
    PictureHead& live = copy.picture->Head();
    const LONG generation = InterlockedCompareExchange(&live.drawing, 0, 0);
    if (generation & 1) return;
    const PictureHead head = live;
    if (!copy.scratch || copy.scratch->Width() != head.width || copy.scratch->Height() != head.height)
        copy.scratch = std::make_unique<Canvas>(head.width, head.height);
    if (!BitBlt(copy.scratch->Dc(), 0, 0, head.width, head.height, copy.picture->Paper().Dc(), 0, 0, SRCCOPY)) return;
    GdiFlush();
    if (InterlockedCompareExchange(&live.drawing, 0, 0) != generation) return;
    if (!copy.sheet || head.material != copy.material) {
        const auto& m = head.material;
        bloom::Look look{};
        look.frost = m.frost;
        look.haze = m.haze;
        if (copy.sheet)
            copy.sheet->SetGlass(look, m.glass, m.blur);
        else
            copy.sheet = std::make_unique<Sheet>(kReadyClass, DefWindowProcW, nullptr, look, m.glass, m.blur);
        copy.material = m;
    }
    if (copy.sheet->Paint(copy.scratch->Dc(), head.place, head.place, head.radius)) copy.saved = head.place;
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (g_created && message == g_created) {
        g_retryAt = 0;
        return 0;
    }
    switch (message) {
        case kMsgPicture:
            if (!g_showing && !g_restoring) Take(int(w), int(l));
            return 0;
        case kMsgLeaving:
            // Do not leave before the pill: a crash during restoration still needs the guard.
            if (g_stop) SetEvent(g_stop);
            return 0;
        case kMsgShown:
            if (g_restoring)
                g_retryAt = 0;
            else if (g_showing)
                g_restoring = true;
            return 0;
        case WM_TIMER:
            if (w == kReplaceTimer && g_showing) g_restoring = true;
            return 0;
        case WM_ENDSESSION:
            if (w) {
                if (g_stop) SetEvent(g_stop);
                g_ending = g_restoring = true;
            }
            return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

HWND Listen(const wchar_t* name) {
    WNDCLASSW c{};
    c.lpfnWndProc = Proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = name;
    RegisterClassW(&c);
    return CreateWindowExW(WS_EX_TOOLWINDOW, name, std::to_wstring(g_pill).c_str(), WS_POPUP, 0, 0, 0, 0, nullptr,
                           nullptr, c.hInstance, nullptr);
}

int Restore(HWND window) {
    if (window) KillTimer(window, kReplaceTimer);
    g_restoring = true;
    g_showing = false;
    g_copies.clear();
    if ((g_transfer && WaitForSingleObject(g_transfer, 0) == WAIT_OBJECT_0) || windows_bar::BringBack(g_pill)) return 0;
    if (g_ending) return kFailed;

    // No bar or replacement is running under this guard any more. Let a new host start or recover the shell
    // itself, but keep the desktop's section (and the old process handle identifying its owner) alive.
    SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
    g_created = RegisterWindowMessageW(L"TaskbarCreated");
    if (window) DestroyWindow(window);
    HWND listener = Listen(guard::kRecoveryClass);
    UINT delay = kRetryMs;
    g_retryAt = GetTickCount64() + delay;
    while (!g_ending) {
        const ULONGLONG now = GetTickCount64();
        if (now >= g_retryAt) {
            // BringBack rechecks ownership under the shared lock, including after a crash replacement.
            if (windows_bar::BringBack(g_pill)) return 0;
            if (!IsWindow(listener)) listener = Listen(guard::kRecoveryClass);
            if (delay < kSlowRetryMs) delay *= 2;
            g_retryAt = GetTickCount64() + delay;
            continue;
        }
        // Explorer need not broadcast to us. A finite wait also works if no window timer can be allocated.
        if (MsgWaitForMultipleObjectsEx(0, nullptr, DWORD(g_retryAt - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE) ==
            WAIT_FAILED)
            Sleep(delay);
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
    }
    return kFailed;
}

// No bar, watchdog, restart or active guard window. A ready signal means that both
// the shared state and the exact host process will survive the host's last handle.
int WatchIsland() {
    HANDLE host = OpenProcess(SYNCHRONIZE, FALSE, g_pill);
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, guard::IslandName(g_pill).c_str());
    if (!host || !ready || !windows_bar::HoldState() || !SetEvent(ready)) return kFailed;
    CloseHandle(ready);
    if (WaitForSingleObject(host, INFINITE) != WAIT_OBJECT_0) return kFailed;
    const int result = Restore(nullptr);
    CloseHandle(host);
    return result;
}

// The command line after the program and `skip` more words, as it was written.
std::wstring Rest(int skip) {
    const wchar_t* at = GetCommandLineW();
    for (int i = 0; i <= skip; i++) {
        const wchar_t end = *at == L'"' ? L'"' : L' ';
        if (end == L'"') at++;
        while (*at && *at != end) at++;
        if (*at == L'"') at++;
        while (*at == L' ') at++;
    }
    return at;
}

}  // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_pill = wcstoul(Rest(0).c_str(), nullptr, 10);
    if (Rest(1) == guard::kIslandOnly) return WatchIsland();
    const DWORD threadId = wcstoul(Rest(1).c_str(), nullptr, 10);
    int deaths = _wtoi(Rest(2).c_str());
    const DWORD ownerPid = wcstoul(Rest(3).c_str(), nullptr, 10);
    const std::wstring arguments = Rest(4);
    HANDLE owner = ownerPid ? OpenProcess(SYNCHRONIZE, FALSE, ownerPid) : nullptr;
    g_stop = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, guard::StopName(g_pill).c_str());
    g_transfer = OpenEventW(SYNCHRONIZE, FALSE, guard::TransferName(g_pill).c_str());
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, g_pill);
    HANDLE canary = OpenThread(SYNCHRONIZE, FALSE, threadId);
    if (!process || !canary || !g_stop || !g_transfer || (ownerPid && !owner)) return kFailed;
    HANDLE waits[1 + ARRAYSIZE(Deadman::kThreads)] = {canary};
    DWORD count = 1;
    for (const wchar_t* thread : Deadman::kThreads)
        if (HANDLE timer = OpenWaitableTimerW(SYNCHRONIZE, FALSE, Deadman::Name(g_pill, thread).c_str()))
            waits[count++] = timer;

    HWND window = Listen(kGuardClass);
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, guard::ReadyName(g_pill).c_str());
    if (!window || count != ARRAYSIZE(waits) || !ready || !windows_bar::HoldState() || !SetEvent(ready)) return kFailed;
    CloseHandle(ready);
    // It runs for some milliseconds in all its life, but those have to come at once, also on a busy PC.
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    const ULONGLONG since = GetTickCount64();

    HANDLE replacement = nullptr;
    while (!g_restoring) {
        const DWORD got = MsgWaitForMultipleObjectsEx(count, waits, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (replacement && got == WAIT_OBJECT_0) {
            // A failed launch or a disappearing owner must not strand a picture through the whole grace period.
            break;
        } else if (got < WAIT_OBJECT_0 + count) {
            deaths = GetTickCount64() - since > kSettledMs ? 1 : deaths + 1;
            auto stopping = [owner] {
                return WaitForSingleObject(g_stop, 0) != WAIT_TIMEOUT ||
                       (owner && WaitForSingleObject(owner, 0) != WAIT_TIMEOUT);
            };
            const bool again = deaths < kMostDeaths && !stopping();
            g_showing = again;
            for (auto& [number, copy] : g_copies)
                if (again) Show(copy);
            if (got != WAIT_OBJECT_0 && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
                TerminateProcess(process, kStuck);
            // The canary can end before the old forwarding window and AppBars disappear.
            const bool ended = WaitForSingleObject(process, kStuckMs) == WAIT_OBJECT_0;
            for (DWORD i = 0; i < count; ++i) CloseHandle(waits[i]);
            count = 0;
            HANDLE next = nullptr;
            if (again && ended && !stopping()) {
                const std::wstring self = SelfPath();
                next = StartKeeper(self.substr(0, self.rfind(L'\\') + 1) + kPillProgram,
                                   L"--deaths " + std::to_wstring(deaths) + L" " + arguments);
            }
            if (next && SetTimer(window, kReplaceTimer, kReplaceMs, nullptr)) {
                replacement = next;
                waits[count++] = next;
            } else {
                if (next) CloseHandle(next);
                break;
            }
        }
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) {
            if (m.message == WM_QUIT) return int(m.wParam);
            DispatchMessageW(&m);
        }
    }
    if (replacement) CloseHandle(replacement);
    if (owner) CloseHandle(owner);
    return Restore(window);
}
