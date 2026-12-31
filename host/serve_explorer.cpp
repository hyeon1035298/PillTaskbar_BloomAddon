// SPDX-License-Identifier: GPL-3.0-only
#include "serve_session.h"

namespace host::serving {

// Holds off injecting until a new explorer has built its taskbar (ExplorerReady). It
// never blocks: the main loop asks again every kTaskbarReadyPollMs.
bool Host::TaskbarReady(const Taskbar& t) {
    // An explorer that cannot be opened counts as ready; StartExplorer reports it.
    uint64_t ageMs = ProcessAgeMs(t.pid);
    bool island = TaskbarHasIsland(t.tray);
    if (ExplorerReady(island, ageMs)) {
        if (settlingPid_ == t.pid)
            Log(L"explorer %lu is %llu ms old%ls; going on", t.pid, ageMs,
                island ? L"" : L" and its taskbar has no XAML island");
        settlingPid_ = 0;
        return true;
    }
    if (settlingPid_ != t.pid) {
        settlingPid_ = t.pid;
        Log(L"explorer %lu started %llu ms ago; waiting for its taskbar", t.pid, ageMs);
    }
    return false;
}

int Host::StartExplorer(const Taskbar& t) {
    if (!OpenExplorer(t, ex_) || !ExplorerImage(ProcessImagePath(ex_.process.get()))) {
        Log(L"could not open explorer %lu (%lu)", t.pid, GetLastError());
        return kContinue;
    }
    std::vector<std::wstring> mods = ProcessModules(t.pid);
    WindhawkConflict wh = CheckWindhawkRegistry();
    CheckWindhawkModules(mods, wh);
    if (wh.any()) {
        Log(L"Windhawk: %ls", wh.detail.c_str());
        return addon::kExitWindhawk;
    }
    int r = addon::kExitOk;
    if (repair_.Thread()) {
        bool guarded = FileExists(JoinPath(dataDir_, kPortedGuardFile));
        if (!ReuseTables(
                symbols_, guarded,
                RealTablesUnchanged(symbols_, AddonModules(mods), dataDir_, JoinPath(exeDir_, addon::kSymbolList)))) {
            waitForRepair_ = true;
            ex_ = Explorer{};
            return kContinue;
        }
        Log(L"real tables unchanged; reattaching without waiting for optional symbols");
    } else {
        r = Symbols(mods, false);
    }
    if (r == kSymbolsStopped) return kContinue;  // the main loop sees the stop
    HostState& hs = state_.state();
    // Without a single address the injected one has no pill to show, only what needs none (auto-hide
    // timers, folders): the stand-in shows one.
    if (args_.standIn && !symbols_.modules.empty() && symbols_.Source() == L"none" && CanStartPartial(symbols_))
        return Finish(addon::kExitNoSymbols, L"noSymbols");
    if (r != addon::kExitOk && !(kPill && CanStartPartial(symbols_))) {
        hs.symbolsSource.clear();
        hs.portedFrom.clear();
        if (kPill) r = CoreResult(symbols_, r);
        // A build without SystemTray.dll can still be waiting for a core
        // PDB. A missing DLL's exit 11 must not mask a retryable 14.
        if (kPill && EarlyCoreRetry(r, retriedDownload_, args_.noDownload)) {
            retriedDownload_ = true;
            injectNotBefore_ = GetTickCount64() + kEarlyRetryMs;
            state_.SetPhase(L"waiting", symbols_.reason.empty() ? L"download" : symbols_.reason);
            Log(L"core symbols unavailable; one early retry in %lu ms", kEarlyRetryMs);
            ex_ = Explorer{};
            return kContinue;
        }
        return symbols_.reason.empty() ? r : Finish(r, symbols_.reason);
    }
    degraded_ = repairGroups_ = 0;
    RefreshDisabledGroup(hs, addon::kVersion, GroupImageKey(symbols_, hs.disabledGroup));
    repairAt_ = kNoLook;
    if (!repair_.Thread()) {
        retriedDownload_ = true;
        if (kPill && !args_.noDownload) RequestRepair(DownloadGroups(symbols_), kEarlyRetryMs);
    }
    // Preparing symbols can take minutes. An explorer that ended meanwhile is neither
    // hooked nor counted as a crash (nothing was injected); the main loop looks for the
    // next taskbar.
    if (WaitForSingleObject(ex_.process.get(), 0) == WAIT_OBJECT_0) {
        Log(L"explorer %lu exited while the symbols were prepared", t.pid);
        ex_ = Explorer{};
        state_.SetPhase(L"waiting");
        return kContinue;
    }
    // The injected one goes in now, and never beside another.
    if (!ClearStandIn()) return StopPending() ? kContinue : Finish(addon::kExitError);
    // Clearing the previous owner can also restore this same tray window.
    if (kPill) island_.ForgetTray();
    std::vector<std::wstring> ported = symbols_.PortedKeys();
    // No modules in the report: the add-on hooks no symbols, so there is no source.
    hs.symbolsSource = symbols_.Source();
    hs.portedFrom = symbols_.PortedFrom();
    // Armed before ported offsets reach explorer, and kept until none are left.
    if (!SetGuard(dataDir_, ported, NowTicks()) && !ported.empty()) {
        Log(L"could not write %ls; not using ported offsets", kPortedGuardFile);
        return addon::kExitError;
    }
    if (!ported.empty()) Log(L"ported offsets in use (from %ls); crash guard armed", hs.portedFrom.c_str());

    if (RuntimeLoadedIn(t.pid)) {
        RuntimeState rs;
        bool known = state_.ReadRuntime(rs) && rs.pid == t.pid;
        bool live = known && (rs.state == L"running" || rs.state == L"starting" || rs.state == L"reloading" ||
                              rs.state == L"off");
        if (live && rs.version == addon::kVersion && OpenEvents(ex_, false)) {
            HostState& s = state_.state();
            uint64_t at =
                s.loaded && s.loaded->pid == t.pid && s.loaded->created == ex_.created ? s.loaded->at : NowTicks();
            if (!s.loaded || s.loaded->pid != t.pid || s.loaded->created != ex_.created)
                s.loaded = LoadedRecord{t.pid, ex_.created, at};
            ex_.injectedAt = at;
            ex_.runtimeIn = true;
            Log(L"runtime %ls already in explorer %lu (%ls); taking it over", rs.version.c_str(), t.pid,
                rs.state.c_str());
            haveExplorer_ = true;
            if (kPill && !PublishTaskbar()) return addon::kExitError;
            if (rs.state == L"starting") return WaitRuntimeReady();
            ShowDegraded(rs);
            TrimMemory();
            return kContinue;
        }
        if (known && RuntimeRecovery(rs, false) == Recovery::NextProcess && rs.reason != L"symbols") {
            if (OpenEvents(ex_, false)) ex_.runtimeIn = true;
            return AwaitExplorer(L"restart");
        }
        Log(L"explorer %lu has runtime %ls; unloading it first", t.pid, known ? rs.version.c_str() : L"(unknown)");
        if (!OpenEvents(ex_, false) || !UnloadRuntime(ex_, addon::kUnloadWaitMs, Waiter())) {
            Log(L"the old runtime did not unload");
            return AwaitExplorer(L"unloadTimeout");
        }
    }
    if (!TrayStillCurrent()) return kContinue;
    if (kPill && !PublishTaskbar()) return addon::kExitError;
    haveExplorer_ = true;
    return Inject();
}

bool Host::PublishTaskbar(bool rebuild) {
    auto& s = state_.state();
    uint64_t now = NowTicks();
    DWORD held = IsolatedGroup(s, now);
    resumeGroupAt_ = held && !s.disabledGroup ? GetTickCount64() + CrashPauseMs(s, now) : kNoLook;
    auto notice = TaskbarNotice(symbols_, ex_.taskbar.pid, now, held, rebuild);
    // Publish only after writing the extended crash window. A fault can
    // happen on the runtime's first instruction after receiving the notice.
    auto before = s.loaded;
    if (ex_.runtimeIn && s.loaded && NoteAttachment(*s.loaded, notice, now) && !state_.Save()) {
        s.loaded = before;
        return false;
    }
    if (WriteFileAtomic(JoinPath(dataDir_, taskbar_recovery::kReadyFile), Narrow(notice))) {
        approved_ = std::move(notice);
        return true;
    }
    DWORD error = GetLastError();
    s.loaded = before;
    state_.Save();
    Log(L"could not publish the taskbar's approved symbol keys (%lu)", error);
    return false;
}

void Host::RequestRepair(DWORD groups, DWORD delay) {
    const auto& s = state_.state();
    // An absent package can first reveal a changed key on a later load.
    if (!s.disabledGroup || !GroupImageKey(symbols_, s.disabledGroup).empty()) groups &= ~IsolatedGroup(s, NowTicks());
    if (!groups || delay == INFINITE) return;
    repairGroups_ |= groups;
    repairAt_ = std::min(repairAt_, GetTickCount64() + delay);
}

void Host::BeginRepair() {
    DWORD groups = std::exchange(repairGroups_, 0u);
    repairAt_ = kNoLook;
    SymbolOptions options;
    options.dataDir = dataDir_;
    options.symbolList = JoinPath(exeDir_, addon::kSymbolList);
    options.noDownload = args_.noDownload;
    options.noWindhawkCache = args_.noWindhawkCache;
    bool refresh = false;
    for (const auto& target : AddonModules(ProcessModules(ex_.taskbar.pid))) {
        DWORD group = taskbar_recovery::Group(Lower(target.name));
        if (!(group & groups) && !(group == taskbar_recovery::kView && (groups & taskbar_recovery::kTray) &&
                                   ex_.runtimeIn && state_.state().loaded && state_.state().loaded->embedded))
            continue;
        bool known = false;
        for (auto& m : symbols_.modules) {
            if (!EqualsNoCase(m.module, target.name)) continue;
            known = true;
            if (m.Ready()) {
                // A late package can differ from the startup fallback path.
                // Never rewrite a table that might have active hooks.
                CodeView cv;
                if (!ReadCodeView(target.path, cv) || ModuleKey(m.module, cv) == m.key) {
                    refresh = true;
                    continue;
                }
                m.exit = addon::kExitNoSymbols;
            }
            options.modules.push_back(target);
        }
        if (!known && FileExists(target.path)) options.modules.push_back(target);
    }
    if (refresh) PublishTaskbar();
    if (options.modules.empty()) return;
    if (!repair_.Start(std::move(options))) {
        Log(L"could not start symbol repair (%lu)", GetLastError());
        if (!args_.noDownload) RequestRepair(groups & DownloadGroups(symbols_), kDownloadRetryMs);
    }
}

void Host::EndRepair() {
    waitForRepair_ = false;
    auto result = repair_.Take();
    if (!haveExplorer_ || !ex_.runtimeIn || WaitForSingleObject(ex_.process.get(), 0) != WAIT_TIMEOUT) return;
    SymbolReport updated = symbols_;
    DWORD recovered = MergeRepair(updated, result);
    auto keys = updated.PortedKeys();
    // Keep every key on probation from this process, even when an older
    // package path has ceased to be the one we would select today.
    PortGuard guard;
    if (ReadGuard(dataDir_, guard)) {
        for (const auto& key : guard.keys)
            if (std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
    }
    if (recovered && !keys.empty() && !SetGuard(dataDir_, keys, NowTicks())) {
        Log(L"could not arm the guard for repaired offsets; keeping the old groups");
        RequestRepair(recovered, kDownloadRetryMs);
    } else {
        symbols_ = std::move(updated);
        auto& s = state_.state();
        bool changed = RefreshDisabledGroup(s, addon::kVersion, GroupImageKey(symbols_, s.disabledGroup));
        if (recovered) {
            s.symbolsSource = symbols_.Source();
            s.portedFrom = symbols_.PortedFrom();
            state_.Save();
            if (!PublishTaskbar()) RequestRepair(recovered, kEarlyRetryMs);
        } else if (changed) {
            state_.Save();
        }
    }
    DWORD pending = args_.noDownload ? 0 : DownloadGroups(symbols_);
    RequestRepair(pending, NextDownloadMs(pending, !retriedDownload_));
    retriedDownload_ = true;
    TrimMemory();
}

void Host::Rebuild() {
    rebuildAt_ = kNoLook;
    if (waitingUnload_) return;
    Taskbar t;
    FindTaskbar(t);
    switch (OnTrayChange(ex_.taskbar.pid, t.pid, ex_.runtimeIn, settlingRebuild_)) {
        case TrayChange::Settle:
            settlingRebuild_ = true;
            rebuildAt_ = GetTickCount64() + kRetryStartMs;
            break;
        case TrayChange::Rediscover:
            // The old process may outlive its tray. Never target two owners.
            if (ex_.runtimeIn && !UnloadRuntime(ex_, addon::kUnloadWaitMs, Waiter())) {
                ex_.runtimeIn = false;
                retriedStart_ = false;  // the replacement owner has its own startup budget
                waitingUnload_ = true;
                state_.SetPhase(L"waiting", L"unloadTimeout");
                break;
            }
            if (WaitForSingleObject(ex_.process.get(), 0) == WAIT_OBJECT_0) break;
            ex_ = Explorer{};
            haveExplorer_ = retriedStart_ = false;
            state_.state().loaded.reset();
            state_.SetPhase(L"waiting");
            break;
        case TrayChange::Refresh:
            // A resolution change, resume or identical TaskbarCreated
            // broadcast must not take a live taskbar apart and repaint it.
            if (SameTree(ex_.taskbar, t)) break;
            if (!t.island && ex_.taskbar.island && !settlingRebuild_) {
                settlingRebuild_ = true;
                rebuildAt_ = GetTickCount64() + kRetryStartMs;
                break;
            }
            ex_.taskbar = t;
            Log(L"taskbar rebuilt in explorer %lu; refreshing the current runtime", t.pid);
            PublishTaskbar(true);
            RequestRepair(degraded_ & ~DownloadGroups(symbols_), kRetryStartMs);
            break;
        case TrayChange::None:
            break;
    }
}

// The shell may have recreated the tray on a different thread during a
// download or an unload. Never aim a hook at the old thread in that case.
bool Host::TrayStillCurrent() {
    Taskbar current;
    if (WaitForSingleObject(ex_.process.get(), 0) == WAIT_TIMEOUT && FindTaskbar(current) &&
        SameTaskbar(ex_.taskbar, current)) {
        ex_.taskbar = current;
        return true;
    }
    Log(L"taskbar changed during startup; finding its owner again");
    haveExplorer_ = false;
    ex_ = Explorer{};
    state_.state().loaded.reset();
    state_.SetPhase(L"waiting");
    return false;
}

// A refusing runtime has to be released, but its process is still the one
// signal that says it is safe to try a different generation. Keep its handle
// in the normal Stop/Bloom wait rather than returning a terminal exit code.
int Host::AwaitExplorer(const std::wstring& reason, bool retry) {
    bool timeout = reason == L"unloadTimeout";
    if (ex_.runtimeIn && !UnloadRuntime(ex_, addon::kUnloadWaitMs, Waiter())) {
        retry = false;
        timeout = true;
    }
    // A crash during teardown is still a crash with our code in the process.
    if (WaitForSingleObject(ex_.process.get(), 0) == WAIT_OBJECT_0) return OnExplorerExit();
    ex_.mapping.Reset();
    ex_.runtimeIn = false;
    bool requiresRestart = reason == L"restart" || reason == L"leaked";
    waitingUnload_ = timeout && ex_.unloaded && !requiresRestart;
    auto& loaded = state_.state().loaded;
    if (!waitingUnload_ && !requiresRestart) {
        ex_.injectedAt = 0;
        loaded.reset();
    } else if (loaded && loaded->pid == ex_.taskbar.pid && loaded->created == ex_.created) {
        ex_.injectedAt = loaded->at;
    }
    haveExplorer_ = !retry;
    if (retry) {
        retriedStart_ = true;
        ex_ = Explorer{};
        injectNotBefore_ = GetTickCount64() + kRetryStartMs;
    }
    Log(L"%ls; waiting for %ls", reason.c_str(),
        waitingUnload_ ? L"the late unload"
        : retry        ? L"one clean retry"
                       : L"the next explorer");
    if (retry || waitingUnload_)
        state_.SetPhase(L"waiting", waitingUnload_ ? L"unloadTimeout" : reason);
    else
        state_.SetPhase(L"failed", L"restart");
    return kContinue;
}

// A peer may hold the suspension mutex past the host budget. The runtime
// signals Unloaded after its final state write and after resetting Loaded.
// A signal alone does not make a leaked image safe to reuse.
void Host::LateUnload() {
    waitingUnload_ = false;
    missingLoadAt_ = kNoLook;
    RuntimeState rs;
    DWORD pid = ex_.taskbar.pid;
    if (!state_.ReadRuntime(rs) || !CleanLateUnload(rs, pid, RuntimeLoadedIn(pid), retriedStart_)) {
        Log(L"late unload not safe to retry; waiting for a new explorer");
        state_.SetPhase(L"failed", L"restart");
        return;
    }
    Log(L"late unload completed cleanly; checking the tray again");
    retriedStart_ = true;
    ex_ = Explorer{};
    haveExplorer_ = false;
    state_.state().loaded.reset();
    state_.SetPhase(L"waiting");
    injectNotBefore_ = GetTickCount64() + kRetryStartMs;
}

int Host::Inject() {
    HostState& s = state_.state();
    // Written before anything reaches explorer, so a crash that also takes the host
    // down is still counted at the next start.
    ex_.injectedAt = NowTicks();
    s.loaded = LoadedRecord{ex_.taskbar.pid, ex_.created, ex_.injectedAt};
    if (kPill) NoteAttachment(*s.loaded, approved_, ex_.injectedAt);
    state_.SetPhase(L"injecting");
    Log(L"injecting into explorer %lu, thread %lu", ex_.taskbar.pid, ex_.taskbar.tid);

    if (!CreateConfig(ex_, MakeConfig()) || !OpenEvents(ex_, true)) {
        Log(L"could not create the shared objects (%lu)", GetLastError());
        s.loaded.reset();
        return addon::kExitError;
    }
    DWORD err = 0;
    HookResult hr = HookUntilLoaded(ex_, RuntimePath(), Waiter(), err);
    switch (hr) {
        case HookResult::Loaded:
            break;
        case HookResult::Stopped:
        case HookResult::ExplorerGone:
            return kContinue;  // the main loop handles both
        case HookResult::HookFailed:
        case HookResult::NotLoaded: {
            if (hr == HookResult::HookFailed) s.loaded.reset();
            ex_.mapping.Reset();
            std::wstring which;
            if (FindCodeIntegrityBlock(AddonDlls(), which)) {
                Log(L"code integrity blocked %ls", which.c_str());
                return addon::kExitBlocked;
            }
            if (!TrayStillCurrent()) return kContinue;
            if (hr == HookResult::HookFailed)
                Log(L"could not hook the taskbar thread (%lu)", err);
            else
                Log(L"the runtime did not report Loaded within 10 s");
            // NotLoaded has already requested Unload. A slow control thread
            // may still start; do not race it with a second handshake.
            if (hr == HookResult::NotLoaded) {
                missingLoadAt_ = GetTickCount64() + kLateLoadGraceMs;
                return AwaitExplorer(L"unloadTimeout");
            }
            return AwaitExplorer(L"error", !retriedStart_);
        }
    }
    Log(L"runtime loaded");
    return WaitRuntimeReady();
}

int Host::WaitRuntimeReady() {
    ULONGLONG start = GetTickCount64();
    DWORD pid = ex_.taskbar.pid;
    std::wstring last;
    while (GetTickCount64() - start < kRuntimeStartMs) {
        RuntimeState rs;
        // A file older than this injection is from an earlier runtime in the same
        // explorer; the seconds-only timestamps get two seconds of slack.
        if (state_.ReadRuntime(rs) && rs.pid == pid && rs.at + 2 * kTicksPerSecond >= ex_.injectedAt) {
            if (rs.state != last)
                Log(L"runtime state: %ls%ls%ls", rs.state.c_str(), rs.reason.empty() ? L"" : L" ", rs.reason.c_str());
            last = rs.state;
            if (rs.version != addon::kVersion) return AwaitExplorer(L"restart");
            if (rs.state == L"running" || rs.state == L"off" || rs.state == L"reloading") {
                ex_.mapping.Reset();
                ShowDegraded(rs);
                // Symbols, injection and the start are behind the host: from here it waits.
                TrimMemory();
                return kContinue;
            }
            Recovery action = RuntimeRecovery(rs, retriedStart_);
            if (action == Recovery::TryOnce || (action == Recovery::NextProcess && rs.reason != L"symbols"))
                return AwaitExplorer(rs.state == L"refused" || rs.reason == L"leaked" ? L"restart" : L"error",
                                     action == Recovery::TryOnce);
            // The host ends from here on: marked leaving before the unload pumps messages,
            // so a --serve forwarded meanwhile is refused and not lost with this host.
            if (rs.state == L"initFailed") {
                Leave();
                UnloadRuntime(ex_, MsUntil(leaveBy_), Waiter());
                if (!ex_.runtimeIn) state_.state().loaded.reset();
                if (rs.reason == L"symbols" && !symbols_.PortedKeys().empty()) return PortedSymbolsFailed();
                return rs.reason == L"symbols" ? addon::kExitNoSymbols : addon::kExitError;
            }
            if (rs.state == L"refused") {
                // A refusing runtime keeps Loaded and its reason until it is asked to go.
                Leave();
                UnloadRuntime(ex_, MsUntil(leaveBy_), Waiter());
                if (!ex_.runtimeIn) state_.state().loaded.reset();
                if (rs.reason == L"windhawk") return addon::kExitWindhawk;
                return addon::kExitError;
            }
        }
        int r = Wait({ex_.process.get()}, 250, true);
        if (r == 0 || r == kWaitStop) return kContinue;  // the main loop handles both
    }
    Log(L"the runtime did not leave starting within %lu s", kRuntimeStartMs / 1000);
    return AwaitExplorer(L"error", !retriedStart_);
}

}  // namespace host::serving
