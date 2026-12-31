// SPDX-License-Identifier: GPL-3.0-only
#include "serve_session.h"

namespace host::serving {

bool Host::SyncIsland() {
    if (!kPill || mode_ != TaskbarMode::Windows || !haveExplorer_ || !ex_.runtimeIn || waitingUnload_ ||
        state_.state().phase != L"running" || leaving_ || StopPending())
        return true;
    return island_.Sync(dataDir_, choosesMode_, ex_.taskbar.tray);
}

// What the host watches while a runtime is in: the runtime's state (a module the mod
// hooks later, once explorer loads it, can come up short too) and whether Windhawk can
// now load the same mod (it was switched on there, windhawk.exe started after the load,
// or its service was set to start by itself). Then the runtime comes out before both
// hook the same code.
int Host::Look() {
    // Both waits stand before anything is read, so a change that comes meanwhile ends
    // the next wait.
    if (!dataWatch_) dataWatch_.Open(dataDir_);
    bool watched = windhawkWatch_.Arm() && dataWatch_;
    RuntimeState rs;
    auto& s = state_.state();
    if ((s.phase == L"running" || s.phase == L"waiting" || s.phase == L"failed") && state_.ReadRuntime(rs) &&
        rs.pid == ex_.taskbar.pid && rs.version == addon::kVersion && rs.at + 2 * kTicksPerSecond >= ex_.injectedAt) {
        bool provisionalCore = kPill && rs.reason == L"symbols" && !FailedCoreKeys(symbols_).empty();
        auto action = ReloadRecovery(rs, retriedStart_, provisionalCore);
        if (action == Recovery::Stop)
            return Shutdown(rs.reason == L"windhawk" ? addon::kExitWindhawk : addon::kExitError);
        if (action == Recovery::NewSymbols) {
            Leave();
            if (!UnloadRuntime(ex_, MsUntil(leaveBy_), Waiter())) return Finish(addon::kExitError, L"unloadTimeout");
            s.loaded.reset();
            return PortedSymbolsFailed();
        }
        if (action == Recovery::NextSettings) {
            std::wstring reason = rs.reason == L"symbols" ? L"noSymbols" : L"error";
            if (s.phase != L"failed" || s.reason != reason) state_.SetPhase(L"failed", reason);
        } else if (action != Recovery::Keep) {
            return AwaitExplorer(rs.reason.empty() ? L"error" : rs.reason, action == Recovery::TryOnce);
        } else if (rs.state == L"running" || rs.state == L"off") {
            ShowDegraded(rs);
        }
    }
    WindhawkConflict wh = CheckWindhawkRegistry();
    if (wh.any()) {
        Log(L"Windhawk: %ls; unloading", wh.detail.c_str());
        return Shutdown(addon::kExitWindhawk);
    }
    lookAt_ = wh.modOn || !watched ? GetTickCount64() + kWindhawkPollMs : kNoLook;
    // Re-read after arming the watch, including on the first look: a save can
    // coincide with startup. A locked settings file gets another chance even
    // if unlocking it produces no new notification.
    if (!SyncIsland()) lookAt_ = std::min(lookAt_, GetTickCount64() + kWindhawkPollMs);
    return kContinue;
}

int Host::Run() {
    int r = kContinue;
    state_.Init(dataDir_, false);
    state_.Load();
    HostState& s = state_.state();
    s.reason.clear();
    s.symbolsSource.clear();
    s.portedFrom.clear();
    if (args_.resetSafeMode) {
        ResetBreakers(s);
        Log(L"safe mode and crash list cleared");
    }
    bool portCrashed = CountLeftoverLoaded();
    panelOff_ = s.panelTrips >= 2;
    if (s.safeMode) {
        Log(L"safe mode is on; not injecting");
        return Finish(addon::kExitCrashes);
    }
    // The widget needs no symbols, so ported ones that were set aside do not hold it up.
    if (portCrashed && !kPill && !args_.widget) return Finish(addon::kExitDownload, L"portCrashed");
    state_.SetPhase(L"starting");

    mode_ = ReadTaskbarMode(choosesMode_, dataDir_);
    for (int i = 1; mode_ == TaskbarMode::Unknown && i < kModeTries; i++) {
        if (Wait({}, kModeRetryMs, true) == kWaitStop) return Shutdown();
        mode_ = ReadTaskbarMode(choosesMode_, dataDir_);
    }
    if (mode_ == TaskbarMode::Unknown) {
        Log(L"%ls does not say which taskbar to show; Windows' own stays", addon::kValuesFile);
        return Finish(addon::kExitError);
    }
    std::wstring why;
    if (!OpenBloom(args_.bloomPid, args_.bloomExe, bloom_, why)) {
        Log(L"%ls", why.c_str());
        return Finish(addon::kExitError);
    }
    // One of the add-on's own programs that still runs would do its work twice, whichever way
    // it runs now. The host that started it is gone, or this one would not hold the mutex.
    if (HasWidget(exeDir_) && !CloseLeftWidgets(dataDir_, exeDir_, GetTickCount64() + kOldWidgetMs, Waiter()))
        return StopPending() ? Shutdown() : Finish(addon::kExitError);
    if (args_.widget) {
        state_.SetPhase(L"waiting");
        return Widget();
    }
    if (mode_ != TaskbarMode::Windows) {
        state_.SetPhase(L"waiting");
        return mode_ == TaskbarMode::Own ? Own() : Native();
    }
    if (!FileExists(RuntimePath()) || (!args_.mod.empty() && !FileExists(ModPath()))) {
        Log(L"%ls or the mod DLL is missing next to the host", addon::kRuntimeDll);
        return Finish(addon::kExitError);
    }
    WindhawkConflict wh = CheckWindhawkRegistry();
    if (wh.any()) {
        Log(L"Windhawk: %ls", wh.detail.c_str());
        return Finish(addon::kExitWindhawk);
    }
    state_.SetPhase(L"waiting");

    while (true) {
        ProcessCommands();
        if (StopPending()) return Shutdown();
        ULONGLONG now = GetTickCount64();
        if (BloomStaysAway()) {
            Log(L"Bloom did not come back; stopping");
            return Shutdown();
        }
        Taskbar t;
        bool settling = false;
        if (now >= missingLoadAt_) {
            missingLoadAt_ = kNoLook;
            auto action = MissingLoad(WaitForSingleObject(ex_.loaded.get(), 0),
                                      WaitForSingleObject(ex_.unloaded.get(), 0), retriedStart_);
            if (action != LateStart::Wait && WaitForSingleObject(ex_.process.get(), 0) == WAIT_TIMEOUT) {
                Log(L"the removed taskbar hook never signalled Loaded or Unloaded");
                waitingUnload_ = haveExplorer_ = false;
                ex_ = Explorer{};
                s.loaded.reset();
                if (action == LateStart::Fail) return Finish(addon::kExitError);
                retriedStart_ = true;
                injectNotBefore_ = now + kRetryStartMs;
                state_.SetPhase(L"waiting");
            }
        }
        if (std::exchange(taskbarCreated_, false) && haveExplorer_ && kPill) {
            settlingRebuild_ = false;
            rebuildAt_ = now + kRebuildSettleMs;
        }
        if (!haveExplorer_) rebuildAt_ = kNoLook;
        if (now >= rebuildAt_) Rebuild();
        if (!haveExplorer_ || !ex_.runtimeIn) resumeGroupAt_ = kNoLook;
        if (now >= resumeGroupAt_) {
            PublishTaskbar();
            RequestRepair(degraded_ | DownloadGroups(symbols_), kRetryStartMs);
        }
        if (!haveExplorer_ && !waitForRepair_ && FindTaskbar(t)) {
            if (delayNext_ && !injectNotBefore_) {
                injectNotBefore_ = now + kAfterCrashDelayMs;
                Log(L"new taskbar after a crash; waiting %lu ms", kAfterCrashDelayMs);
            }
            settling = now >= injectNotBefore_ && !TaskbarReady(t);
            if (now >= injectNotBefore_ && !settling) {
                r = RecheckPendingCrash();
                if (r != kContinue) return r;
                uint64_t at = NowTicks();
                if (DWORD pause = CrashPauseMs(s, at); pause && !IsolatedGroup(s, at)) {
                    Log(L"repeated crashes without two add-on faults; waiting %lu ms", pause);
                    injectNotBefore_ = now + pause;
                    state_.SetPhase(L"waiting", L"crashes");
                } else if (!delayNext_ || injectNotBefore_) {
                    delayNext_ = false;
                    injectNotBefore_ = 0;
                    if (s.phase == L"failed") state_.SetPhase(L"waiting");
                    r = StartExplorer(t);
                    if (r != kContinue) {
                        Leave();
                        // Leave nothing behind when giving up with a runtime inside, within
                        // what is left of the budget an earlier unload on this way out began.
                        if (haveExplorer_ && ex_.runtimeIn) UnloadRuntime(ex_, MsUntil(leaveBy_), Waiter());
                        if (!ex_.runtimeIn) state_.state().loaded.reset();
                        StopPanel(MsUntil(leaveBy_));  // Finish does it too, but is skipped below
                        return state_.state().phase == L"failed" ? r : Finish(r);
                    }
                    // ShellHost can take seconds to start. Don't delay the initial island until then.
                    SyncIsland();
                    // On to the wait: it watches the new explorer, or polls again in a
                    // second when explorer could not be opened. With a runtime in, the
                    // first Look comes at once, and ShellHost, which a new shell starts
                    // again, is looked for from the short wait.
                    lookAt_ = 0;
                    panelMisses_ = 0;
                }
            }
        }

        if (haveExplorer_ && ex_.runtimeIn && !repair_.Thread() && GetTickCount64() >= repairAt_) BeginRepair();
        if (PanelWanted() && GetTickCount64() >= PanelDue()) {
            panelTriedAt_ = GetTickCount64();
            StartPanel();
            // Not in (ShellHost is not there, or went away meanwhile): each try in a row
            // waits longer. In: a ShellHost that ends later is looked for from the short
            // wait again.
            panelMisses_ = havePanel_ ? 0 : std::min<size_t>(panelMisses_ + 1, ARRAYSIZE(kPanelRetryMs));
        }

        std::vector<HANDLE> hs;
        int bloomIdx = -1, explorerIdx = -1, panelIdx = -1, dataIdx = -1, windhawkIdx = -1;
        if (bloom_ && !graceStart_) {
            bloomIdx = (int)hs.size();
            hs.push_back(bloom_.get());
        }
        if (haveExplorer_) {
            explorerIdx = (int)hs.size();
            hs.push_back(ex_.process.get());
        }
        if (havePanel_) {
            panelIdx = (int)hs.size();
            hs.push_back(panel_.process.get());
        }
        int lateUnloadIdx = -1, repairIdx = -1, islandIdx = -1;
        if (HANDLE recovery = island_.RecoveryWait()) {
            islandIdx = (int)hs.size();
            hs.push_back(recovery);
        }
        if (waitingUnload_) {
            lateUnloadIdx = (int)hs.size();
            hs.push_back(ex_.unloaded.get());
        }
        if (repair_.Thread()) {
            repairIdx = (int)hs.size();
            hs.push_back(repair_.Thread());
        }
        DWORD timeout = haveExplorer_ || waitForRepair_ ? INFINITE : kTaskbarPollMs;
        if (haveExplorer_ && ex_.runtimeIn) {
            // No tick of its own: the wait ends on a change in the data folder or in
            // Windhawk's registry, at the time Look set for itself (if any), or when
            // ShellHost is due to be looked for.
            if (lookAt_ != kNoLook) timeout = MsUntil(lookAt_);
            if (!repair_.Thread() && repairAt_ != kNoLook) timeout = std::min<DWORD>(timeout, MsUntil(repairAt_));
            if (PanelWanted()) timeout = std::min<DWORD>(timeout, MsUntil(PanelDue()));
            if (DWORD quiet = MsUntil(watchQuietUntil_)) {
                timeout = std::min<DWORD>(timeout, quiet);
            } else {
                if (dataWatch_) {
                    dataIdx = (int)hs.size();
                    hs.push_back(dataWatch_.get());
                }
                if (windhawkWatch_.armed()) {
                    windhawkIdx = (int)hs.size();
                    hs.push_back(windhawkWatch_.event());
                }
            }
        }
        if (graceStart_)
            timeout = std::min<DWORD>(timeout,
                                      (DWORD)(kBloomGraceMs - std::min<ULONGLONG>(now - graceStart_, kBloomGraceMs)));
        if (!haveExplorer_ && injectNotBefore_ > now)
            timeout = std::min<DWORD>(graceStart_ ? timeout : INFINITE, MsUntil(injectNotBefore_));
        if (settling) timeout = std::min<DWORD>(timeout, kTaskbarReadyPollMs);
        if (rebuildAt_ != kNoLook) timeout = std::min<DWORD>(timeout, MsUntil(rebuildAt_));
        if (missingLoadAt_ != kNoLook) timeout = std::min<DWORD>(timeout, MsUntil(missingLoadAt_));
        if (resumeGroupAt_ != kNoLook) timeout = std::min<DWORD>(timeout, MsUntil(resumeGroupAt_));
        uint64_t panelAt = havePanel_ && panel_.runtimeIn ? panel_.injectedAt : 0;
        DWORD health = HealthWaitMs(s, haveExplorer_ && ex_.runtimeIn, panelAt, NowTicks());
        timeout = std::min(timeout, health);
        wakeOnTaskbar_ = !haveExplorer_ || kPill;
        r = wakeOnTaskbar_ && taskbarCreated_ ? kWaitTimeout : Wait(hs, timeout, true);
        wakeOnTaskbar_ = false;
        if (r == kWaitTimeout && health != INFINITE && timeout == health) {
            auto at = NowTicks();
            auto trips = s.trips, panelTrips = s.panelTrips;
            if (haveExplorer_ && ex_.runtimeIn && s.phase == L"running" && s.loaded &&
                WaitForSingleObject(ex_.process.get(), 0) == WAIT_TIMEOUT)
                HealthyRun(s, *s.loaded, at);
            if (panelAt && WaitForSingleObject(panel_.process.get(), 0) == WAIT_TIMEOUT)
                PanelExit(s, panelAt, at, false, false);
            if (trips != s.trips || panelTrips != s.panelTrips) state_.Save();
        }
        if (r >= 0 && r == bloomIdx) {
            OnBloomExit();
        } else if (r >= 0 && r == explorerIdx) {
            r = OnExplorerExit();
            if (r != kContinue) return r;
        } else if (r >= 0 && r == panelIdx) {
            OnPanelExit();
        } else if (r >= 0 && r == repairIdx) {
            EndRepair();
        } else if (r >= 0 && r == lateUnloadIdx) {
            LateUnload();
        } else if (r >= 0 && r == islandIdx) {
            island_.RecoverySignalled();
            lookAt_ = 0;
        }
        bool changed = r >= 0 && (r == dataIdx || r == windhawkIdx);
        if (changed) {
            // The folder's next change is asked for before the look reads anything (Look
            // does the same for the registry), so one made during it ends a later wait.
            if (r == dataIdx) dataWatch_.Next();
            watchQuietUntil_ = GetTickCount64() + kWatchQuietMs;
        }
        if (haveExplorer_ && ex_.runtimeIn && (changed || (lookAt_ != kNoLook && GetTickCount64() >= lookAt_))) {
            r = Look();
            if (r != kContinue) return r;
        }
    }
}

int Host::DryRun() {
    Print(Format(L"dry run: " ADDON_NAME L"Host %ls, protocol %lu", addon::kVersion, addon::kProtocol));
    Print(L"host running: " +
          std::wstring(HostRunning() ? L"yes (a real start would hand it the command line)" : L"no"));
    state_.Init(dataDir_, true);
    state_.Load();
    HostState& s = state_.state();
    Print(Format(L"host-state: safeMode=%ls crashes=%zu loaded=%ls%ls", s.safeMode ? L"true" : L"false",
                 s.crashes.size(), s.loaded ? Format(L"pid %lu", s.loaded->pid).c_str() : L"null",
                 args_.resetSafeMode ? L" (--reset-safe-mode would clear safeMode and crashes)" : L""));
    if (s.loaded && !ProcessAlive(s.loaded->pid, s.loaded->created)) {
        AppCrash c;
        bool crash = FindAppCrashEvent(s.loaded->pid, s.loaded->created, s.loaded->at, NowTicks(), c);
        bool in = crash && IsAddonModule(c.module, AddonDlls());
        Print(Format(L"  leftover loaded: explorer gone, crash event %ls",
                     crash ? Format(L"found (fault in %ls at offset 0x%llX%ls), %ls",
                                    c.module.empty() ? L"(unknown)" : c.module.c_str(), c.offset,
                                    in ? L", the add-on's own" : L"",
                                    CrashCounts(s.loaded->Attachment(), c.time, in) ? L"counts" : L"does not count")
                                 .c_str()
                           : L"not found"));
    }

    Handle bloom;
    std::wstring why;
    Print(OpenBloom(args_.bloomPid, args_.bloomExe, bloom, why) ? Format(L"Bloom %lu: ok (Bloom.exe)", args_.bloomPid)
                                                                : L"Bloom check failed: " + why);
    if (args_.widget) {
        Print(L"no symbols and nothing in explorer: the add-on runs as a program of its own");
        Print(s.safeMode && !args_.resetSafeMode ? std::wstring(L"would do: exit 10 (safe mode is on)")
              : !HasWidget(exeDir_)           ? Format(L"would do: exit 1 (%ls is not beside the host)", kWidgetProgram)
              : CheckWindhawkRegistry().any() ? std::wstring(L"would do: exit 12")
                                              : Format(L"would do: start %ls", kWidgetProgram));
        return addon::kExitOk;
    }
    const TaskbarMode mode = ReadTaskbarMode(choosesMode_, dataDir_);
    if (mode != TaskbarMode::Windows) {
        Print(L"no symbols and nothing in explorer: the settings do not ask for the injected taskbar");
        Print(s.safeMode && !args_.resetSafeMode ? L"would do: exit 10 (safe mode is on)"
              : mode == TaskbarMode::Unknown     ? L"would do: exit 1 (values.json cannot be used)"
              : mode == TaskbarMode::Native      ? L"would do: leave Windows' own taskbar as it is"
              : !HasStandIn()                    ? L"would do: exit 1 (its own taskbar is not beside the host)"
              : CheckWindhawkRegistry().any()    ? L"would do: exit 12"
                                                 : L"would do: show its own taskbar");
        return addon::kExitOk;
    }
    Print(Format(L"files: %ls %ls, mod %ls %ls, %ls %ls", addon::kRuntimeDll,
                 FileExists(RuntimePath()) ? L"present" : L"MISSING", args_.mod.empty() ? L"(none)" : args_.mod.c_str(),
                 args_.mod.empty() ? L"" : (FileExists(ModPath()) ? L"present" : L"MISSING"), addon::kSymbolList,
                 FileExists(JoinPath(exeDir_, addon::kSymbolList)) ? L"present" : L"MISSING"));

    WindhawkConflict wh = CheckWindhawkRegistry();
    Taskbar t;
    if (!FindTaskbar(t)) {
        Print(L"Windhawk: " + wh.detail);
        Print(L"taskbar: Shell_TrayWnd not found; a real start would wait for TaskbarCreated");
        return addon::kExitOk;
    }
    Print(Format(L"taskbar: Shell_TrayWnd %p, explorer pid %lu, thread %lu", (void*)t.tray, t.pid, t.tid));
    uint64_t ageMs = ProcessAgeMs(t.pid);
    bool island = TaskbarHasIsland(t.tray);
    Print(Format(L"taskbar ready: %ls (XAML island %ls, explorer %llu s old)",
                 ExplorerReady(island, ageMs) ? L"yes" : L"no, a real start would wait", island ? L"yes" : L"no",
                 ageMs / 1000));
    std::vector<std::wstring> mods = ProcessModules(t.pid);
    CheckWindhawkModules(mods, wh);
    Print(Format(L"explorer modules: %zu", mods.size()));
    Print(Format(L"Windhawk: %ls -> %ls", wh.detail.c_str(),
                 wh.any() ? L"CONFLICT, a real start exits 12" : L"no conflict"));
    for (auto& m : AddonModules(mods)) Print(L"module " + m.name + L": " + m.path);
    Taskbar shellHost;
    if (!addon::kInShellHost)
        Print(L"ShellHost: not in ADDON_TARGETS; a real start leaves it alone");
    else
        Print(FindShellHost(shellHost)
                  ? Format(L"ShellHost: pid %lu, window %p, thread %lu, Loaded event %ls; a real start puts the "
                           L"runtime in it too once explorer's runs",
                           shellHost.pid, (void*)shellHost.tray, shellHost.tid,
                           RuntimeLoadedIn(shellHost.pid) ? L"set" : L"not set")
                  : std::wstring(L"ShellHost: not running; a real start looks for it again after 5, 10 and "
                                 L"20 s, then every 60 s"));

    ULONGLONG t0 = GetTickCount64();
    int r = Symbols(mods, true);
    Print(Format(L"symbols: exit %d in %llu ms%ls%ls", r, GetTickCount64() - t0, symbols_.reason.empty() ? L"" : L", ",
                 symbols_.reason.c_str()));
    for (auto& m : symbols_.modules)
        if (m.ported) Print(L"  " + m.module + L": ported from " + m.portedFrom + L"; a real start arms the guard");

    bool loaded = RuntimeLoadedIn(t.pid);
    RuntimeState rs;
    bool known = state_.ReadRuntime(rs);
    Print(Format(L"existing runtime: Loaded event %ls; runtime-state.json %ls", loaded ? L"set" : L"not set",
                 known ? Format(L"pid %lu version %ls state %ls", rs.pid, rs.version.c_str(), rs.state.c_str()).c_str()
                       : L"absent"));

    if (s.safeMode && !args_.resetSafeMode) {
        Print(L"would do: exit 10 (safe mode is on)");
    } else if (wh.any()) {
        Print(L"would do: exit 12 without injecting");
    } else if (!args_.resetSafeMode && CrashPauseMs(s, NowTicks()) && !IsolatedGroup(s, NowTicks())) {
        Print(L"would do: wait out the crash window before injecting");
    } else if (r != addon::kExitOk && !(kPill && CanStartPartial(symbols_))) {
        int code = kPill ? CoreResult(symbols_, r) : r;
        if (kPill && EarlyCoreRetry(code, false, args_.noDownload))
            Print(L"would do: retry the core PDB once before handing a download failure back to Bloom");
        else
            Print(Format(L"would do: exit %d (symbols)", code));
    } else if (loaded && known && rs.pid == t.pid && RuntimeRecovery(rs, false) == Recovery::NextProcess &&
               rs.reason != L"symbols") {
        Print(L"would do: release the refused runtime and wait for a new explorer");
    } else if (loaded && known && rs.pid == t.pid && rs.version == addon::kVersion) {
        Print(L"would do: take over the running runtime");
    } else {
        Print(
            Format(L"would do: %lswrite loaded, create %ls and the Loaded/Unload/Unloaded events, hook thread %lu "
                   L"with %ls, post WM_NULL until Loaded",
                   loaded ? L"unload the old runtime, " : L"", ObjectName(addon::kConfigMapping, t.pid).c_str(), t.tid,
                   addon::kRuntimeDll));
    }
    return addon::kExitOk;
}

}  // namespace host::serving
