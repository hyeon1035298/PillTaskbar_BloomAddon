// SPDX-License-Identifier: GPL-3.0-only
//
// Decisions shared by the startup handshake and the running host. No handles,
// clocks or file access here: a shell lifetime and its last report are inputs.

#pragma once

#include "addon_protocol.h"
#include "state.h"
#include "symbols.h"
#include "taskbar.h"
#include "taskbar_recovery.h"
#include "util.h"

#include <algorithm>

namespace host {

inline constexpr bool kPill = std::wstring_view(addon::kId) == L"pill-taskbar";

// An outdated offsets file is not a missing PDB. Resolve all obtainable
// tables with the ordinary bounded downloads before the first injection.
inline int PrepareStartupSymbols(SymbolOptions options, SymbolReport& report) {
    options.deferOptionalPort = kPill;
    return PrepareSymbols(options, &report);
}

inline DWORD IsolatedGroup(const HostState& state, uint64_t now) {
    using namespace taskbar_recovery;
    if (!kPill) return 0;
    if (state.disabledGroup == kView || state.disabledGroup == kTray) return state.disabledGroup;
    if (!CrashPauseMs(state, now)) return 0;
    return state.heldGroup == kView || state.heldGroup == kTray ? state.heldGroup : 0;
}

// Compare CodeView identities, not table availability. An embedded tray
// belongs to the view's image even if a separate tray is also on disk.
inline std::wstring_view GroupImageKey(const SymbolReport& report, DWORD group) {
    using namespace taskbar_recovery;
    if (!group) return {};
    std::wstring_view key;
    for (const auto& m : report.modules) {
        if (group == kTray && m.embeddedTray) return m.key;
        if (Group(Lower(m.module)) == group) key = m.key;
    }
    return key;
}

// A conclusive absence is different from a failed download. Only the
// former permits an intentionally independent, table-free core.
inline bool CanStartPartial(const SymbolReport& report) {
    bool core = false;
    for (const auto& m : report.modules) {
        if (m.Ready() || (m.exit == addon::kExitOk && m.unavailable)) {
            if (EqualsNoCase(m.module, L"taskbar.dll")) core = true;
        } else if (m.exit == addon::kExitError || !taskbar_recovery::Group(Lower(m.module))) {
            return false;
        }
    }
    return core;
}

// A replacement explorer can share the previous real tables while a
// missing group is downloading. Any probation or change needs the resolver.
inline bool ReuseTables(const SymbolReport& report, bool guarded, bool unchanged) {
    return !guarded && unchanged && CanStartPartial(report) && report.PortedKeys().empty();
}

// Bloom's download retry belongs to the host only while a partial runtime
// stays up. An absent DLL, unlike a missing PDB, needs a load event, not a timer.
constexpr DWORD kDownloadRetryMs = 30 * 60 * 1000;
constexpr DWORD kEarlyRetryMs = 3000;

inline DWORD DownloadGroups(const SymbolReport& report) {
    DWORD groups = 0;
    for (const auto& m : report.modules)
        if (m.exit == addon::kExitDownload || m.retryPdb) groups |= taskbar_recovery::Group(Lower(m.module));
    return groups;
}

inline int CoreResult(const SymbolReport& report, int fallback) {
    for (const auto& m : report.modules)
        if (EqualsNoCase(m.module, L"taskbar.dll") && m.exit != addon::kExitOk) return m.exit;
    return fallback;
}

inline bool EarlyCoreRetry(int result, bool retried, bool noDownload) {
    return result == addon::kExitDownload && !retried && !noDownload;
}

// Wh_ModInit can only fail for missing symbols in HookTaskbarDll. The
// independent view and tray tables must not be discarded with the core.
inline std::vector<std::wstring> FailedCoreKeys(const SymbolReport& report) {
    for (const auto& m : report.modules)
        if (m.exit == addon::kExitOk && m.ported && EqualsNoCase(m.module, L"taskbar.dll")) return {m.key};
    return {};
}

inline DWORD NextDownloadMs(DWORD groups, bool first) {
    return !groups ? INFINITE : first ? kEarlyRetryMs : kDownloadRetryMs;
}

// Only a withheld group can change. A repair can never replace a working
// table, let alone the core or a module outside this add-on.
inline DWORD MergeRepair(SymbolReport& current, const SymbolReport& result) {
    DWORD recovered = 0;
    for (const auto& m : result.modules) {
        DWORD group = taskbar_recovery::Group(Lower(m.module));
        if (!group || (m.exit == addon::kExitOk && m.key.empty())) continue;
        auto slot = std::find_if(current.modules.begin(), current.modules.end(),
                                 [&](const auto& e) { return EqualsNoCase(e.module, m.module); });
        if (slot == current.modules.end())
            current.modules.push_back(m);
        else if (!slot->Ready())
            *slot = m;
        else
            continue;
        if (m.Ready()) recovered |= group | (m.embeddedTray ? taskbar_recovery::kTray : 0);
    }
    return recovered;
}

inline std::wstring TaskbarNotice(const SymbolReport& report,
                                  DWORD pid,
                                  uint64_t generation,
                                  DWORD held,
                                  bool rebuild = false) {
    auto notice = std::to_wstring(pid) + L":" + std::to_wstring(generation) + (rebuild ? L":rebuild\n" : L"\n");
    for (const auto& m : report.modules) {
        if (!m.Ready()) continue;
        if (m.embeddedTray) {
            // Routing is not approval: a held tray still needs to find its
            // physical owner so it can report unresolved and be resumed.
            notice += L"embedded:" + m.key + L"\n";
            if (!(held & taskbar_recovery::kTray)) notice += L"tray:" + m.key + L"\n";
        }
        if (!(taskbar_recovery::Group(Lower(m.module)) & held)) notice += m.key + L"\n";
    }
    return notice;
}

inline bool NoteAttachment(LoadedRecord& l, std::wstring_view notice, uint64_t now) {
    using namespace taskbar_recovery;
    auto view = GroupKey(notice, kView);
    auto tray = GroupKey(notice, kTray);
    auto embedded = NoticeKey(notice, L"\nembedded:taskbar.view.dll_");
    DWORD groups = (view.empty() ? 0 : kView) | (tray.empty() ? 0 : kTray);
    DWORD added = groups & ~l.groups;
    if (!view.empty() && l.viewKey != view) added |= kView;
    if (!tray.empty() && l.trayKey != tray) added |= kTray;
    bool changed = groups != l.groups;
    l.groups = groups;
    l.embedded = !embedded.empty();
    l.viewKey = l.embedded ? embedded.substr(std::wstring_view(L"embedded:").size()) : view;
    l.trayKey = tray;
    if (!added && l.attachedAt) return changed;
    l.attachedAt = now;
    l.added = added;
    return true;
}

// Only unambiguous ownership is useful for isolation. A shared image may
// contain folded functions; never turn a missing owner into "view".
inline DWORD FunctionOwner(const OffsetsFile& table, DWORD start) {
    using namespace taskbar_recovery;
    DWORD owner = 0;
    for (const auto& [name, rva] : table.entries) {
        if (!rva || *rva != start) continue;
        if (name.contains(L"winrt::Taskbar::implementation::")) owner |= kView;
        if (name.contains(L"winrt::SystemTray::implementation::")) owner |= kTray;
    }
    return owner == (kView | kTray) ? 0 : owner;
}

inline DWORD FaultGroup(const LoadedRecord& l, std::wstring_view module, DWORD owner) {
    using namespace taskbar_recovery;
    DWORD group = Group(module);
    if (group != kView || !l.embedded) return group;
    if (owner) return owner;
    // One new group and one already healthy group: the new attachment is
    // the only candidate we can test in isolation. Otherwise stay global.
    if (l.attachedAt > l.at && l.attachedAt - l.at > kCrashAfterInjectWindow && (l.added == kView || l.added == kTray))
        return l.added;
    return 0;
}

enum class TrayChange { None, Refresh, Rediscover, Settle };

inline TrayChange OnTrayChange(DWORD previousPid, DWORD currentPid, bool live, bool secondPass) {
    if (!previousPid) return TrayChange::None;
    if (!currentPid) return secondPass ? TrayChange::None : TrayChange::Settle;
    if (previousPid != currentPid) return TrayChange::Rediscover;
    return live ? TrayChange::Refresh : TrayChange::None;
}

inline bool SameTaskbar(const Taskbar& a, const Taskbar& b) {
    return a.tray && a.tray == b.tray && a.pid == b.pid && a.tid == b.tid;
}

inline bool SameTree(const Taskbar& a, const Taskbar& b) {
    return SameTaskbar(a, b) && a.island == b.island;
}

inline bool CleanLateUnload(const RuntimeState& rs, DWORD pid, bool stillLoaded, bool retried) {
    return !retried && pid && rs.pid == pid && !stillLoaded && rs.state == L"stopped" && rs.reason.empty();
}

enum class LateStart { Wait, Retry, Fail };

// Only a removed startup hook with no sign that it ran can time out.
// A runtime that did start still owns its ordinary unload handshake.
inline LateStart MissingLoad(DWORD loaded, DWORD unloaded, bool retried) {
    if (loaded != WAIT_TIMEOUT || unloaded != WAIT_TIMEOUT) return LateStart::Wait;
    return retried ? LateStart::Fail : LateStart::Retry;
}

// The old host still owns the mutex. Waiting beyond the ordinary budget
// is safe only while this request has a live client and a usable Stop.
inline bool WaitForHandoff(DWORD result, bool canStop, bool client) {
    return result == WAIT_TIMEOUT && canStop && client;
}

enum class Recovery { Keep, NextProcess, TryOnce, Stop, NextSettings, NewSymbols };

inline Recovery RuntimeRecovery(const RuntimeState& rs, bool retried) {
    if (rs.state == L"refused") return rs.reason == L"restart" ? Recovery::NextProcess : Recovery::Stop;
    if (rs.state == L"initFailed" || rs.state == L"stopped") {
        // An unload with live objects is not a clean slate. Nor can reloading
        // the same real symbol table supply a missing required name.
        if (rs.reason == L"leaked" || rs.reason == L"symbols" || retried) return Recovery::NextProcess;
        return Recovery::TryOnce;
    }
    // In particular, "off" is a decision by the mod, not a failed start.
    return Recovery::Keep;
}

inline Recovery PanelRecovery(bool attempted, bool crash, bool direct) {
    if (!attempted || !crash) return Recovery::Keep;
    // A broken panel must not cost the user their whole taskbar.
    return direct ? Recovery::Stop : Recovery::TryOnce;
}

inline Recovery PanelExit(HostState& s, uint64_t attached, uint64_t now, bool crash, bool direct) {
    if (!attached) return Recovery::Keep;
    if (s.panelTrips == 1 && now >= attached && now - attached >= kHealthyRun) s.panelTrips = 0;
    auto action = PanelRecovery(true, crash && CrashCounts(attached, now, direct), direct);
    if (action == Recovery::Keep) return action;
    s.panelTrips = direct || s.panelTrips ? 2 : 1;
    return s.panelTrips == 2 ? Recovery::Stop : action;
}

// Merge the two one-shot deadlines into the host's existing wait. A held
// group earns no time until a notice actually restores it.
inline DWORD HealthWaitMs(const HostState& s, bool explorer, uint64_t panelAt, uint64_t now) {
    DWORD wait = INFINITE;
    auto include = [&](uint64_t attached) {
        if (!attached) return;
        uint64_t elapsed = now > attached ? now - attached : 0;
        DWORD ms = elapsed >= kHealthyRun ? 0 : (DWORD)((kHealthyRun - elapsed + kTicksPerMs - 1) / kTicksPerMs);
        wait = std::min(wait, ms);
    };
    if (explorer && s.phase == L"running" && s.loaded && s.trips && !s.safeMode &&
        (s.disabledGroup || !s.tripGroup || (s.tripGroup & s.loaded->groups)))
        include(s.loaded->Attachment());
    if (s.panelTrips == 1) include(panelAt);
    return wait;
}

inline Recovery ReloadRecovery(const RuntimeState& rs, bool retried, bool provisionalCore) {
    // A live runtime still watches settings after a failed mod reload.
    // Do not take that recovery path away when retrying cannot help.
    if (rs.state == L"initFailed") {
        if (rs.reason == L"symbols") return provisionalCore ? Recovery::NewSymbols : Recovery::NextSettings;
        if (retried) return Recovery::NextSettings;
    }
    return RuntimeRecovery(rs, retried);
}

}  // namespace host
