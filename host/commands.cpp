// SPDX-License-Identifier: GPL-3.0-only
//
// The short commands: --stop, --safe-mode and --resolve-symbols.

#include "addon_protocol.h"
#include "commands.h"
#include "recovery.h"
#include "standin.h"
#include "state.h"
#include "symbols.h"
#include "taskbar.h"
#include "util.h"
#include "widget.h"

namespace host {

namespace {

// The host needs up to 10 s to unload, so allow a little more.
constexpr DWORD kHostExitWaitMs = 15000;

bool StopRunningHost(const wchar_t* command) {
    if (!ForwardToHost(command)) Log(L"the host window did not answer; setting the Stop event");
    // The event works even when the window message did not get through.
    Handle stop(OpenEventW(EVENT_MODIFY_STATE, FALSE, addon::kHostStopEvent));
    if (stop) SetEvent(stop.get());
    const bool stopped = WaitForHostExit(kHostExitWaitMs);
    Log(stopped ? L"the host has stopped" : L"the host is still running");
    return stopped && (!kPill || RecoverTaskbar());
}

std::wstring DataDirOf(const Args& a) {
    return DataDirFor(a.bloomLocal.empty() ? DefaultBloomLocal() : a.bloomLocal);
}

// A program of the add-on's own whose host died; it is leaving, and this makes sure of it.
bool StopLeftWidgets(const Args& a) {
    return CloseLeftWidgets(DataDirOf(a), ExeDir(), GetTickCount64() + kOldWidgetMs,
                            [](const std::vector<HANDLE>& handles, DWORD ms, bool) {
                                const DWORD count = (DWORD)handles.size();
                                const DWORD r = WaitForMultipleObjects(count, handles.data(), FALSE, ms);
                                return r < WAIT_OBJECT_0 + count ? (int)(r - WAIT_OBJECT_0) : kWaitTimeout;
                            });
}

}  // namespace

int RunStop(const Args& a) {
    if (HostRunning()) return StopRunningHost(L"--stop") ? addon::kExitOk : addon::kExitError;
    Log(L"no host running");
    bool stopped = StopStandIn();
    stopped = StopLeftWidgets(a) && stopped;
    return UnloadOrphanRuntime() && stopped ? addon::kExitOk : addon::kExitError;
}

int RunSafeMode(const Args& a) {
    bool stopped;
    if (HostRunning()) {
        stopped = StopRunningHost(L"--safe-mode");
    } else {
        Log(L"no host running");
        stopped = StopStandIn();
        stopped = StopLeftWidgets(a) && stopped;
        stopped = UnloadOrphanRuntime() && stopped;
    }
    // Whatever the host managed, the file ends up saying safe mode.
    std::wstring dataDir = DataDirOf(a);
    if (!CreateDirs(dataDir)) return addon::kExitError;
    StateFile f;
    f.Init(dataDir, false);
    f.Load();
    f.state().safeMode = true;
    if (!stopped)
        f.state().phase = L"failed";
    else if (f.state().phase != L"failed")
        f.state().phase = L"stopped";
    bool ok = f.Save();
    Log(ok ? L"safe mode on" : L"could not write host-state.json");
    return ok && stopped ? addon::kExitOk : addon::kExitError;
}

int RunResolveSymbols(const Args& a) {
    std::wstring dataDir = DataDirFor(a.bloomLocal);
    if (!CreateDirs(dataDir)) {
        Print(L"could not create the data folder");
        return addon::kExitError;
    }
    OpenLog(dataDir);
    Log(L"start: --resolve-symbols%ls%ls%ls%ls", a.noDownload ? L" --no-download" : L"",
        a.noWindhawkCache ? L" --no-windhawk-cache" : L"", a.simulate404.empty() ? L"" : L" --simulate-404 ",
        a.simulate404.c_str());
    // A running host owns host-state.json; only report progress there when none is.
    StateFile state;
    state.Init(dataDir, HostRunning());
    state.Load();

    std::vector<std::wstring> mods;
    Taskbar t;
    if (FindTaskbar(t)) mods = ProcessModules(t.pid);
    SymbolOptions o;
    o.dataDir = dataDir;
    o.symbolList = JoinPath(ExeDir(), addon::kSymbolList);
    o.modules = AddonModules(mods);
    o.noDownload = a.noDownload;
    o.noWindhawkCache = a.noWindhawkCache;
    o.dumpDir = a.dumpDir;
    o.simulate404 = a.simulate404;
    ULONGLONG lastWrite = 0, lastPrint = 0;
    o.progress = [&](uint64_t done, uint64_t total) {
        ULONGLONG now = GetTickCount64();
        if (now - lastWrite >= 250 || done == total) {
            lastWrite = now;
            state.state().phase = L"symbols";
            state.state().done = done;
            state.state().total = total;
            state.Save();
        }
        if (now - lastPrint >= 2000) {
            lastPrint = now;
            Print(Format(L"  %llu / %llu bytes", done, total));
        }
        return true;
    };
    ULONGLONG t0 = GetTickCount64();
    SymbolReport rep;
    int r = PrepareSymbols(o, &rep);
    Log(L"symbols: exit %d in %llu ms", r, GetTickCount64() - t0);
    for (auto& m : rep.modules)
        Print(Format(L"%ls: %ls", m.module.c_str(),
                     m.exit != addon::kExitOk ? Format(L"exit %d", m.exit).c_str()
                     : m.unavailable          ? L"no offsets; independent features only"
                     : m.ported               ? (L"ported from " + m.portedFrom).c_str()
                                              : L"ok"));
    std::wstring reason = r == addon::kExitOk ? L"" : !rep.reason.empty() ? rep.reason : ExitReason(r);
    Print(Format(L"symbols: exit %d%ls%ls", r, reason.empty() ? L"" : L", ", reason.c_str()));
    // Not a running host: no explorer uses these offsets yet, so the guard stays as it is.
    state.state().symbolsSource = r == addon::kExitOk ? rep.Source() : L"";
    state.state().portedFrom = r == addon::kExitOk ? rep.PortedFrom() : L"";
    state.SetPhase(r == addon::kExitOk ? L"stopped" : L"failed", reason);
    return r;
}

}  // namespace host
