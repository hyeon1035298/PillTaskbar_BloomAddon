// SPDX-License-Identifier: GPL-3.0-only
// The add-on's settings as its source asks for them: from values.json, else the defaults of its settings block.
#pragma once

#include <optional>
#include <string>

namespace pages {

void ReadValues(const std::wstring& folder);
std::optional<std::wstring> Value(const std::wstring& name);
const std::wstring& Folder();

}  // namespace pages
