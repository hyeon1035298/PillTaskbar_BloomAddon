// SPDX-License-Identifier: GPL-3.0-only

#include "standin.h"

#include "../own/src/names.h"
#include "addon_protocol.h"

namespace host {

namespace {

constexpr DWORD kStopMs = 3000;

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

std::wstring StandInArguments(std::wstring bloomLocal) {
    // A backslash before the closing quote would take the quote with it.
    while (!bloomLocal.empty() && bloomLocal.back() == L'\\') bloomLocal.pop_back();
    return L"--live --bloom-local \"" + bloomLocal + L"\"";
}

bool StartStandIn(const std::wstring& exeDir, const std::wstring& bloomLocal) {
    std::wstring program = JoinPath(exeDir, own::kPillProgram);
    std::wstring line = L"\"" + program + L"\" " + StandInArguments(bloomLocal);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, exeDir.c_str(), &si, &pi)) {
        Log(L"could not start %ls (%lu)", own::kPillProgram, GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Log(L"started the stand-in taskbar, process %lu", pi.dwProcessId);
    return true;
}

Handle OpenStandIn() {
    DWORD pid = 0;
    HWND window = FindWindowW(own::kHostClass, nullptr);
    if (!window || !GetWindowThreadProcessId(window, &pid)) return {};
    return Handle(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
}

void StopStandIn() {
    if (!HasStandIn()) return;
    HWND window = FindWindowW(own::kHostClass, nullptr);
    if (!window) return;
    Handle process = OpenStandIn();
    PostMessageW(window, own::kMsgStop, 0, 0);
    bool gone = process && WaitForSingleObject(process.get(), kStopMs) == WAIT_OBJECT_0;
    Log(gone ? L"the stand-in taskbar has stopped" : L"the stand-in taskbar did not stop within %lu ms", kStopMs);
}

}  // namespace host
