// SPDX-License-Identifier: GPL-3.0-only
#include "serve_session.h"

namespace host::serving {

// Lets a progress callback act at most every ms milliseconds.
struct Throttle {
    ULONGLONG last = 0;
    bool Due(ULONGLONG ms) {
        ULONGLONG now = GetTickCount64();
        if (last && now - last < ms) return false;
        last = now;
        return true;
    }
};

// A host that died with explorer leaves "loaded" behind; count that crash now.
bool Host::CountLeftoverLoaded() {
    HostState& s = state_.state();
    if (!s.loaded) return false;
    LoadedRecord l = *s.loaded;
    if (ProcessAlive(l.pid, l.created)) return false;  // still there: the attach path decides
    AppCrash c;
    bool quarantined = false;
    if (FindAppCrashEvent(l.pid, l.created, l.at, NowTicks(), c)) {
        DWORD group = CrashGroup(l, c);
        quarantined = QuarantineOnCrash();
        Log(L"explorer %lu crashed after the last injection (found in the event log)", l.pid);
        s = AttachmentCrash(s, l, c.time, NowTicks(), FaultInAddon(c), group);
    } else if (s.phase == L"running") {
        // The last recorded live write is evidence; time powered off is not.
        HealthyRun(s, l, s.at);
    }
    s.loaded.reset();
    state_.Save();
    return quarantined;
}

// Ported offsets are on probation until the real PDB replaces them: one explorer
// crash while they are in, however long after injecting, takes them out.
bool Host::QuarantineOnCrash() {
    PortGuard g;
    if (!ReadGuard(dataDir_, g)) return false;
    std::vector<std::wstring> keys =
        QuarantineGuarded(dataDir_, L"explorer crashed while ported offsets were in use", NowTicks());
    for (auto& k : keys) Log(L"explorer crashed with ported offsets in; quarantined %ls", k.c_str());
    return !keys.empty();
}

// The runtime would not start on ported offsets: a required name came out empty (one
// optional in another hook table, or one the old build lacked). Unlike real offsets
// that is no final noSymbols: the ported offsets go, the build waits a day before it
// is ported again, and Bloom retries until the real PDB is out. But when a module with
// its real PDB lost a required name since an older build, the mod needs an update:
// that stays noSymbols, and the ported offsets stay.
int Host::PortedSymbolsFailed() {
    auto failed = kPill ? FailedCoreKeys(symbols_) : symbols_.PortedKeys();
    if (failed.empty()) return addon::kExitNoSymbols;
    std::vector<std::wstring> keys;
    for (auto& m : symbols_.modules)
        if (m.exit == addon::kExitOk) keys.push_back(m.key);
    for (auto& m : symbols_.modules) {
        if (m.exit != addon::kExitOk || m.ported || (kPill && taskbar_recovery::Group(Lower(m.module)))) continue;
        std::wstring lost = LostRequiredName(dataDir_, exeDir_, m.key, keys);
        if (lost.empty()) continue;
        Log(L"%ls no longer has the required %ls (its real PDB says so); not the ported offsets' fault",
            m.module.c_str(), lost.c_str());
        return addon::kExitNoSymbols;
    }
    for (auto& k : RetractPorted(dataDir_, failed, L"the runtime found required symbols missing in the ported offsets",
                                 NowTicks()))
        Log(L"the runtime found required symbols missing in the ported offsets %ls; dropped them", k.c_str());
    HostState& hs = state_.state();
    hs.symbolsSource.clear();
    hs.portedFrom.clear();
    return Finish(addon::kExitDownload, L"pdbMissing");
}

void Host::ShowDegraded(const RuntimeState& rs) {
    if (kPill && rs.state == L"running") {
        DWORD groups = 0;
        for (const auto& name : rs.degraded) groups |= taskbar_recovery::Group(name);
        // A later load may be the first time the package path is known.
        // Only an edge, not every subsequent log write, requests another try.
        RequestRepair(groups & ~degraded_ & ~DownloadGroups(symbols_), kRetryStartMs);
        degraded_ = groups;
    }
    HostState& s = state_.state();
    std::wstring want = s.disabledGroup ? L"crashDisabled" : rs.degraded.empty() ? L"" : L"degraded";
    if (s.phase == L"running" && s.reason == want) return;
    if (s.disabledGroup) {
        Log(L"running without group %lu after repeated crashes", s.disabledGroup);
    } else if (!rs.degraded.empty()) {
        std::wstring list;
        for (auto& d : rs.degraded) list += (list.empty() ? L"" : L", ") + d;
        Log(L"running without %ls: required symbols missing there", list.c_str());
    }
    state_.SetPhase(L"running", want);
}

int Host::Symbols(const std::vector<std::wstring>& explorerModules, bool forDryRun) {
    SymbolOptions o;
    o.dataDir = dataDir_;
    o.symbolList = JoinPath(exeDir_, addon::kSymbolList);
    o.modules = AddonModules(explorerModules);
    o.noDownload = args_.noDownload;
    o.noWindhawkCache = args_.noWindhawkCache;
    Throttle t;
    bool phaseSet = false;
    symbols_ = SymbolReport{};
    o.progress = [&](uint64_t done, uint64_t total) {
        if (!forDryRun) {
            HostState& s = state_.state();
            s.done = done;
            s.total = total;
            // At most four writes a second; Bloom only draws a bar from it.
            if (!phaseSet || t.Due(250) || done == total) {
                phaseSet = true;
                s.phase = L"symbols";
                state_.Save();
            }
        } else if (t.Due(1000)) {
            Print(Format(L"  downloading: %llu / %llu bytes", done, total));
        }
        return o.idle();
    };
    // Downloads call progress between reads; porting runs on a worker and calls this.
    o.idle = [&] {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        ProcessCommands();
        return forDryRun || !StopPending();
    };
    return PrepareStartupSymbols(o, symbols_);
}

DWORD Host::CrashGroup(const LoadedRecord& l, const AppCrash& c) const {
    auto module = Lower(c.module);
    if (!l.embedded || module != L"taskbar.view.dll" || c.offset > MAXDWORD) return FaultGroup(l, module, 0);
    // Event 1000 gives an instruction, not a function start. Use the exact
    // same image's unwind ranges, never the nearest lower name. Read the
    // table before quarantining it. A changed package cannot supply proof.
    DWORD owner = 0;
    for (const auto& target : AddonModules({})) {
        if (!EqualsNoCase(target.name, module)) continue;
        CodeView cv;
        if (!ReadCodeView(target.path, cv) || ModuleKey(module, cv) != l.viewKey) break;
        auto dir = JoinPath(dataDir_, addon::kOffsetsDir);
        std::string bytes;
        OffsetsFile table;
        if (!ReadFileBytes(JoinPath(dir, l.viewKey + L".txt"), bytes) || !ParseOffsets(bytes, table) ||
            !OffsetsMatch(table, module, cv, {}))
            break;
        DWORD start = (DWORD)c.offset;
        port::PeImage image;
        std::wstring error;
        if (image.Load(target.path, error)) {
            for (const auto& f : image.pdata)
                if (f.begin <= c.offset && c.offset < f.end && !f.chained) {
                    start = f.begin;
                    break;
                }
        }
        owner = FunctionOwner(table, start);
        break;
    }
    return FaultGroup(l, module, owner);
}

// Use the time of death, not the end of a potentially slow event-log lookup.
uint64_t ExitTicks(HANDLE process) {
    FILETIME created, exited, kernel, user;
    return GetProcessTimes(process, &created, &exited, &kernel, &user) ? ToTicks(exited) : NowTicks();
}

int Host::OnExplorerExit() {
    DWORD code = 0;
    GetExitCodeProcess(ex_.process.get(), &code);
    uint64_t diedAt = ExitTicks(ex_.process.get());
    HostState& s = state_.state();
    bool ours = ex_.injectedAt != 0;
    // The event names the faulting module, so it is read for crash exit codes too.
    AppCrash c;
    bool found = ours && FindAppCrashEvent(ex_.taskbar.pid, ex_.created, ex_.injectedAt, NowTicks(), c);
    auto loaded = s.loaded.value_or(LoadedRecord{ex_.taskbar.pid, ex_.created, ex_.injectedAt});
    bool crash = IsCrashExitCode(code) || found ||
                 (ours && code == ERROR_RESTART_APPLICATION && CrashCounts(loaded.Attachment(), diedAt));
    Log(L"explorer %lu exited with 0x%08lX%ls", ex_.taskbar.pid, code, crash ? L" (crash)" : L"");
    s.loaded.reset();
    pendingCrash_ = {};
    bool direct = found && FaultInAddon(c);
    bool counts = ours && crash && CrashCounts(loaded.Attachment(), diedAt, direct);
    DWORD group = counts ? CrashGroup(loaded, c) : 0;
    bool quarantined = ours && crash && QuarantineOnCrash();
    if (ours && !found) pendingCrash_ = {loaded, s, diedAt};
    if (counts)
        s = AttachmentCrash(s, loaded, diedAt, NowTicks(), direct, group);
    else if (ours && s.phase == L"running")
        HealthyRun(s, loaded, diedAt);
    ex_ = Explorer{};
    haveExplorer_ = false;
    waitingUnload_ = false;
    missingLoadAt_ = kNoLook;
    retriedStart_ = false;
    retriedDownload_ = false;
    delayNext_ = false;
    injectNotBefore_ = 0;
    if (counts) {
        if (s.safeMode && found) {
            Log(L"repeated attachment crashes; safe mode on");
            return Finish(addon::kExitCrashes);
        }
        delayNext_ = true;
    }
    if (quarantined && !kPill) return Finish(addon::kExitDownload, L"portCrashed");
    state_.SetPhase(L"waiting");
    return kContinue;
}

// Application Error events can land a little after the process is gone, so an exit
// without one is looked up once more before the next injection.
int Host::RecheckPendingCrash() {
    Pending p = pendingCrash_;
    pendingCrash_ = {};
    const auto& l = p.loaded;
    if (!l.pid) return kContinue;
    AppCrash c;
    auto& s = state_.state();
    if (!FindAppCrashEvent(l.pid, l.created, l.at, NowTicks(), c))
        return s.safeMode ? Finish(addon::kExitCrashes) : kContinue;
    Log(L"explorer %lu did crash (event log)", l.pid);
    DWORD group = CrashGroup(l, c);
    bool quarantined = QuarantineOnCrash();
    bool direct = FaultInAddon(c);
    // Quarantine suspect offsets even after a reset, but never replay
    // an older death over the user's new breaker state.
    if (!p.resetSinceExit && CrashCounts(l.Attachment(), p.diedAt, direct)) {
        // Replay this death from its pre-exit snapshot: a delayed module
        // name may narrow a provisional latch but is not a second exit.
        p.before.panelTrips = s.panelTrips;
        s = AttachmentCrash(std::move(p.before), l, p.diedAt, NowTicks(), direct, group);
        if (s.safeMode) {
            Log(L"repeated attachment crashes; safe mode on");
            return Finish(addon::kExitCrashes);
        }
        state_.Save();
        delayNext_ = true;
    }
    return quarantined && !kPill ? Finish(addon::kExitDownload, L"portCrashed") : kContinue;
}

// Logs where a crash event puts the fault and says whether that is in the add-on's own
// DLLs, which makes the crash count however long after injecting it came.
bool Host::FaultInAddon(const AppCrash& c) const {
    bool in = IsAddonModule(c.module, AddonDlls());
    Log(L"fault in %ls at offset 0x%llX, exception 0x%08lX%ls", c.module.empty() ? L"(unknown)" : c.module.c_str(),
        c.offset, (DWORD)c.code, in ? L" (the add-on's own)" : L"");
    return in;
}

}  // namespace host::serving
