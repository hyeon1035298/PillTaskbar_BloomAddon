// SPDX-License-Identifier: GPL-3.0-only

#include "autohide.h"

#include <windows.h>
#include <shellapi.h>

#include "addon_protocol.h"
#include "util.h"

namespace host {

namespace {

// Written by tools/make-schema.py next to the host.
constexpr wchar_t kSchemaFile[] = L"settings.schema.json";

const json::Value& SchemaDefault(const json::Value& schema, const std::wstring& key) {
    static const json::Value kNull;
    for (auto& group : schema.Get(L"groups").items)
        for (auto& item : group.Get(L"items").items)
            if (item.Get(L"key").AsString() == key) return item.Get(L"default");
    return kNull;
}

// ABM_SETSTATE changes only the running taskbar. A new explorer takes auto-hide from
// byte 8 of this value (the ABS_ flags), so without it every sign-in starts with the
// taskbar's room kept until the add-on is back, and windows placed meanwhile stay short.
void StoreAutoHide() {
    constexpr wchar_t kKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StuckRects3";
    BYTE blob[256];
    DWORD size = sizeof(blob);
    LSTATUS err = RegGetValueW(HKEY_CURRENT_USER, kKey, L"Settings", RRF_RT_REG_BINARY, nullptr, blob, &size);
    if (err != ERROR_SUCCESS || size <= 8) {
        Log(L"taskbar auto-hide not stored for the next start: no StuckRects3 settings (%ld, %lu bytes)", err,
            size);
        return;
    }
    if (blob[8] & ABS_AUTOHIDE) return;
    blob[8] |= ABS_AUTOHIDE;
    err = RegSetKeyValueW(HKEY_CURRENT_USER, kKey, L"Settings", REG_BINARY, blob, size);
    Log(err == ERROR_SUCCESS ? L"taskbar auto-hide stored for the next start"
                             : L"taskbar auto-hide not stored for the next start (%ld)",
        err);
}

}  // namespace

bool IslandWanted(const json::Value& values, const json::Value& schema) {
    auto on = [&](const wchar_t* key) {
        const json::Value& v = values.Get(key);
        return (v.IsNull() ? SchemaDefault(schema, key) : v).AsBool();
    };
    return on(L"island.enabled") && on(L"autohide.enabled");
}

void KeepAutoHideForIsland(const std::wstring& dataDir) {
    std::string bytes;
    json::Value values, schema;
    // No values.json: every setting at its default. One that can't be read: nothing is known.
    std::wstring valuesFile = JoinPath(dataDir, addon::kValuesFile);
    if (FileExists(valuesFile) && (!ReadFileBytes(valuesFile, bytes) || !json::Parse(bytes, values))) return;
    if (ReadFileBytes(JoinPath(ExeDir(), kSchemaFile), bytes) && !json::Parse(bytes, schema)) schema = {};
    if (!IslandWanted(values, schema)) return;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    UINT state = (UINT)SHAppBarMessage(ABM_GETSTATE, &data);
    if (!(state & ABS_AUTOHIDE)) {
        data.lParam = state | ABS_AUTOHIDE;
        SHAppBarMessage(ABM_SETSTATE, &data);
        bool on = SHAppBarMessage(ABM_GETSTATE, &data) & ABS_AUTOHIDE;
        Log(on ? L"taskbar auto-hide was off; turned it on for the island"
               : L"taskbar auto-hide is off and did not turn on");
        if (!on) return;
    }
    StoreAutoHide();
}

}  // namespace host
