// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <vector>

namespace own::shell_tree {

inline constexpr wchar_t kOldList[] = L"MSTaskListWClass";

// The windows inside Windows' taskbar that have an accessibility tree of their own.
inline std::vector<HWND> Trees(HWND bar) {
    std::vector<HWND> list;
    EnumChildWindows(
        bar,
        [](HWND child, LPARAM out) -> BOOL {
            wchar_t name[128]{};
            GetClassNameW(child, name, ARRAYSIZE(name));
            if (wcsstr(name, L"ContentBridge") || !wcscmp(name, kOldList))
                reinterpret_cast<std::vector<HWND>*>(out)->push_back(child);
            return TRUE;
        },
        LPARAM(&list));
    return list;
}

}  // namespace own::shell_tree
