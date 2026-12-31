// SPDX-License-Identifier: GPL-3.0-only
// The optional buttons next to Start belong to Windows. A preference alone is not a button.
#pragma once

#include <windows.h>

#include <string>

#include "windows_bar.h"

namespace own::shell_slots {

struct Settings {
    DWORD search = 0;
    bool taskView = false, widgets = false;
    bool operator==(const Settings&) const = default;

    static Settings Read(bool hideSearch) {
        constexpr auto advanced = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
        auto value = [](PCWSTR path, PCWSTR name) {
            DWORD n = 0, size = sizeof(n);
            return RegGetValueW(HKEY_CURRENT_USER, path, name, RRF_RT_REG_DWORD, nullptr, &n, &size) == ERROR_SUCCESS &&
                           size == sizeof(n)
                       ? n
                       : 0UL;
        };
        const DWORD mode =
            hideSearch ? 0 : value(L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"SearchboxTaskbarMode");
        return {mode <= 3 ? mode : 0, value(advanced, L"ShowTaskViewButton") == 1, value(advanced, L"TaskbarDa") == 1};
    }
};

// Only values cross the apartment boundary. Never keep a UIA element between a probe and a press.
struct Buttons {
    Settings settings;
    HWND bar = nullptr;
    DWORD explorer = 0;
    bool search = false;
    std::wstring taskView, widgets;
    bool operator==(const Buttons&) const = default;
    bool Any() const { return search || !taskView.empty() || !widgets.empty(); }
    bool Here(HMONITOR monitor) const {
        DWORD pid = 0, shell = 0;
        if (!explorer || explorer == GetCurrentProcessId() || !windows_bar::Is(bar) ||
            !GetWindowThreadProcessId(bar, &pid) || pid != explorer ||
            !GetWindowThreadProcessId(GetShellWindow(), &shell) || shell != explorer)
            return false;
        for (const auto& p : windows_bar::Positions())
            if (p.monitor == monitor) return p.bar == bar;
        return false;
    }
    bool Missing() const {
        return (settings.search && !search) || (settings.taskView && taskView.empty()) ||
               (settings.widgets && widgets.empty());
    }
};

}  // namespace own::shell_slots
