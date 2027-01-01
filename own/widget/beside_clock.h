// SPDX-License-Identifier: GPL-3.0-only
// Windows puts the icon of a program it has not met before behind the arrow of its own taskbar.
// The icon is all there is to see of these add-ons, so it takes its place beside the clock itself.
// Windows keeps that choice per program path and an update has a new path, so the choice made for
// the copy before it is carried over. An icon the user has put away stays away.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace bloom::widget {

constexpr wchar_t kIconChoices[] = L"Control Panel\\NotifyIconSettings";

inline std::wstring_view Folder(std::wstring_view path) {
    const auto cut = path.find_last_of(L'\\');
    return path.substr(0, cut == path.npos ? 0 : cut);
}

inline bool SamePath(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}

// Every copy of an add-on lies in <its folder>\<version>\ under the same file name.
inline bool SameAddon(std::wstring_view a, std::wstring_view b) {
    const auto home = Folder(Folder(a));
    return !home.empty() && SamePath(home, Folder(Folder(b))) &&
           SamePath(a.substr(Folder(a).size()), b.substr(Folder(b).size()));
}

// False while Windows has not written its entry for this icon, which it does just after the icon
// is added. An entry that already says whether the icon is shown is left as it is.
inline bool ShowBesideClock(HKEY choices, std::wstring_view program, DWORD icon) {
    std::wstring entry;
    DWORD shown = 1;
    ULONGLONG newest = 0;
    wchar_t name[64], path[1024];
    for (DWORD i = 0;; ++i) {
        DWORD length = ARRAYSIZE(name), size = sizeof(path), id = 0, choice = 0;
        FILETIME when{};
        if (RegEnumKeyExW(choices, i, name, &length, nullptr, nullptr, nullptr, &when)) break;
        if (RegGetValueW(choices, name, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, path, &size) ||
            !SameAddon(path, program))
            continue;
        size = sizeof(id);
        if (RegGetValueW(choices, name, L"UID", RRF_RT_REG_DWORD, nullptr, &id, &size) || id != icon) continue;
        size = sizeof(choice);
        const bool chosen = !RegGetValueW(choices, name, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &choice, &size);
        const auto written = ULONGLONG(when.dwHighDateTime) << 32 | when.dwLowDateTime;
        if (SamePath(path, program)) {
            if (chosen) return true;
            entry = name;
        } else if (chosen && written > newest) {
            newest = written;
            shown = choice;
        }
    }
    if (entry.empty()) return false;
    RegSetKeyValueW(choices, entry.c_str(), L"IsPromoted", REG_DWORD, &shown, sizeof(shown));
    return true;
}

}  // namespace bloom::widget
