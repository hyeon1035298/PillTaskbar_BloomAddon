// SPDX-License-Identifier: GPL-3.0-only

#include "taskbar_mode.h"

#include <windows.h>

#include "addon_protocol.h"
#include "util.h"

namespace host {

namespace {

constexpr wchar_t kModeKey[] = L"taskbar.mode";
constexpr wchar_t kEnabledKey[] = L"pill.enabled";

bool Missing(const std::wstring& file) {
    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

}  // namespace

TaskbarMode ModeIn(const json::Value& values) {
    using Type = json::Value::Type;
    if (values.type != Type::Object) return TaskbarMode::Unknown;
    const json::Value& mode = values.Get(kModeKey);
    if (!mode.IsNull()) {
        // Windows' own mode leaves pill.enabled to the mod.
        if (mode.AsString() == L"windows") return TaskbarMode::Windows;
        if (mode.AsString() != L"own") return TaskbarMode::Unknown;
    }
    const json::Value& enabled = values.Get(kEnabledKey);
    switch (enabled.type) {
        case Type::Null:
            return TaskbarMode::Own;
        case Type::Bool:
            return enabled.b ? TaskbarMode::Own : TaskbarMode::Native;
        case Type::Int:
            return enabled.i ? TaskbarMode::Own : TaskbarMode::Native;
        default:
            return TaskbarMode::Unknown;
    }
}

TaskbarMode ReadTaskbarMode(bool offered, const std::wstring& dataDir) {
    if (!offered) return TaskbarMode::Windows;
    const std::wstring file = JoinPath(dataDir, addon::kValuesFile);
    if (Missing(file)) return ModeIn(json::Value::Obj());
    std::string bytes;
    json::Value values;
    if (!ReadFileBytes(file, bytes) || !json::Parse(bytes, values)) return TaskbarMode::Unknown;
    return ModeIn(values);
}

}  // namespace host
