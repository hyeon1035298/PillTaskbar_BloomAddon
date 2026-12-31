// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "app_menu.h"
#include "pins.h"

namespace own::folder_pins {

struct Edit {
    std::vector<std::wstring> links;
    bool replace = false;
};

// A member popup never has the right to ungroup the entire folder. As in the compatibility
// popup, taking out the penultimate shortcut leaves the last one in the folder's place.
inline Edit Resolve(const app_menu::Folder& view, unsigned flags, app_menu::Command command) {
    using namespace app_menu;
    if (!(flags & kPinned) || !view.complete) return {};
    const auto page = flags & (kFolder | kFolderMenu);
    const bool ungroup = page == kFolderMenu && command == Command::kUngroup && (flags & kUngroupAllowed);
    const auto index = WPARAM(command) - TakeOut(0);
    if (!ungroup && (page != kFolder || index >= view.links.size())) return {};
    Edit edit;
    edit.replace = ungroup || view.links.size() <= 2;
    if (edit.replace)
        for (size_t i = 0; i < view.links.size(); ++i)
            if (ungroup || i != index) edit.links.push_back(view.path + L"\\" + view.links[i]);
    if (!ungroup) edit.links.push_back(view.path + L"\\" + view.links[index]);
    return edit;
}

// The shortcut itself is the pin: it retains its arguments and icon. Its presence in the pinned
// prefix takes it out of the folder view, without moving it or writing a second source of truth.
// Work on a copy. A failed insertion (including the pin limit) must discard the whole edit.
inline bool Extract(pins::Order& next, const std::wstring& id, const std::vector<std::wstring>& paths, bool ungroup) {
    size_t at = next.Find(id);
    if (at >= next.pinned || paths.empty()) return false;
    if (ungroup) {
        if (!next.Change(pins::Action::kUnpin, id)) return false;
    } else {
        ++at;
    }
    for (const auto& path : paths) {
        if (!pins::Program(path) || _wcsicmp(path.c_str() + path.size() - 4, L".lnk")) return false;
        const auto i = next.Find(path);
        if (i < next.pinned) continue;
        if (i == next.items.size()) next.items.push_back({path, path});
        if (!next.Change(pins::Action::kPin, path)) return false;
        pins::Move{next.pinned - 1, at++}.Apply(next.items.begin());
    }
    return true;
}

}  // namespace own::folder_pins
