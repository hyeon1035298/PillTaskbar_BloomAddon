// SPDX-License-Identifier: GPL-3.0-only
#include "serve_session.h"

namespace host::serving {

void Host::OnBloomExit() {
    Log(L"Bloom %lu exited; waiting %lu ms for a new one", args_.bloomPid, kBloomGraceMs);
    bloom_.Reset();
    graceStart_ = GetTickCount64();
}

bool Host::ClearStandIn() {
    standInVerified_ = false;
    standInEvent_.Reset();
    const ULONGLONG until = GetTickCount64() + kOldStandInMs;
    while (!StopStandIn(standIn_.get()))
        if (!MsUntil(until) || Wait({}, kStandInPollMs, true) == kWaitStop) return false;
    standIn_.Reset();
    return true;
}

int Host::WaitWithBloom(std::vector<HANDLE> handles, DWORD ms) {
    const int bloomIdx = (int)handles.size();
    if (graceStart_)
        ms = std::min(ms, MsUntil(graceStart_ + kBloomGraceMs));
    else if (bloom_)
        handles.push_back(bloom_.get());
    const int r = Wait(handles, ms, true);
    if (r != bloomIdx) return r;
    OnBloomExit();
    return kWaitTimeout;
}

int Host::StandIn(int code) {
    std::wstring reason = state_.state().reason;
    // Commands are this host's again; the explorer it gave up on is not.
    leaving_ = false;
    ex_ = Explorer{};
    haveExplorer_ = false;
    std::wstring why;
    if (!bloom_ && !graceStart_ && !OpenBloom(args_.bloomPid, args_.bloomExe, bloom_, why)) {
        Log(L"%ls", why.c_str());
        return code;
    }
    const ULONGLONG retry = StandInRetryMs(code);
    return KeepStandIn(kStandInReason, code, reason, retry ? GetTickCount64() + retry : 0);
}

static bool StandInSuccessor(HANDLE process, HANDLE event, const std::wstring& exeDir) {
    if (!process || !event || WaitForSingleObject(process, 0) != WAIT_TIMEOUT ||
        !EqualsNoCase(ProcessImagePath(process), JoinPath(exeDir, own::kPillProgram)))
        return false;
    // Keep OpenStandIn's ordinary wait rights independent of this optional check. The retained
    // process must still be alive after opening the second handle, so its PID cannot have changed hands.
    Handle source(OpenProcess(PROCESS_DUP_HANDLE, FALSE, GetProcessId(process)));
    HANDLE copy = nullptr;
    if (!source || WaitForSingleObject(process, 0) != WAIT_TIMEOUT ||
        !DuplicateHandle(source.get(), event, GetCurrentProcess(), &copy, 0, FALSE, 0))
        return false;
    Handle candidate(copy);
    const auto compare = reinterpret_cast<decltype(&CompareObjectHandles)>(
        GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CompareObjectHandles"));
    return compare && compare(event, candidate.get()) && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
}

int Host::KeepStandIn(const wchar_t* shown, int code, const std::wstring& reason, ULONGLONG retryAt) {
    auto unavailable = [&] {
        args_.standIn = false;  // Finish must stop even one that comes late.
        return Finish(code, reason);
    };
    Handle& bar = standIn_;  // from before the last try, or the one started below
    if (!bar && !ClearStandIn()) return StopPending() ? Shutdown() : unavailable();
    const DWORD owner = GetCurrentProcessId();
    const bool chosen = mode_ == TaskbarMode::Own;
    ULONGLONG started = 0, backBy = 0, handOverBy = 0;
    ULONGLONG readyBy = bar ? GetTickCount64() + kStandInStartMs : 0;
    while (true) {
        if (StopPending() || BloomStaysAway()) return Shutdown();  // Finish stops the bar and verifies Windows once.
        // Not while Bloom is away: a try begins with a look at its process.
        if (retryAt && !graceStart_ && !MsUntil(retryAt)) {
            Log(L"trying the injected taskbar again");
            return kContinue;
        }
        if (chosen && GetTickCount64() >= lookAt_ && WindhawkTakesOver({})) return Shutdown(addon::kExitWindhawk);
        if (!bar) {
            // Its own guard starts it again after a crash. Changing settings
            // also replaces the process, under the same owner.
            if (backBy) bar = OpenStandIn(owner);
            if (!bar && !MsUntil(backBy)) {
                const ULONGLONG now = GetTickCount64();
                if (!started || StandInStartsAgain(now - started)) {
                    bar = StartStandIn(exeDir_, args_.bloomLocal, standInEvent_);
                    standInVerified_ = bar && standInEvent_;
                }
                if (!bar) {
                    Log(L"no stand-in taskbar; Windows' own stays");
                    return unavailable();
                }
                started = now;
            }
            if (bar) readyBy = GetTickCount64() + kStandInStartMs;
        }
        std::vector<HANDLE> hs;
        if (bar) hs.push_back(bar.get());
        int windhawkIdx = -1;
        DWORD timeout = retryAt && !graceStart_ ? MsUntil(retryAt) : INFINITE;
        if (bar && readyBy && StandInReady(bar.get(), owner)) {
            // Rediscovery by window is enough to wait on a bar, never to vouch for it.
            if (!standInVerified_) standInVerified_ = StandInSuccessor(bar.get(), standInEvent_.get(), exeDir_);
            readyBy = 0;
            handOverBy = 0;
            if (state_.state().phase != L"running" || state_.state().reason != shown) {
                state_.SetPhase(L"running", shown);
                Log(L"the stand-in taskbar runs");
                TrimMemory();
            }
        }
        if (handOverBy && !MsUntil(handOverBy)) {
            handOverBy = 0;
            state_.SetPhase(L"waiting");
        }
        if (!bar || readyBy) {
            const DWORD left = MsUntil(bar ? readyBy : backBy);
            if (bar && !left) {
                Log(L"the stand-in taskbar was not ready within %lu ms", kStandInStartMs);
                return unavailable();
            }
            timeout = std::min({timeout, left, kStandInPollMs});
        }
        if (chosen) {
            if (lookAt_ != kNoLook) timeout = std::min(timeout, MsUntil(lookAt_));
            if (DWORD quiet = MsUntil(watchQuietUntil_)) {
                timeout = std::min(timeout, quiet);
            } else if (windhawkWatch_.armed()) {
                windhawkIdx = (int)hs.size();
                hs.push_back(windhawkWatch_.event());
            }
        }
        const int r = WaitWithBloom(std::move(hs), timeout);
        if (r == 0 && bar) {
            DWORD end = 0;
            GetExitCodeProcess(bar.get(), &end);
            Log(L"the stand-in taskbar ended with %lu", end);
            standInVerified_ = false;
            bar.Reset();
            if (end == own::kStopped && !OpenStandIn(owner)) return Shutdown();  // somebody asked it to go
            // A normal settings change has already transferred the tray to a window
            // under this owner. Keep the last published state briefly, but never
            // announce a replacement until its own process confirms readiness.
            if (end == own::kHandedOver && state_.state().phase == L"running") {
                bar = OpenStandIn(owner);
                if (bar && WaitForSingleObject(bar.get(), 0) == WAIT_TIMEOUT) {
                    // Multiple rapid hand-overs share one deadline, never an
                    // indefinite extension of the last confirmed running state.
                    if (!handOverBy) handOverBy = GetTickCount64() + kHandOverGraceMs;
                    if (!readyBy) readyBy = GetTickCount64() + kStandInStartMs;
                    continue;
                }
                bar.Reset();
            }
            handOverBy = 0;
            if (state_.state().phase == L"running") state_.SetPhase(L"waiting");
            if (!started) started = GetTickCount64();
            backBy = GetTickCount64() + kStandInBackMs;
        } else if (r >= 0 && r == windhawkIdx) {
            lookAt_ = 0;
            watchQuietUntil_ = GetTickCount64() + kWatchQuietMs;
        }
    }
}

bool Host::PillIn(DWORD explorerPid) const {
    if (RuntimeLoadedIn(explorerPid)) return true;
    // One that could not be unloaded says Unloaded all the same and keeps its image.
    const std::vector<std::wstring> mod{addon::kModDll, FileName(ModPath())};
    const std::vector<std::wstring> loaded = ProcessModules(explorerPid);
    return std::any_of(loaded.begin(), loaded.end(), [&](const auto& m) { return IsAddonModule(FileName(m), mod); });
}

int Host::AwaitPlainTaskbar() {
    const auto& s = state_.state();
    Taskbar t;
    Explorer e;
    // ShellHost's runtime only places panels: it is asked, and nothing waits for it.
    if (FindShellHost(t) && RuntimeLoadedIn(t.pid) && OpenExplorer(t, e) && OpenEvents(e, false)) AskUnload(e);
    DWORD asked = 0;
    while (!StopPending() && !BloomStaysAway()) {
        const bool found = FindTaskbar(t);
        // The stand-in reads the pinned apps from Windows' taskbar once, when it starts.
        if (mode_ == TaskbarMode::Own && !(found && TaskbarReady(t))) {
            WaitWithBloom({}, found ? kTaskbarReadyPollMs : kTaskbarPollMs);
            continue;
        }
        if (!found || !PillIn(t.pid)) {
            waitingUnload_ = false;
            CountLeftoverLoaded();  // an explorer that ended with it in may have crashed
            state_.state().loaded.reset();
            return s.safeMode ? Finish(addon::kExitCrashes) : kContinue;
        }
        if (!OpenExplorer(t, e)) {
            WaitWithBloom({}, kTaskbarPollMs);
            continue;
        }
        if (std::exchange(asked, t.pid) != t.pid && OpenEvents(e, false)) {
            Log(L"explorer %lu still has the injected taskbar; unloading it", t.pid);
            UnloadRuntime(e, addon::kUnloadWaitMs, Waiter());
            continue;
        }
        // It may still leave by itself. An image that stayed goes with its explorer only.
        waitingUnload_ = RuntimeLoadedIn(t.pid);
        const wchar_t* phase = waitingUnload_ ? L"waiting" : L"failed";
        const wchar_t* reason = waitingUnload_ ? L"unloadTimeout" : L"restart";
        if (s.phase != phase || s.reason != reason) {
            Log(L"the injected taskbar is still in explorer %lu; waiting for %ls", t.pid,
                waitingUnload_ ? L"the late unload" : L"the next explorer");
            state_.SetPhase(phase, reason);
        }
        WaitWithBloom({e.process.get()}, kLeftRuntimePollMs);
    }
    return Shutdown();
}

bool Host::WindhawkTakesOver(const std::vector<std::wstring>& explorerModules) {
    // Asked for before the registry is read, so a change meanwhile ends the next wait.
    const bool watched = windhawkWatch_.Arm();
    WindhawkConflict wh = CheckWindhawkRegistry();
    CheckWindhawkModules(explorerModules, wh);
    lookAt_ = wh.modOn || !watched ? GetTickCount64() + kWindhawkPollMs : kNoLook;
    if (wh.any()) Log(L"Windhawk: %ls", wh.detail.c_str());
    return wh.any();
}

int Host::Own() {
    if (!HasStandIn()) {
        Log(L"%ls is missing next to the host; Windows' own taskbar stays", own::kPillProgram);
        return Finish(addon::kExitError);
    }
    const int r = AwaitPlainTaskbar();
    if (r != kContinue) return r;
    Taskbar t;
    if (WindhawkTakesOver(FindTaskbar(t) ? ProcessModules(t.pid) : std::vector<std::wstring>{}))
        return Finish(addon::kExitWindhawk);
    return KeepStandIn(kOwnReason, addon::kExitError, {}, 0);
}

int Host::Native() {
    if (!ClearStandIn()) return StopPending() ? Shutdown() : Finish(addon::kExitError);
    const int r = AwaitPlainTaskbar();
    if (r != kContinue) return r;
    state_.SetPhase(L"running", kNativeReason);
    Log(L"the pill is off; Windows' own taskbar stays as it is");
    TrimMemory();
    // Bloom starts the host anew for other settings.
    while (!StopPending() && !BloomStaysAway()) WaitWithBloom({}, INFINITE);
    return Shutdown();
}

int Host::Widget() {
    if (!HasWidget(exeDir_)) {
        Log(L"%ls is missing next to the host", kWidgetProgram);
        return Finish(addon::kExitError);
    }
    // Never beside the injected one: that one has to be out of explorer first.
    const int r = AwaitPlainTaskbar();
    if (r != kContinue) return r;
    Taskbar t;
    if (WindhawkTakesOver(FindTaskbar(t) ? ProcessModules(t.pid) : std::vector<std::wstring>{}))
        return Finish(addon::kExitWindhawk);
    return KeepWidget();
}

int Host::KeepWidget() {
    size_t failures = 0;  // in a row
    ULONGLONG startAt = 0, startedAt = 0, readyAt = 0;
    while (true) {
        if (StopPending() || BloomStaysAway()) return EndWidget(addon::kExitOk);
        if (GetTickCount64() >= lookAt_ && WindhawkTakesOver({})) return EndWidget(addon::kExitWindhawk);
        DWORD timeout = INFINITE;
        std::vector<HANDLE> hs;
        if (!widget_.process) {
            timeout = MsUntil(startAt);
            if (!timeout) {
                DWORD error = 0;
                if (!StartWidget(exeDir_, dataDir_, widget_, error)) return Finish(WidgetStartCode(error));
                startedAt = GetTickCount64();
                readyAt = 0;
            }
        }
        if (widget_.process) {
            hs.push_back(widget_.process.get());
            timeout = INFINITE;
            if (!readyAt && WidgetReady(widget_.pid)) {
                readyAt = GetTickCount64();
                state_.SetPhase(L"running", kWidgetReason);
                Log(L"%ls runs", kWidgetProgram);
                TrimMemory();
            }
            if (!readyAt) {
                const DWORD left = MsUntil(startedAt + kWidgetStartMs);
                if (!left) {
                    Log(L"%ls was not ready within %lu s", kWidgetProgram, kWidgetStartMs / 1000);
                    return EndWidget(addon::kExitError);
                }
                timeout = std::min(left, kWidgetPollMs);
            }
        }
        int windhawkIdx = -1;
        if (lookAt_ != kNoLook) timeout = std::min(timeout, MsUntil(lookAt_));
        if (DWORD quiet = MsUntil(watchQuietUntil_)) {
            timeout = std::min(timeout, quiet);
        } else if (windhawkWatch_.armed()) {
            windhawkIdx = (int)hs.size();
            hs.push_back(windhawkWatch_.event());
        }
        const int r = WaitWithBloom(std::move(hs), timeout);
        if (r < 0) continue;
        if (r == windhawkIdx) {
            lookAt_ = 0;
            watchQuietUntil_ = GetTickCount64() + kWatchQuietMs;
            continue;
        }
        DWORD end = addon::kExitError;
        GetExitCodeProcess(widget_.process.get(), &end);
        widget_ = {};
        Log(L"%ls ended with %lu", kWidgetProgram, end);
        if (!end) return Shutdown();  // somebody asked it to close
        if (readyAt && GetTickCount64() - readyAt >= kWidgetSettledMs) failures = 0;
        const std::optional<DWORD> pause = WidgetRetryMs(failures++);
        if (!pause) return Finish(addon::kExitError);
        state_.SetPhase(L"waiting");
        startAt = GetTickCount64() + *pause;
    }
}

int Host::EndWidget(int code) {
    Leave();
    state_.SetPhase(L"stopping");
    std::wstring reason;
    if (widget_.process && !CloseWidget(widget_, leaveBy_, Waiter())) {
        Log(L"%ls did not close within %lu ms; it leaves once this host is gone", kWidgetProgram, addon::kUnloadWaitMs);
        reason = L"unloadTimeout";
    }
    return Finish(safeModeAsked_ ? addon::kExitCrashes : code, reason);
}

}  // namespace host::serving
