// SPDX-License-Identifier: GPL-3.0-only
#include "values.h"

#include <map>

#include "../../host/json.h"
#include "../src/file.h"

namespace pages {

namespace {
std::map<std::wstring, std::wstring> g_values;
std::wstring g_folder;
}  // namespace

void ReadValues(const std::wstring& folder) {
    using host::json::Value;
    g_folder = folder;
    Value read;
    if (!host::json::Parse(own::ReadFileText(folder + L"\\values.json"), read)) return;
    g_values.clear();
    for (const auto& [name, value] : read.fields)
        g_values[name] = value.type == Value::Type::String ? value.AsString()
                         : value.type == Value::Type::Bool ? (value.AsBool() ? L"1" : L"0")
                                                           : std::to_wstring(value.AsInt());
}

std::optional<std::wstring> Value(const std::wstring& name) {
    const auto at = g_values.find(name);
    return at == g_values.end() ? std::nullopt : std::optional(at->second);
}

const std::wstring& Folder() {
    return g_folder;
}

}  // namespace pages
