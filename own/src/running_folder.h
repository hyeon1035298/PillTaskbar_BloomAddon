// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "app_identity.h"
#include "bloom_language.h"
#include "fetch.h"
#include "folder_windows.h"
#include "front.h"
#include "pins.h"

namespace own {

// One app on the bar with its windows.
struct Button {
    App app;
    std::vector<AppWindow> windows;
    std::vector<Badge> badges;  // one for each window
    HICON icon = nullptr;       // of a window, where the app has no picture
    bool pinned = false;
    bool canPin = false;
    std::vector<UINT_PTR> pinnable;  // only for the running folder, by window arrival, never by slot
};

namespace running {

inline std::wstring Name(const std::wstring& custom, bloom::Language language) {
    if (!custom.empty() && custom != L"실행 중" && custom.front() != L'.' && custom.back() != L'.' &&
        custom.back() != L' ' && custom.find_first_of(L"\\/:*?\"<>|") == custom.npos &&
        std::none_of(custom.begin(), custom.end(), [](wchar_t ch) { return ch < L' '; }))
        return custom;
    return bloom::Say({L"실행 중", L"Running", L"実行中", L"运行中"}, language);
}

inline bool IsRunning(const App& app) {
    return app.folder && app.path == folder_windows::kRunning;
}

inline bool Holds(const App& folder, const std::wstring& key) {
    if (key.empty()) return false;
    for (size_t at = 0; at < folder.members.size();) {
        const size_t end = std::min(folder.members.find(L'\n', at), folder.members.size());
        if (end - at == key.size() && CompareStringOrdinal(folder.members.data() + at, int(end - at), key.c_str(),
                                                           int(key.size()), TRUE) == CSTR_EQUAL)
            return true;
        at = end + 1;
    }
    return false;
}

inline bool Belongs(const App& folder, const AppWindow& w) {
    return Holds(folder, identity::WindowKey(w.app, w.path));
}

// Work on the displayed copy only. Even during a failed pin enumeration, a verified folder shortcut in
// the display-only prefix still knows its members. It grants no permission to change the pinned order.
inline void Collect(std::vector<Button>& buttons, const std::wstring& name, bool enabled, bool incomplete) {
    Button running;
    auto join = [](Button& group, Button& source) {
        if (source.canPin && IsRunning(group.app))
            for (const auto& w : source.windows) group.pinnable.push_back(w.arrival);
        std::move(source.windows.begin(), source.windows.end(), std::back_inserter(group.windows));
        std::move(source.badges.begin(), source.badges.end(), std::back_inserter(group.badges));
    };
    running.app = {.id = folder_windows::kRunningId, .name = name, .path = folder_windows::kRunning, .folder = true};
    for (auto& b : buttons) {
        if (b.pinned || b.app.folder || b.windows.empty()) continue;
        const auto& window = b.windows.front();
        const auto key = identity::WindowKey(window.app, window.path);
        if (key.empty() || folder_windows::HasPrefix(b.app.id, folder_windows::kFolderId) ||
            folder_windows::HasPrefix(key, folder_windows::kFolderId))
            continue;
        if (incomplete) {
            const auto folder = std::find_if(buttons.begin(), buttons.end(), [&](const Button& candidate) {
                return candidate.app.folder && Holds(candidate.app, key);
            });
            if (folder != buttons.end()) {
                join(*folder, b);
                b.app.id.clear();
                continue;
            }
        }
        if (!enabled) continue;
        join(running, b);
        b.app.id.clear();
    }
    std::erase_if(buttons, [](const Button& b) { return b.app.id.empty(); });
    if (!running.windows.empty()) buttons.push_back(std::move(running));
}

inline bool MayPin(const Button& button, UINT_PTR arrival) {
    return std::find(button.pinnable.begin(), button.pinnable.end(), arrival) != button.pinnable.end();
}

inline std::vector<folder_windows::Member> Members(const Button& button) {
    std::vector<folder_windows::Member> result;
    for (const auto& w : button.windows) result.push_back({w.handle, w.process, w.arrival, MayPin(button, w.arrival)});
    return result;
}

// Leaves out a window that went after the bar last looked, as an answer to the page's own question would.
inline folder_windows::FirstView FirstView(const Button& button, UINT_PTR revision) {
    folder_windows::FirstView view{revision};
    for (const auto& w : button.windows) {
        const folder_windows::Member member{w.handle, w.process, w.arrival, MayPin(button, w.arrival)};
        if (windows_list::Current(w)) view.windows.push_back({w.handle, member.Status(), w.app, w.path});
    }
    return view;
}

}  // namespace running
}  // namespace own
