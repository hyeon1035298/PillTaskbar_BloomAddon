// SPDX-License-Identifier: GPL-3.0-only

#include "state.h"

#include <algorithm>

#include "addon_protocol.h"
#include "json.h"
#include "taskbar_recovery.h"
#include "util.h"

namespace host {

using json::Value;

const wchar_t* ExitReason(int code) {
    switch (code) {
        case addon::kExitCrashes: return L"crashes";
        case addon::kExitNoSymbols: return L"noSymbols";
        case addon::kExitWindhawk: return L"windhawk";
        case addon::kExitBlocked: return L"blocked";
        case addon::kExitDownload: return L"download";
        case addon::kExitRestart: return L"restart";
        default: return L"error";
    }
}

std::string SerializeHostState(const HostState& s) {
    Value v = Value::Obj();
    v.Set(L"v", Value::Int(1));
    v.Set(L"version", Value::Str(s.version));
    v.Set(L"pid", Value::Int(s.pid));
    v.Set(L"phase", Value::Str(s.phase));
    v.Set(L"reason", Value::Str(s.reason));
    Value progress = Value::Obj();
    progress.Set(L"done", Value::Int((int64_t)s.done));
    progress.Set(L"total", Value::Int((int64_t)s.total));
    v.Set(L"progress", progress);
    v.Set(L"safeMode", Value::Bool(s.safeMode));
    if (s.loaded) {
        Value l = Value::Obj();
        l.Set(L"pid", Value::Int(s.loaded->pid));
        l.Set(L"created", Value::Int((int64_t)s.loaded->created));
        l.Set(L"at", Value::Str(IsoTime(s.loaded->at)));
        if (s.loaded->attachedAt) l.Set(L"attachedAt", Value::Str(IsoTime(s.loaded->attachedAt)));
        l.Set(L"groups", Value::Int(s.loaded->groups));
        l.Set(L"added", Value::Int(s.loaded->added));
        if (s.loaded->embedded) l.Set(L"embedded", Value::Bool(true));
        if (!s.loaded->viewKey.empty()) l.Set(L"viewKey", Value::Str(s.loaded->viewKey));
        if (!s.loaded->trayKey.empty()) l.Set(L"trayKey", Value::Str(s.loaded->trayKey));
        v.Set(L"loaded", l);
    } else {
        v.Set(L"loaded", Value::Null());
    }
    Value crashes = Value::Arr();
    for (uint64_t c : s.crashes) crashes.Push(Value::Str(IsoTime(c)));
    v.Set(L"crashes", crashes);
    if (!s.addonCrashes.empty()) {
        Value direct = Value::Arr();
        for (uint64_t c : s.addonCrashes) direct.Push(Value::Str(IsoTime(c)));
        v.Set(L"addonCrashes", direct);
    }
    if (s.retryAfter) v.Set(L"retryAfter", Value::Str(IsoTime(s.retryAfter)));
    if (s.lastFaultGroup) v.Set(L"lastFaultGroup", Value::Int(s.lastFaultGroup));
    if (s.heldGroup) v.Set(L"heldGroup", Value::Int(s.heldGroup));
    if (s.trips) v.Set(L"trips", Value::Int(s.trips));
    if (s.tripGroup) v.Set(L"tripGroup", Value::Int(s.tripGroup));
    if (s.disabledGroup) v.Set(L"disabledGroup", Value::Int(s.disabledGroup));
    if (!s.disabledKey.empty()) v.Set(L"disabledKey", Value::Str(s.disabledKey));
    if (s.panelTrips) v.Set(L"panelTrips", Value::Int(s.panelTrips));
    if (!s.symbolsSource.empty()) v.Set(L"symbolsSource", Value::Str(s.symbolsSource));
    if ((s.symbolsSource == L"none" || s.symbolsSource == L"partial") && EqualsNoCase(addon::kId, L"pill-taskbar")) {
        // Capabilities, not a claim that a setting is enabled or its hook is live.
        Value independent = Value::Arr();
        for (auto name : {L"autoHideTimers", L"folderLaunch", L"panelPositioning"}) independent.Push(Value::Str(name));
        v.Set(L"symbolIndependent", independent);
    }
    if (!s.portedFrom.empty()) v.Set(L"portedFrom", Value::Str(s.portedFrom));
    v.Set(L"at", Value::Str(IsoTime(s.at)));
    return json::Write(v);
}

bool ParseHostState(const std::string& utf8, HostState& out) {
    Value v;
    if (!json::Parse(utf8, v) || v.type != Value::Type::Object) return false;
    HostState s;
    s.version = v.Get(L"version").AsString();
    s.pid = (DWORD)v.Get(L"pid").AsInt();
    s.phase = v.Get(L"phase").AsString(L"stopped");
    s.reason = v.Get(L"reason").AsString();
    s.done = (uint64_t)v.Get(L"progress").Get(L"done").AsInt();
    s.total = (uint64_t)v.Get(L"progress").Get(L"total").AsInt();
    s.safeMode = v.Get(L"safeMode").AsBool();
    const Value& l = v.Get(L"loaded");
    if (l.type == Value::Type::Object) {
        LoadedRecord r;
        r.pid = (DWORD)l.Get(L"pid").AsInt();
        r.created = (uint64_t)l.Get(L"created").AsInt();
        ParseIsoTime(l.Get(L"at").AsString(), r.at);
        ParseIsoTime(l.Get(L"attachedAt").AsString(), r.attachedAt);
        r.groups = (DWORD)l.Get(L"groups").AsInt();
        r.added = (DWORD)l.Get(L"added").AsInt();
        r.embedded = l.Get(L"embedded").AsBool();
        r.viewKey = l.Get(L"viewKey").AsString();
        r.trayKey = l.Get(L"trayKey").AsString();
        if (r.pid) s.loaded = r;
    }
    for (const Value& c : v.Get(L"crashes").items) {
        uint64_t t;
        if (ParseIsoTime(c.AsString(), t)) s.crashes.push_back(t);
    }
    for (const Value& c : v.Get(L"addonCrashes").items) {
        uint64_t t;
        if (ParseIsoTime(c.AsString(), t)) s.addonCrashes.push_back(t);
    }
    ParseIsoTime(v.Get(L"retryAfter").AsString(), s.retryAfter);
    s.lastFaultGroup = (DWORD)v.Get(L"lastFaultGroup").AsInt();
    s.heldGroup = (DWORD)v.Get(L"heldGroup").AsInt();
    s.trips = (DWORD)v.Get(L"trips").AsInt();
    s.tripGroup = (DWORD)v.Get(L"tripGroup").AsInt();
    s.disabledGroup = (DWORD)v.Get(L"disabledGroup").AsInt();
    s.disabledKey = v.Get(L"disabledKey").AsString();
    s.panelTrips = (DWORD)v.Get(L"panelTrips").AsInt();
    s.symbolsSource = v.Get(L"symbolsSource").AsString();
    s.portedFrom = v.Get(L"portedFrom").AsString();
    ParseIsoTime(v.Get(L"at").AsString(), s.at);
    out = std::move(s);
    return true;
}

bool ParseRuntimeState(const std::string& utf8, RuntimeState& out) {
    Value v;
    if (!json::Parse(utf8, v) || v.type != Value::Type::Object) return false;
    out.version = v.Get(L"version").AsString();
    out.pid = (DWORD)v.Get(L"pid").AsInt();
    out.state = v.Get(L"state").AsString();
    out.reason = v.Get(L"reason").AsString();
    out.degraded.clear();
    for (const Value& d : v.Get(L"degraded").items)
        if (!d.AsString().empty()) out.degraded.push_back(d.AsString());
    out.at = 0;
    ParseIsoTime(v.Get(L"at").AsString(), out.at);
    return true;
}

void StateFile::Init(const std::wstring& dataDir, bool readOnly) {
    path_ = JoinPath(dataDir, addon::kHostStateFile);
    runtimePath_ = JoinPath(dataDir, addon::kRuntimeStateFile);
    panelRuntimePath_ = JoinPath(dataDir, addon::kPanelRuntimeStateFile);
    readOnly_ = readOnly;
}

void StateFile::Load() {
    std::string bytes;
    HostState s;
    if (ReadFileBytes(path_, bytes) && ParseHostState(bytes, s)) state_ = std::move(s);
}

bool StateFile::Save() {
    // Compare before stamping the new version, including a leftover crash
    // attributed to the previous runtime on this host's first write.
    RefreshDisabledGroup(state_, addon::kVersion);
    state_.version = addon::kVersion;
    state_.pid = GetCurrentProcessId();
    state_.at = NowTicks();
    PruneCrashes(state_.crashes, state_.at);
    PruneCrashes(state_.addonCrashes, state_.at);
    if (state_.crashes.empty()) state_.lastFaultGroup = 0;
    if (!CrashPauseMs(state_, state_.at)) {
        state_.retryAfter = 0;
        state_.heldGroup = 0;
    }
    if (readOnly_) return true;
    bool ok = WriteFileAtomic(path_, SerializeHostState(state_));
    if (!ok) Log(L"could not write %ls (%lu)", addon::kHostStateFile, GetLastError());
    return ok;
}

void StateFile::SetPhase(const std::wstring& phase, const std::wstring& reason) {
    state_.phase = phase;
    state_.reason = reason;
    if (phase != L"symbols") state_.done = state_.total = 0;
    Save();
}

bool StateFile::ReadRuntime(RuntimeState& out, bool panel) const {
    std::string bytes;
    return ReadFileBytes(panel ? panelRuntimePath_ : runtimePath_, bytes) && ParseRuntimeState(bytes, out);
}

bool IsCrashExitCode(DWORD code) {
    return (code & 0xF0000000u) == 0xC0000000u;
}

bool CrashCounts(uint64_t injectedAt, uint64_t diedAt, bool inAddon) {
    return injectedAt != 0 && diedAt >= injectedAt && (inAddon || diedAt - injectedAt <= kCrashAfterInjectWindow);
}

bool IsAddonModule(const std::wstring& module, const std::vector<std::wstring>& dlls) {
    const std::wstring ext = L".dll";
    for (const auto& dll : dlls) {
        if (dll.empty()) continue;
        if (EqualsNoCase(module, dll)) return true;
        // The runtime loads a copy "<stem>.r<tick>.dll" while an old image is still mapped.
        if (dll.size() <= ext.size() || !EqualsNoCase(dll.substr(dll.size() - ext.size()), ext)) continue;
        std::wstring prefix = dll.substr(0, dll.size() - ext.size()) + L".r";
        if (module.size() <= prefix.size() + ext.size() || !StartsWithNoCase(module, prefix) ||
            !EqualsNoCase(module.substr(module.size() - ext.size()), ext))
            continue;
        std::wstring tick = module.substr(prefix.size(), module.size() - prefix.size() - ext.size());
        if (std::all_of(tick.begin(), tick.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) return true;
    }
    return false;
}

void PruneCrashes(std::vector<uint64_t>& crashes, uint64_t now) {
    std::erase_if(crashes, [&](uint64_t t) { return t + kCrashCountWindow < now; });
    std::sort(crashes.begin(), crashes.end());
}

bool RecordCrash(HostState& s, uint64_t diedAt, uint64_t now) {
    s.crashes.push_back(diedAt);
    PruneCrashes(s.crashes, now);
    return s.crashes.size() >= kCrashesForSafeMode;
}

HostState AfterCrash(HostState state,
                     uint64_t injectedAt,
                     uint64_t diedAt,
                     uint64_t now,
                     bool inAddon,
                     bool alreadyCounted,
                     DWORD group,
                     DWORD previousGroup) {
    if (!CrashCounts(injectedAt, diedAt, inAddon)) return state;
    if (inAddon) {
        state.addonCrashes.push_back(diedAt);
        PruneCrashes(state.addonCrashes, now);
        if (state.addonCrashes.size() >= kCrashesForSafeMode) state.safeMode = true;
    }
    if (alreadyCounted) {
        // The exit code tripped the breaker before its module was known.
        // A delayed event can narrow this pause but never add a third exit.
        if (!inAddon && group && group == previousGroup && state.retryAfter > now) state.heldGroup = group;
    } else if (RecordCrash(state, diedAt, now)) {
        // Wait out the entire window before trying an ambiguous fault again.
        // Restarting the host must not restart a crashing desktop in a loop.
        // Two faults in the same independent group: first try without
        // that group. Another fault during isolation breaks the whole loop.
        state.heldGroup = !inAddon && group == state.lastFaultGroup && state.retryAfter <= now ? group : 0;
        state.retryAfter = diedAt + kCrashCountWindow;
    }
    state.lastFaultGroup = group;
    return state;
}

DWORD CrashPauseMs(const HostState& state, uint64_t now) {
    if (state.retryAfter <= now || state.retryAfter - now > kCrashCountWindow) return 0;
    return (DWORD)((state.retryAfter - now + kTicksPerMs - 1) / kTicksPerMs);
}

bool RefreshDisabledGroup(HostState& s, std::wstring_view version, std::wstring_view key) {
    if (!s.disabledGroup) return false;
    // An old state may lack a key, and the package may not be present yet.
    // Neither is proof that the failing image has changed.
    bool newVersion = !s.version.empty() && s.version != version;
    bool newImage = !s.disabledKey.empty() && !key.empty() && s.disabledKey != key;
    if (!newVersion && !newImage) {
        if (!s.disabledKey.empty() || key.empty()) return false;
        s.disabledKey = key;
        return true;
    }
    if (s.tripGroup == s.disabledGroup) s.trips = s.tripGroup = 0;
    if (s.heldGroup == s.disabledGroup) {
        s.heldGroup = 0;
        s.retryAfter = 0;
    }
    s.disabledGroup = 0;
    s.disabledKey.clear();
    if (s.reason == L"crashDisabled") s.reason.clear();
    return true;
}

void ResetBreakers(HostState& s) {
    s.safeMode = false;
    s.crashes.clear();
    s.addonCrashes.clear();
    s.retryAfter = 0;
    s.lastFaultGroup = s.heldGroup = 0;
    s.trips = s.tripGroup = s.disabledGroup = s.panelTrips = 0;
    s.disabledKey.clear();
    if (s.reason == L"crashDisabled") s.reason.clear();
}

void HealthyRun(HostState& s, const LoadedRecord& loaded, uint64_t until) {
    // A pause, a host restart and a long time spent with a group missing
    // are not evidence that its hooks ran successfully.
    // A latched group remains disabled. After the rest has run for an
    // hour, an unrelated first failure need not switch off the rest too.
    if (s.trips && !s.safeMode && (s.disabledGroup || !s.tripGroup || (s.tripGroup & loaded.groups)) &&
        loaded.Attachment() && until >= loaded.Attachment() && until - loaded.Attachment() >= kHealthyRun) {
        s.trips = s.tripGroup = 0;
    }
}

HostState AttachmentCrash(HostState state,
                          const LoadedRecord& loaded,
                          uint64_t diedAt,
                          uint64_t now,
                          bool inAddon,
                          DWORD group) {
    if (state.phase == L"running") HealthyRun(state, loaded, diedAt);
    if (!CrashCounts(loaded.Attachment(), diedAt, inAddon)) return state;
    // A fault while that group was withheld is evidence against isolating
    // it again. Do not attribute the fault to a hook which was never armed.
    if (inAddon || !(loaded.groups & group)) group = 0;
    state = AfterCrash(std::move(state), loaded.Attachment(), diedAt, now, inAddon, false, group);
    if (!state.trips) {
        state.trips = 1;
        state.tripGroup = group;
        if (group && !state.disabledGroup) {
            // Test the remaining hooks alone before a single live reattach.
            state.heldGroup = group;
            state.retryAfter = diedAt + kCrashCountWindow;
        }
    } else {
        state.trips = 2;
        if (!state.disabledGroup && group && group == state.tripGroup) {
            state.disabledGroup = group;
            state.disabledKey = group == taskbar_recovery::kView ? loaded.viewKey : loaded.trayKey;
            state.heldGroup = group;
            state.retryAfter = 0;
        } else {
            state.safeMode = true;
        }
    }
    return state;
}

}  // namespace host
