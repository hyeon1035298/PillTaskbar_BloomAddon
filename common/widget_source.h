// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <cwchar>

namespace bloom::widget_source {

// Pages must run from beside the bar. Each widget is installed with its own add-on.
// Their published readings are display data, not authority to control the process.
inline bool Matches(DWORD pid, PCWSTR pagePath = nullptr) {
    if (!pid || pid == GetCurrentProcessId()) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[32768];
    DWORD size = ARRAYSIZE(path);
    const bool read = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    if (!read) return false;
    if (pagePath) return CompareStringOrdinal(path, -1, pagePath, -1, TRUE) == CSTR_EQUAL;
    const auto name = wcsrchr(path, L'\\');
    return name && !_wcsicmp(name + 1, L"BloomWidget.exe");
}

inline constexpr wchar_t kFigures[] = L"MemoryClean.Figures";

constexpr bool Valid(ULONG_PTR word) {
    return (word >> 24) == 1 && (word & 255) <= 100 && ((word >> 8) & 255) <= 100 && ((word >> 16) & 255) <= 2;
}

// The three values have to be from the same tick. A window can go away or be
// replaced between looking up its class and reading the property.
inline ULONG_PTR Memory() {
    HWND w = nullptr;
    for (int i = 0; i != 16; ++i) {
        w = FindWindowExW(nullptr, w, L"Bloom.Addon.Widget.memory-clean", nullptr);
        if (!w) break;
        DWORD pid = 0, after = 0;
        if (GetPropW(w, L"Bloom.Widget.Ready") != HANDLE(1) || IsHungAppWindow(w) ||
            !GetWindowThreadProcessId(w, &pid) || !Matches(pid))
            continue;
        const auto word = ULONG_PTR(GetPropW(w, kFigures));
        if (Valid(word) && GetPropW(w, L"Bloom.Widget.Ready") == HANDLE(1) && GetWindowThreadProcessId(w, &after) &&
            after == pid)
            return word;
    }
    return 0;
}

}  // namespace bloom::widget_source
