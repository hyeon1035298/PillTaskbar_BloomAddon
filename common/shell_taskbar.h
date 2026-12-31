// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <string>
#include <string_view>

#include "taskbar_environment.h"

namespace bloom::shell_taskbar {

static inline bool ExplorerImage(std::wstring_view image) {
    if (taskbar_environment::SubstituteShell(image)) return true;
    static const auto explorer = [] {
        wchar_t windows[MAX_PATH];
        // Explorer lives in the system Windows directory, not a Terminal Services user directory.
        const UINT n = GetSystemWindowsDirectoryW(windows, ARRAYSIZE(windows));
        return n && n < ARRAYSIZE(windows) ? std::wstring(windows, n) + L"\\explorer.exe" : std::wstring{};
    }();
    return !explorer.empty() && CompareStringOrdinal(image.data(), int(image.size()), explorer.c_str(),
                                                     int(explorer.size()), TRUE) == CSTR_EQUAL;
}

static inline bool Explorer(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[MAX_PATH * 2];
    DWORD size = ARRAYSIZE(path);
    const bool shell = QueryFullProcessImageNameW(process, 0, path, &size) && ExplorerImage({path, size});
    CloseHandle(process);
    return shell;
}

// Other programs can register the same classes. Never direct shell requests at them.
static inline bool Identify(HWND window, PCWSTR expected, DWORD& pid, DWORD& tid) {
    wchar_t name[64];
    if (!GetClassNameW(window, name, ARRAYSIZE(name)) || wcscmp(name, expected)) return false;
    tid = GetWindowThreadProcessId(window, &pid);
    return tid && pid && Explorer(pid);
}

}  // namespace bloom::shell_taskbar
