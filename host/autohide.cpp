// SPDX-License-Identifier: GPL-3.0-only

#include "autohide.h"

#include "tray_state.h"
#include "addon_protocol.h"
#include "standin.h"
#include "taskbar_mode.h"
#include "util.h"

namespace host {

namespace {

// Written by tools/make-schema.py next to the host.
constexpr wchar_t kSchemaFile[] = L"settings.schema.json";
constexpr wchar_t kIsland[] = L"island.enabled";
constexpr wchar_t kHide[] = L"autohide.enabled";

const json::Value& SchemaDefault(const json::Value& schema, const std::wstring& key) {
    static const json::Value kNull;
    for (auto& group : schema.Get(L"groups").items)
        for (auto& item : group.Get(L"items").items)
            if (item.Get(L"key").AsString() == key) return item.Get(L"default");
    return kNull;
}

bool Wanted(const json::Value& values, bool islandDefault, bool hideDefault) {
    return values.Get(kIsland).AsBool(islandDefault) && values.Get(kHide).AsBool(hideDefault);
}

}  // namespace

bool IslandAutoHide::Guarded() const {
    return recovery_ && WaitForSingleObject(ready_.get(), 0) == WAIT_OBJECT_0 &&
           WaitForSingleObject(recovery_.get(), 0) == WAIT_TIMEOUT;
}

void IslandAutoHide::Arm() {
    if (recovery_ && WaitForSingleObject(recovery_.get(), 0) == WAIT_TIMEOUT) return;
    recovery_.Reset();
    starting_ = false;
    if (!ready_) {
        ready_.Reset(CreateEventW(nullptr, TRUE, FALSE, own::guard::IslandName(GetCurrentProcessId()).c_str()));
        if (!ready_ || GetLastError() == ERROR_ALREADY_EXISTS) {
            ready_.Reset();
            return;
        }
    }
    if (!ResetEvent(ready_.get())) return;
    recovery_ = StartIslandGuard();
    starting_ = bool(recovery_);
}

// Keep retrying a lost watcher while we owe a restore, without replaying the
// activation (the user may have changed the Windows setting since then).
bool IslandAutoHide::CheckRecovery() {
    if (!ready_ || Guarded()) return true;
    {
        own::tray::Claim claim;
        if (!claim.fixedBy) return false;
        if (*claim.fixedBy != GetCurrentProcessId()) return true;
    }
    Arm();
    return false;
}

void IslandAutoHide::RecoverySignalled() {
    if (starting_) {
        starting_ = false;
    } else {
        recovery_.Reset();
        CheckRecovery();
    }
}

bool IslandAutoHide::Apply(HWND bar, bool wanted) {
    const DWORD pid = GetCurrentProcessId();
    const HANDLE token = own::tray::Token(pid);
    {
        own::tray::Claim claim;
        if (!claim.fixedBy || !bar || bar != own::tray::Main()) return false;
        const HANDLE keeper = GetPropW(bar, own::tray::kKeeper);
        if ((keeper && keeper != token) || (*claim.fixedBy && *claim.fixedBy != pid)) return false;
        if (!wanted) return (keeper != token && *claim.fixedBy != pid) || own::tray::Restore(pid);
        DWORD state = 0;
        if (!own::tray::State(bar, ABM_GETSTATE, state)) return false;
        if ((state & ABS_AUTOHIDE) && *claim.fixedBy != pid) return true;
        if (Guarded()) {
            if (state & ABS_AUTOHIDE) return true;
            if (!SetPropW(bar, own::tray::kKeeper, token) ||
                !SetPropW(bar, own::tray::kUserState, HANDLE(UINT_PTR(state) + 1)))
                return false;
            *claim.fixedBy = pid;
            if (!Guarded() || !own::tray::SetHide(bar, state, true)) return false;
            Log(L"using temporary auto-hide for the island");
            return true;
        }
    }
    // Activation is retried from fresh settings and a fresh claim after the
    // handshake. Starting the helper must not delay a stop or another owner.
    Arm();
    return false;
}

bool IslandWanted(const json::Value& values, const json::Value& schema) {
    return Wanted(values, SchemaDefault(schema, kIsland).AsBool(), SchemaDefault(schema, kHide).AsBool());
}

void KeepAutoHideForIsland(const std::wstring& dataDir) {
    static IslandAutoHide island;
    if (!island.Sync(dataDir, false, own::tray::Main()) && island.RecoveryWait() &&
        WaitForSingleObject(island.RecoveryWait(), own::guard::kStartMs) == WAIT_OBJECT_0) {
        island.RecoverySignalled();
        island.Sync(dataDir, false, own::tray::Main());
    }
}

bool IslandAutoHide::Sync(const std::wstring& dataDir, bool choosesMode, HWND tray) {
    std::string bytes;
    json::Value values = json::Value::Obj();
    const auto file = JoinPath(dataDir, addon::kValuesFile);
    if (ReadFileBytes(file, bytes)) {
        if (!json::Parse(bytes, values) || values.type != json::Value::Type::Object) return false;
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        return false;
    }
    // The settings can already be for the next host while this one is unloading.
    if (choosesMode && ModeIn(values) != TaskbarMode::Windows) return true;
    for (const auto* key : {kIsland, kHide}) {
        const auto& value = values.Get(key);
        if (!value.IsNull() && value.type != json::Value::Type::Bool && value.type != json::Value::Type::Int)
            return true;
    }
    if (!defaultsRead_ && (values.Get(kIsland).IsNull() || values.Get(kHide).IsNull())) {
        json::Value schema;
        if (!ReadFileBytes(JoinPath(ExeDir(), kSchemaFile), bytes) || !json::Parse(bytes, schema)) return false;
        islandDefault_ = SchemaDefault(schema, kIsland).AsBool();
        hideDefault_ = SchemaDefault(schema, kHide).AsBool();
        defaultsRead_ = true;
    }
    const bool wanted = Wanted(values, islandDefault_, hideDefault_);
    // A log write, a slider or a manual Windows toggle is not another request to hide.
    if (!retry_ && wanted == wanted_ && tray == tray_) return !wanted || CheckRecovery();
    // A timed-out write may still have landed. An undo before the retry must
    // release any recovery record even though activation wasn't confirmed.
    retry_ = (wanted || wanted_ || retry_) && !Apply(tray, wanted);
    if (retry_) return false;
    tray_ = tray;
    wanted_ = wanted;
    return true;
}

}  // namespace host
