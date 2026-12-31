// SPDX-License-Identifier: GPL-3.0-only

#include "standin.h"

#include <algorithm>

#include "guard.h"
#include "lineage.h"
#include "names.h"
#include "tray_state.h"
#include "addon_protocol.h"
#include "recovery.h"
#include "taskbar_environment.h"

namespace host {

namespace {

constexpr DWORD kStopMs = 3000;
// Between two looks for a stand-in that is leaving. One that was there counts as gone
// after two empty looks: for other settings it starts its successor itself, which has no
// window yet for a moment.
constexpr DWORD kStopLookMs = 50;

Handle StartHelper(const std::wstring& dir, const wchar_t* name, const std::wstring& arguments) {
    const auto program = JoinPath(dir, name);
    std::wstring line = L"\"" + program + L"\" " + arguments;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        Log(L"could not start %ls (%lu)", name, GetLastError());
        return {};
    }
    CloseHandle(pi.hThread);
    return Handle(pi.hProcess);
}

}  // namespace

bool HasStandIn() {
    return FileExists(JoinPath(ExeDir(), own::kPillProgram));
}

bool StandsIn(bool asked, int code, bool runtimeLeft) {
    if (!asked || runtimeLeft) return false;
    switch (code) {
        // This Windows build cannot have the injected one: a required name is not there,
        // its symbols are not to be had, or code integrity keeps the DLL out.
        case addon::kExitNoSymbols:
        case addon::kExitDownload:
        case addon::kExitBlocked:
            return true;
        // Not for the others. Safe mode means nothing of the add-on runs until the user
        // turns it on again; with Windhawk's copy or an earlier image in explorer there is
        // a pill already; and an error says nothing about the build.
        default:
            return false;
    }
}

bool StandInStartsAgain(ULONGLONG lastedMs) {
    return lastedMs >= kStandInSettledMs;
}

ULONGLONG StandInRetryMs(int code) {
    return code == addon::kExitDownload ? kStandInRetryMs : 0;
}

std::wstring StandInArguments(std::wstring bloomLocal, DWORD owner) {
    // A backslash before the closing quote would take the quote with it.
    while (!bloomLocal.empty() && bloomLocal.back() == L'\\') bloomLocal.pop_back();
    return L"--live --owner " + std::to_wstring(owner) + L" --bloom-local \"" + bloomLocal + L"\"";
}

Handle StartStandIn(const std::wstring& exeDir, const std::wstring& bloomLocal) {
    Handle event;
    return StartStandIn(exeDir, bloomLocal, event);
}

Handle StartStandIn(const std::wstring& exeDir, const std::wstring& bloomLocal, Handle& event) {
    const auto args = StandInArguments(bloomLocal, GetCurrentProcessId());
    event.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle bar(own::lineage::Start(event.get(), JoinPath(exeDir, own::kPillProgram), args, exeDir.c_str()));
    if (!bar) {
        // The optional proof must never prevent the taskbar from starting.
        event.Reset();
        bar = StartHelper(exeDir, own::kPillProgram, args);
    }
    if (bar) Log(L"started the stand-in taskbar, process %lu", GetProcessId(bar.get()));
    return bar;
}

Handle StartIslandGuard() {
    const auto args = std::to_wstring(GetCurrentProcessId()) + L" " + own::guard::kIslandOnly;
    return bloom::taskbar_environment::Recovery(
        args, [](const std::wstring& line) { return StartHelper(ExeDir(), own::kGuardProgram, line); });
}

Handle OpenStandIn(DWORD owner) {
    DWORD pid = 0;
    HWND window = FindWindowW(own::kHostClass, owner ? std::to_wstring(owner).c_str() : nullptr);
    if (!window || !GetWindowThreadProcessId(window, &pid)) return {};
    return Handle(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
}

bool RecoverTaskbar() {
    // The host serializes mode changes. A manual stop or the late end of a guard
    // can still race a replacement, so don't touch a new keeper's taskbar.
    const auto idle = [] { return !FindWindowW(own::kHostClass, nullptr) && !FindWindowW(own::kGuardClass, nullptr); };
    if (!idle()) return false;
    if (!own::tray::Pending()) return true;
    // The compatibility host may undo its own loan during shutdown or before a mode
    // change. Other callers, including a new host, must respect a live owner's claim.
    own::tray::Claim claim;
    if (!claim.fixedBy || !idle()) return false;
    const DWORD mine = *claim.fixedBy == GetCurrentProcessId() ? GetCurrentProcessId() : 0;
    return own::tray::Restore(mine) && idle() && !own::tray::Pending();
}

bool StopStandIn(HANDLE process) {
    // This add-on's own host looks even when the program is missing beside it: another
    // version's may be running.
    if (!process && !kPill && !HasStandIn()) return true;
    // A stop can beat even the first window of the process we just started.
    const ULONGLONG windowBy = GetTickCount64() + kStandInBackMs;
    ULONGLONG stopBy = 0;
    HWND told = nullptr;
    bool seen = false;
    for (int empty = 0;;) {
        HWND window = FindWindowW(own::kHostClass, nullptr);
        // A guard without a stand-in is starting one again, or gives Windows its taskbar
        // back and ends by itself.
        const bool alive = process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        if (!stopBy && (window || !alive)) stopBy = GetTickCount64() + kStopMs;
        if (!alive && !window && !FindWindowW(own::kGuardClass, nullptr)) {
            if ((!seen || ++empty >= 2) && RecoverTaskbar()) break;
        } else {
            seen = true;
            empty = 0;
        }
        const DWORD left = MsUntil(stopBy ? stopBy : windowBy);
        if (!left) {
            Log(L"the stand-in taskbar or its changes remain after %lu ms", stopBy ? kStopMs : kStandInBackMs);
            return false;
        }
        if (window) {
            // Starting the guard waits on this event, not the message queue. It
            // might not exist on the first look, even though the window does.
            DWORD pid = 0;
            if (GetWindowThreadProcessId(window, &pid)) {
                Handle stop(OpenEventW(EVENT_MODIFY_STATE, FALSE, own::guard::StopName(pid).c_str()));
                if (stop) SetEvent(stop.get());
            }
            if (window != told && PostMessageW(window, own::kMsgStop, 0, 0)) told = window;
        }
        const DWORD look = std::min(left, kStopLookMs);
        Handle other = !alive && window ? OpenStandIn() : Handle{};
        if (alive || other)
            WaitForSingleObject(alive ? process : other.get(), look);
        else
            Sleep(look);
    }
    if (seen) Log(L"the stand-in taskbar has stopped");
    return true;
}

}  // namespace host
