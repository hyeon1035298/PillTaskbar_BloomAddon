// SPDX-License-Identifier: GPL-3.0-only
#include "serve_session.h"

namespace host::serving {

// A refusal is specific to this ShellHost, not every future ShellHost. Watch
// its process even when it has no runtime, without repeating a failed load.
void Host::WatchPanel(Explorer panel) {
    panel.mapping.Reset();
    panel_ = std::move(panel);
    havePanel_ = true;
}

void Host::StartPanel() {
    Taskbar t;
    if (!FindShellHost(t)) return;  // not running now: looked for again later
    Explorer p;
    if (!OpenExplorer(t, p)) return;
    if (RuntimeLoadedIn(t.pid)) {
        // Left by an earlier host: taken over when it is this version and up, else
        // unloaded first.
        RuntimeState rs;
        bool live = state_.ReadRuntime(rs, true) && rs.pid == t.pid && rs.version == addon::kVersion &&
                    (rs.state == L"running" || rs.state == L"reloading" || rs.state == L"off");
        if (!OpenEvents(p, false)) {
            Log(L"ShellHost %lu has a runtime whose events cannot be opened", t.pid);
            WatchPanel(std::move(p));
            return;
        }
        if (live) {
            p.runtimeIn = true;
            p.injectedAt = rs.at;
            WatchPanel(std::move(p));
            Log(L"runtime already in ShellHost %lu; taking it over", t.pid);
            return;
        }
        if (!UnloadRuntime(p, addon::kUnloadWaitMs, Waiter())) {
            Log(L"the old runtime in ShellHost %lu did not unload", t.pid);
            WatchPanel(std::move(p));
            return;
        }
    }
    Log(L"injecting into ShellHost %lu, thread %lu", t.pid, t.tid);
    addon::Config c = MakeConfig();
    c.flags = (c.flags & ~taskbar_recovery::kRequireReady) | addon::kConfigPanel;
    if (!CreateConfig(p, c) || !OpenEvents(p, true)) {
        Log(L"could not create the ShellHost objects (%lu)", GetLastError());
        WatchPanel(std::move(p));
        return;
    }
    p.injectedAt = NowTicks();
    DWORD err = 0;
    HookResult hr = HookUntilLoaded(p, RuntimePath(), Waiter(), err);
    if (hr == HookResult::ExplorerGone) {
        WatchPanel(std::move(p));
        return;
    }
    if (hr == HookResult::Stopped) {
        if (p.runtimeIn) {  // Finish takes it out
            WatchPanel(std::move(p));
        }
        return;
    }
    if (hr != HookResult::Loaded) {
        if (hr == HookResult::HookFailed)
            Log(L"could not hook ShellHost (%lu)", err);
        else
            Log(L"the runtime did not report Loaded in ShellHost within 10 s");
        p.injectedAt = 0;
        WatchPanel(std::move(p));
        return;
    }
    ULONGLONG start = GetTickCount64();
    while (true) {
        RuntimeState rs;
        if (state_.ReadRuntime(rs, true) && rs.pid == t.pid && rs.at + 2 * kTicksPerSecond >= p.injectedAt &&
            rs.state != L"starting") {
            if (rs.state == L"running" || rs.state == L"off" || rs.state == L"reloading") {
                WatchPanel(std::move(p));
                Log(L"runtime in ShellHost %lu: %ls", t.pid, rs.state.c_str());
                TrimMemory();  // the second injection is behind the host too
                return;
            }
            Log(L"runtime in ShellHost %lu: %ls %ls; taking it out", t.pid, rs.state.c_str(), rs.reason.c_str());
            break;
        }
        if (GetTickCount64() - start >= kPanelStartMs) {
            Log(L"the runtime in ShellHost did not start within %lu s", kPanelStartMs / 1000);
            break;
        }
        int r = Wait({p.process.get()}, 250, true);
        if (r == 0 || r == kWaitStop) {
            WatchPanel(std::move(p));
            return;
        }
    }
    if (UnloadRuntime(p, addon::kUnloadWaitMs, Waiter()) && WaitForSingleObject(p.process.get(), 0) == WAIT_TIMEOUT)
        p.injectedAt = 0;
    WatchPanel(std::move(p));
}

void Host::OnPanelExit() {
    DWORD code = 0;
    GetExitCodeProcess(panel_.process.get(), &code);
    uint64_t diedAt = ExitTicks(panel_.process.get());
    AppCrash event;
    bool found = panel_.injectedAt &&
                 FindAppCrashEvent(panel_.taskbar.pid, panel_.created, panel_.injectedAt, NowTicks(), event);
    bool crash = IsCrashExitCode(code) || found || code == ERROR_RESTART_APPLICATION;
    auto action = PanelExit(state_.state(), panel_.injectedAt, diedAt, crash, found && FaultInAddon(event));
    state_.Save();
    Log(L"ShellHost %lu exited with 0x%08lX%ls", panel_.taskbar.pid, code, crash ? L" (crash)" : L"");
    panel_ = Explorer{};
    havePanel_ = false;
    // Never a crash loop for the sake of a panel's place.
    if (action == Recovery::Stop) {
        Log(L"panel circuit breaker tripped; not putting the runtime into ShellHost again");
        panelOff_ = true;
    } else if (action == Recovery::TryOnce) {
        panelResumeAt_ = GetTickCount64() + kCrashCountWindow / kTicksPerMs;
        Log(L"panel paused after an unattributed ShellHost crash");
    }
}

// timeoutMs: less than kUnloadWaitMs when the host is leaving, this runtime was asked
// together with explorer's (Leave) and part of the budget is gone.
void Host::StopPanel(DWORD timeoutMs) {
    if (!havePanel_) return;
    if (panel_.runtimeIn && panel_.injectedAt) PanelExit(state_.state(), panel_.injectedAt, NowTicks(), false, false);
    havePanel_ = false;
    if (panel_.runtimeIn) {
        if (UnloadRuntime(panel_, timeoutMs, Waiter()))
            Log(L"runtime unloaded from ShellHost");
        else
            Log(L"the runtime in ShellHost did not unload within %lu ms", timeoutMs);
    }
    panel_ = Explorer{};
}

}  // namespace host::serving
