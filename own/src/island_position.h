// SPDX-License-Identifier: GPL-3.0-only
// Bloom and the taskbar both edit prefs.json. Only the axis being moved belongs to this gesture.
#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "../../host/json.h"
#include "../../host/util.h"
#include "file_update.h"

namespace own::island_position {

using host::json::Value;
inline constexpr int kEnd = 1000, kMiddle = kEnd / 2;
inline constexpr wchar_t kPositions[] = L"islandPositions";

inline int Along(const Value& value) {
    if (value.type == Value::Type::Double && std::isfinite(value.d))
        return int(std::lround(std::clamp(value.d, 0., double(kEnd))));
    if (value.type == Value::Type::Int) return int(std::clamp<int64_t>(value.i, 0, kEnd));
    return kMiddle;
}

// A missing file can be created. An existing file which cannot be read in full must not be replaced.
inline bool Read(const std::wstring& path, Value& root, std::string& bytes) {
    if (host::ReadFileBytes(path, bytes)) {
        if (bytes.empty() ||
            !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0))
            return false;
        return host::json::Parse(bytes, root) && root.type == Value::Type::Object;
    }
    const DWORD error = GetLastError();
    if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
    root = Value::Obj();
    return true;
}

// The displayed position can include an edit that never reached disk. Each drag
// starts from the last value read or published on this axis, even after a conflict.
struct Axis {
    int saved = kMiddle;
    std::optional<int> moved;

    int At() const { return moved.value_or(saved); }

    void Read(int value) {
        if (value != saved) moved.reset();
        saved = value;
    }

    void Published() {
        saved = At();
        moved.reset();
    }
};

// A monitor or its island can disappear while Bloom holds the lock.
struct Edit {
    std::wstring name;
    Axis x, y;

    bool Pending() const { return x.moved || y.moved; }
    void Read(const Value& place) {
        x.Read(Along(place.Get(L"x")));
        y.Read(Along(place.Get(L"y")));
    }
};
inline std::map<std::wstring, Edit> edits;
inline bool waitingForLock = false;

inline void Move(const std::wstring& id, const std::wstring& name, bool side, int at) {
    auto& edit = edits[id];
    edit.name = name;
    (side ? edit.y : edit.x).moved = at;
}

// A save followed by an external edit can leave two identical options snapshots.
inline void Observe(const Value& places) {
    if (!places.IsNull() && places.type != Value::Type::Object) return;
    for (auto& [id, edit] : edits) {
        const auto& record = places.Get(id);
        if (record.IsNull() || record.type == Value::Type::Object) edit.Read(record);
    }
}

inline int Place(const std::wstring& id, bool side, int x, int y) {
    auto [it, first] = edits.try_emplace(id);
    auto& edit = it->second;
    if (first) {
        edit.x.saved = x;
        edit.y.saved = y;
    }
    return (side ? edit.y : edit.x).At();
}

inline const wchar_t* SavePending(const std::wstring& directory) {
    waitingForLock = false;
    if (std::ranges::none_of(edits, [](const auto& item) { return item.second.Pending(); })) return nullptr;
    if (!host::CreateDirs(directory)) return L"cannot create the data directory";
    const auto path = host::JoinPath(directory, L"prefs.json");
    bloom::StagedFile stage(path);
    if (!stage) {
        waitingForLock = true;
        return L"cannot lock prefs.json.tmp";
    }
    Value root;
    std::string before;
    if (!Read(path, root, before)) return L"cannot read prefs.json";
    Value places = root.Get(kPositions);
    if (!places.IsNull() && places.type != Value::Type::Object) return L"islandPositions is not an object";
    bool changed = false;
    for (auto& [id, edit] : edits) {
        if (!edit.Pending()) continue;
        Value record = places.Get(id);
        // Keep an unreadable record untouched without stranding edits for other monitors.
        if (!record.IsNull() && record.type != Value::Type::Object) {
            host::Log(L"discarding island position for %ls: invalid monitor record in prefs.json", edit.name.c_str());
            edit = {};
            continue;
        }
        edit.Read(record);
        if (!edit.Pending()) continue;
        record.Set(L"name", Value::Str(edit.name));
        if (edit.x.moved || record.Get(L"x").IsNull()) record.Set(L"x", Value::Int(edit.x.At()));
        if (edit.y.moved || record.Get(L"y").IsNull()) record.Set(L"y", Value::Int(edit.y.At()));
        places.Set(id, std::move(record));
        changed = true;
    }
    if (!changed) return nullptr;
    root.Set(kPositions, std::move(places));
    const auto bytes = host::json::Write(root);
    if (bytes != before && !file_update::Publish(stage, bytes, before, !before.empty()))
        return L"cannot publish prefs.json";
    for (auto& [id, edit] : edits) {
        edit.x.Published();
        edit.y.Published();
    }
    return nullptr;
}

inline bool Flush(const std::wstring& directory) {
    static bool failed = false;
    const auto* reason = SavePending(directory);
    if (reason && !failed) host::Log(L"island position not saved: %ls", reason);
    failed = reason != nullptr;
    return !failed;
}

}  // namespace own::island_position
