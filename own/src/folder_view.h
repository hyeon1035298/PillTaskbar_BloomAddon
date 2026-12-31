// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <map>
#include <set>

#include "app_menu.h"
#include "fetch.h"
#include "pins.h"

namespace own {

// The popup, the editor and the bar must agree on which links are still in a folder.
using PinnedKeys = std::set<std::wstring, pins::Less>;
void RememberPin(PinnedKeys& pinned, const App& app);
// Unrelated entries are never opened. Only a fully enumerated directory can return these stamps.
using ExtraEntries = std::map<std::wstring, std::pair<ULONGLONG, ULONGLONG>>;
app_menu::Folder FolderSnapshot(const std::wstring& path, const PinnedKeys& pinned, ExtraEntries* extras = nullptr);
App LocalFolder(const std::wstring& data, const std::wstring& id, int size, bool dark);

}  // namespace own
