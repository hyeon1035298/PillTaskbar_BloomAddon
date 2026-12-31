// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "file.h"
#include "pins.h"

namespace own::identity {

// Comparison only. Neither a recorded ID nor an expanded path is a launch address.
inline bool DrivePath(std::wstring_view path) {
    return path.size() > 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/') &&
           ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'));
}

// Common paths are compared for every visible window and pin. Never turn a redraw into a round
// trip through the known-folder service for each pair.
inline std::wstring KnownBase(const std::wstring& guid) {
    static thread_local std::map<std::wstring, std::wstring, pins::Less> known;
    if (auto it = known.find(guid); it != known.end()) return it->second;
    GUID id{};
    PWSTR folder = nullptr;
    std::wstring path;
    if (SUCCEEDED(CLSIDFromString(guid.c_str(), &id)) &&
        SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &folder)) && folder) {
        path = folder;
        if (path.ends_with(L'\\')) path.pop_back();
        known.emplace(guid, path);
    }
    CoTaskMemFree(folder);
    return path;
}

inline std::wstring Key(std::wstring text) {
    if (text.empty() || text.size() > 4096 || text.find_first_of(L"\"|") != text.npos ||
        std::any_of(text.begin(), text.end(), [](wchar_t c) { return c < L' '; }))
        return {};
    constexpr std::wstring_view apps = L"shell:AppsFolder\\";
    if (!_wcsnicmp(text.c_str(), apps.data(), apps.size())) text = text.substr(apps.size());
    if (DrivePath(text) || text.starts_with(L'{')) std::replace(text.begin(), text.end(), L'/', L'\\');
    if (text.starts_with(L'{') && text.find(L"}\\") == 37) {
        auto path = KnownBase(text.substr(0, 38));
        if (!path.empty()) text = path + text.substr(38);
    }
    if (DrivePath(text) && (text.contains(L"\\.") || text.contains(L"\\\\"))) {
        wchar_t full[4096];
        const auto n = GetFullPathNameW(text.c_str(), ARRAYSIZE(full), full, nullptr);
        if (n && n < ARRAYSIZE(full)) text.assign(full, n);
    }
    return text;
}

// The process is evidence for a path-shaped Windows ID, never for a different, named app sharing its host.
inline std::wstring WindowKey(const std::wstring& app, const std::wstring& path) {
    auto key = Key(app);
    if (key.starts_with(L'{') && key.find(L"}\\") != key.npos && DrivePath(path)) return Key(path);
    return key;
}

inline bool Program(std::wstring_view path) {
    return DrivePath(path) && path.size() > 7 && path.find(L':', 2) == path.npos &&
           CompareStringOrdinal(path.data() + path.size() - 4, 4, L".exe", 4, TRUE) == CSTR_EQUAL;
}

inline std::wstring Named(const std::wstring& id) {
    auto key = Key(id);
    constexpr std::wstring_view reserved = L"TaskbarFolders.";
    if (key.find_first_of(L"\\/:") != key.npos || key.starts_with(L"--") ||
        !_wcsnicmp(key.c_str(), reserved.data(), reserved.size()))
        return {};
    return key;
}

using Notes = std::map<std::wstring, std::wstring, pins::Less>;

// .appids is UTF-16LE. Only look up names actually enumerated in this folder, never paths from the file.
inline Notes ParseNotes(std::wstring_view lines) {
    Notes notes;
    if (lines.starts_with(L'\xfeff')) lines.remove_prefix(1);
    while (!lines.empty()) {
        auto line = lines.substr(0, lines.find(L'\n'));
        lines.remove_prefix(std::min(line.size() + 1, lines.size()));
        if (line.ends_with(L'\r')) line.remove_suffix(1);
        const auto tab = line.find(L'\t');
        if (!tab || tab == line.npos || line.find(L'\0') != line.npos) continue;
        auto key = Key(std::wstring(line.substr(tab + 1)));
        if (key.empty()) continue;
        auto [it, inserted] = notes.emplace(std::wstring(line.substr(0, tab)), key);
        if (!inserted && !pins::Same(it->second, key)) it->second.clear();
    }
    return notes;
}

inline Notes ReadNotes(const std::wstring& folder) {
    const auto bytes = ReadFileText(folder + L"\\.appids");
    if (bytes.size() % sizeof(wchar_t)) return {};
    std::wstring lines(bytes.size() / sizeof(wchar_t), L'\0');
    std::memcpy(lines.data(), bytes.data(), bytes.size());
    return ParseNotes(lines);
}

struct Shortcut {
    std::wstring target, appsItem, explicitId, recorded, resolved;
    bool arguments = false;
};

inline std::vector<std::wstring> Keys(const Shortcut& link) {
    std::vector<std::wstring> keys;
    const auto target = Key(link.target);
    if (!link.target.empty() && !Program(target)) return keys;
    std::wstring id;
    for (const auto* source : {&link.appsItem, &link.explicitId, &link.recorded, &link.resolved}) {
        if (source->empty()) continue;
        const auto key = Key(*source);
        if (!link.arguments && target.empty() && Program(key)) return {key};
        id = Named(key);
        if (!id.empty()) break;
    }
    // Only the system Explorer has this named shell identity. A folder argument alone is not evidence.
    constexpr wchar_t explorerId[] = L"Microsoft.Windows.Explorer";
    constexpr std::wstring_view file = L"\\explorer.exe";
    if (pins::Same(id, explorerId) ||
        (target.size() >= file.size() && !_wcsicmp(target.c_str() + target.size() - file.size(), file.data()))) {
        wchar_t guid[40]{};
        StringFromGUID2(FOLDERID_Windows, guid, ARRAYSIZE(guid));
        const auto system = KnownBase(guid);
        const auto explorer = system + L"\\explorer.exe";
        if (pins::Same(id, explorerId)) {
            if (link.arguments || system.empty() || (!target.empty() && !pins::Same(target, explorer))) return {};
            return {id, explorer};
        }
        if (id.empty() && !link.arguments && !system.empty() && pins::Same(target, explorer)) id = explorerId;
    }
    if (!id.empty()) keys.push_back(id);
    // A document, a profile or a web app must not pick up every window of the host program.
    if (!link.arguments && !target.empty() && link.appsItem.empty() && !id.contains(L'!')) keys.push_back(target);
    return keys;
}

}  // namespace own::identity
