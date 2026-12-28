// SPDX-License-Identifier: GPL-3.0-only
// PillGuard.exe: holds a copy of the pill ready in a window of its own, out of sight, and waits for the pill's process
// to end, however it ends, or for one of its threads to get stuck. Then it shows the copy at once and starts the pill
// again; the copy goes when the new pill can be seen. After too many ends in a row Windows' taskbar comes back instead.
//
// It wakes only when the pill is drawn anew or ends. Should it end together with the pill, nothing has to be done: then
// Windows' taskbar rests at its edge without anything of this program on it (windows_bar.h).
//
// Usage: PillGuard.exe <process> <a thread of it> <deaths before> <arguments of the pill>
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

constexpr int kMostDeaths = 3;           // after so many in a row Windows' taskbar stays
constexpr ULONGLONG kSettledMs = 60000;  // a pill that stood this long starts the count anew
constexpr UINT kReplaceMs = 5000;        // for the new pill to be seen
constexpr UINT_PTR kReplaceTimer = 1;

struct Copy {
    std::unique_ptr<Picture> picture;
    std::unique_ptr<Sheet> sheet;
    int turn = -1;
    int style = -1, dark = -1, glass = -1;
};

DWORD g_pill;
std::map<int, Copy> g_copies;
bool g_showing;

void Show(Copy& copy) {
    const PictureHead& head = copy.picture->Head();
    if (head.shown)
        SetWindowPos(copy.sheet->Window(), HWND_TOPMOST, head.place.left, head.place.top, head.width, head.height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Take(int number, int turn) {
    Copy& copy = g_copies[number];
    if (copy.turn != turn) {
        copy.picture = Picture::Open(g_pill, number, turn);
        copy.turn = turn;
    }
    if (!copy.picture) return (void)g_copies.erase(number);
    const PictureHead& head = copy.picture->Head();
    if (!copy.sheet || head.style != copy.style || head.dark != copy.dark || head.glass != copy.glass) {
        copy.sheet = std::make_unique<Sheet>(kReadyClass, DefWindowProcW, nullptr,
                                             bloom::LookFor(bloom::Style(head.style), head.dark != 0), head.glass != 0);
        copy.style = head.style;
        copy.dark = head.dark;
        copy.glass = head.glass;
    }
    SetWindowPos(copy.sheet->Window(), nullptr, head.place.left, head.place.top, head.width, head.height,
                 SWP_NOACTIVATE | SWP_NOZORDER);
    copy.sheet->Shape(head.width, head.height, head.radius);
    copy.sheet->Paint(copy.picture->Paper().Dc(), head.width, head.height);
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case kMsgPicture:
            if (!g_showing) Take(int(w), int(l));
            return 0;
        case kMsgLeaving:
            PostQuitMessage(0);
            return 0;
        case kMsgShown:
            if (g_showing) PostQuitMessage(0);
            return 0;
        case WM_TIMER:
            windows_bar::BringBack();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, w, l);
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
    const DWORD threadId = wcstoul(Rest(1).c_str(), nullptr, 10);
    int deaths = _wtoi(Rest(2).c_str());
    const std::wstring arguments = Rest(3);
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, g_pill);
    HANDLE canary = OpenThread(SYNCHRONIZE, FALSE, threadId);
    if (!process || !canary) return kFailed;
    HANDLE waits[1 + ARRAYSIZE(Deadman::kThreads)] = {canary};
    DWORD count = 1;
    for (const wchar_t* thread : Deadman::kThreads)
        if (HANDLE timer = OpenWaitableTimerW(SYNCHRONIZE, FALSE, Deadman::Name(g_pill, thread).c_str()))
            waits[count++] = timer;

    WNDCLASSW c{};
    c.lpfnWndProc = Proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = kGuardClass;
    RegisterClassW(&c);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, kGuardClass, std::to_wstring(g_pill).c_str(), WS_POPUP, 0, 0, 0, 0,
                                  nullptr, nullptr, c.hInstance, nullptr);
    if (HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, guard::ReadyName(g_pill).c_str())) {
        SetEvent(ready);
        CloseHandle(ready);
    }
    // It runs for some milliseconds in all its life, but those have to come at once, also on a busy PC.
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    const ULONGLONG since = GetTickCount64();

    for (;;) {
        const DWORD got = MsgWaitForMultipleObjectsEx(count, waits, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (got < WAIT_OBJECT_0 + count) {
            deaths = GetTickCount64() - since > kSettledMs ? 1 : deaths + 1;
            const bool again = deaths < kMostDeaths;
            g_showing = again;
            for (auto& [number, copy] : g_copies)
                if (again) Show(copy);
            if (got != WAIT_OBJECT_0) TerminateProcess(process, kStuck);
            count = 0;
            if (!again) return windows_bar::BringBack(), 0;
            const std::wstring self = SelfPath();
            CloseHandle(StartProgram(self.substr(0, self.rfind(L'\\') + 1) + kPillProgram,
                                     L"--deaths " + std::to_wstring(deaths) + L" " + arguments));
            SetTimer(window, kReplaceTimer, kReplaceMs, nullptr);
        }
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) {
            if (m.message == WM_QUIT) return 0;
            DispatchMessageW(&m);
        }
    }
}
