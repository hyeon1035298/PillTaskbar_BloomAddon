// SPDX-License-Identifier: GPL-3.0-only

#include "widget.h"

#include <tlhelp32.h>

#include <algorithm>
#include <vector>

#include "taskbar.h"

namespace host {

namespace {

constexpr DWORD kRetryMs[] = {1000, 5000};

// The coordination window of this process, and only of this one: another program can use
// the same class name.
HWND FindWidgetWindow(DWORD pid) {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, kWidgetClass, nullptr))) {
        DWORD owner = 0;
        if (GetWindowThreadProcessId(window, &owner) && owner == pid) return window;
    }
    return nullptr;
}

std::vector<WidgetProcess> FindWidgets(const std::wstring& dataDir, const std::wstring& exeDir) {
    std::vector<WidgetProcess> found;
    Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (!snap || !Process32FirstW(snap.get(), &pe)) return found;
    do {
        if (!EqualsNoCase(pe.szExeFile, kWidgetProgram)) continue;
        Handle p(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID));
        if (!p || WaitForSingleObject(p.get(), 0) != WAIT_TIMEOUT) continue;
        // The class carries the add-on's id, so it tells one whose path reads differently
        // (a junction on the way to the data folder).
        if (!IsWidgetImage(ProcessImagePath(p.get()), dataDir, exeDir) && !FindWidgetWindow(pe.th32ProcessID)) continue;
        found.push_back({std::move(p), pe.th32ProcessID});
    } while (Process32NextW(snap.get(), &pe));
    return found;
}

}  // namespace

bool HasWidget(const std::wstring& exeDir) {
    return FileExists(JoinPath(exeDir, kWidgetProgram));
}

std::wstring WidgetArguments(std::wstring dataDir, DWORD owner) {
    // A backslash before the closing quote would take the quote with it.
    while (!dataDir.empty() && dataDir.back() == L'\\') dataDir.pop_back();
    return L"--owner " + std::to_wstring(owner) + L" --data \"" + dataDir + L"\"";
}

int WidgetStartCode(DWORD error) {
    return error == ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION ? addon::kExitBlocked : addon::kExitError;
}

std::optional<DWORD> WidgetRetryMs(size_t failures) {
    if (failures >= ARRAYSIZE(kRetryMs)) return std::nullopt;
    return kRetryMs[failures];
}

bool IsWidgetImage(const std::wstring& image, const std::wstring& dataDir, const std::wstring& exeDir) {
    if (!EqualsNoCase(FileName(image), kWidgetProgram)) return false;
    return EqualsNoCase(DirName(image), exeDir) ||
           (!dataDir.empty() && StartsWithNoCase(image, JoinPath(dataDir, L"")));
}

bool ServesWidget(const HostState& state, DWORD hostPid) {
    return hostPid && state.pid == hostPid && state.phase == L"running" && state.reason == kWidgetReason;
}

bool StartWidget(const std::wstring& exeDir, const std::wstring& dataDir, WidgetProcess& out, DWORD& error) {
    const std::wstring program = JoinPath(exeDir, kWidgetProgram);
    std::wstring line = L"\"" + program + L"\" " + WidgetArguments(dataDir, GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, exeDir.c_str(), &si, &pi)) {
        error = GetLastError();
        Log(L"could not start %ls (%lu)", kWidgetProgram, error);
        return false;
    }
    CloseHandle(pi.hThread);
    out = {Handle(pi.hProcess), pi.dwProcessId};
    Log(L"started %ls, process %lu", kWidgetProgram, out.pid);
    return true;
}

bool WidgetReady(DWORD pid) {
    HWND window = FindWidgetWindow(pid);
    return window && GetPropW(window, kWidgetReadyProp) == (HANDLE)1;
}

bool CloseWidget(const WidgetProcess& widget, ULONGLONG deadline, const WaitFn& wait) {
    HWND told = nullptr;
    while (true) {
        // One that is still starting has no window yet.
        HWND window = FindWidgetWindow(widget.pid);
        if (window && window != told && PostMessageW(window, WM_CLOSE, 0, 0)) told = window;
        const DWORD left = MsUntil(deadline);
        if (wait({widget.process.get()}, std::min(left, kWidgetPollMs), false) == 0) return true;
        if (!left) return false;
    }
}

bool CloseLeftWidgets(const std::wstring& dataDir, const std::wstring& exeDir, ULONGLONG deadline, const WaitFn& wait) {
    bool all = true;
    for (const WidgetProcess& widget : FindWidgets(dataDir, exeDir)) {
        const bool closed = CloseWidget(widget, deadline, wait);
        Log(L"%ls %lu, left by an earlier host, %ls", kWidgetProgram, widget.pid,
            closed ? L"has closed" : L"is still running");
        all = closed && all;
    }
    return all;
}

}  // namespace host
