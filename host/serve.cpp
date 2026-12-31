// SPDX-License-Identifier: GPL-3.0-only
//
// --serve: show the taskbar the settings ask for (taskbar_mode.h). That is the pill as a
// program of its own, or Windows' own left alone, or: prepare symbols, put the runtime
// into the taskbar's explorer, watch explorer and Bloom, and take the runtime out again
// (docs/addon-protocol.md section 4). With --widget: run the add-on's own program and
// nothing else (widget.h). --dry-run walks the same checks and stops before touching
// explorer.

#include "serve_session.h"

namespace host::serving {

// Checks that pid is a running Bloom.exe, and the same file as --bloom when given.
bool OpenBloom(DWORD pid, const std::wstring& exe, Handle& out, std::wstring& why) {
    Handle p(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!p || WaitForSingleObject(p.get(), 0) != WAIT_TIMEOUT) {
        why = Format(L"process %lu is not running", pid);
        return false;
    }
    std::wstring image = ProcessImagePath(p.get());
    if (!EqualsNoCase(FileName(image), L"Bloom.exe")) {
        why = Format(L"process %lu is %ls, not Bloom.exe", pid, FileName(image).c_str());
        return false;
    }
    if (!exe.empty()) {
        wchar_t full[MAX_PATH * 2];
        DWORD n = GetFullPathNameW(exe.c_str(), ARRAYSIZE(full), full, nullptr);
        if (!n || n >= ARRAYSIZE(full) || !EqualsNoCase(full, image)) {
            why = Format(L"process %lu is a different Bloom.exe than --bloom", pid);
            return false;
        }
    }
    out = std::move(p);
    return true;
}

std::wstring FullPath(const std::wstring& p) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetFullPathNameW(p.c_str(), ARRAYSIZE(buf), buf, nullptr);
    return n && n < ARRAYSIZE(buf) ? std::wstring(buf, n) : p;
}

static Host* g_host = nullptr;

LRESULT Host::QueryStandIn(UINT message, WPARAM w, LPARAM l) {
    if (l || !kPill || !args_.standIn || !standInVerified_ || !standIn_ || leaving_ || stopAsked_ ||
        !commands_.empty() || !stopEvent_ || WaitForSingleObject(stopEvent_.get(), 0) != WAIT_TIMEOUT || !bloom_ ||
        WaitForSingleObject(bloom_.get(), 0) != WAIT_TIMEOUT)
        return 0;
    const auto& state = state_.state();
    if (state.phase != L"running" || (state.reason != kOwnReason && state.reason != kStandInReason) ||
        !StandInReady(standIn_.get(), GetCurrentProcessId()))
        return 0;
    const DWORD bar = GetProcessId(standIn_.get());
    if (message == own::kMsgCurrentBar) return !w ? bar : 0;
    return message == own::kMsgBarBloom && bar && w == bar ? GetProcessId(bloom_.get()) : 0;
}

static LRESULT CALLBACK HostWndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == own::kMsgCurrentBar || msg == own::kMsgBarBloom) return g_host ? g_host->QueryStandIn(msg, wp, lp) : 0;
    if (msg == WM_COPYDATA && g_host) {
        auto* cds = (const COPYDATASTRUCT*)lp;
        if (cds && cds->dwData == addon::kCopyDataCommand && cds->lpData && cds->cbData % sizeof(wchar_t) == 0 &&
            cds->cbData <= 64 * 1024) {
            return g_host->OnCommand(std::wstring((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t)))
                       ? TRUE
                       : FALSE;
        }
        return FALSE;
    }
    // The broadcast is only a hint. Confirm the window again in the main
    // loop, not from a nested wait or while Windows is sending the message.
    if (kPill && g_host && msg == WM_SETTINGCHANGE) g_host->OnSettingsChange();
    if (kPill && g_host && (msg == WM_DISPLAYCHANGE || (msg == WM_POWERBROADCAST && wp == PBT_APMRESUMEAUTOMATIC)))
        g_host->OnTaskbarCreated();
    if (g_host && msg && msg == g_host->taskbarCreatedMsg) {
        g_host->OnTaskbarCreated();
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

bool Host::CreateHostWindow() {
    taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = addon::kHostWindowClass;
    if (!RegisterClassExW(&wc)) return false;
    // Top level, never shown: a message-only window would not get the TaskbarCreated
    // broadcast.
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, addon::kHostWindowClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                              nullptr, wc.hInstance, nullptr);
    return window_ != nullptr;
}

int Host::AcquireInstance() {
    // For a selectable taskbar only Bloom clears Stop, before launch and after the
    // previous owner is gone. A switch may already have set it again before entry.
    stopEvent_.Reset(CreateEventW(nullptr, TRUE, FALSE, addon::kHostStopEvent));
    if (choosesMode_ && !stopEvent_) return addon::kExitError;
    const bool staleStop = !choosesMode_ && StopPending();
    mutex_.Reset(CreateMutexW(nullptr, TRUE, addon::kHostMutex));
    if (!mutex_) return addon::kExitError;
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        // A Stop left set by an earlier session would end this host at once.
        if (staleStop) ResetEvent(stopEvent_.get());
        return choosesMode_ && StopPending() ? addon::kExitOk : kContinue;
    }

    StateFile other;
    other.Init(dataDir_, true);
    other.Load();
    const std::wstring& running = other.state().version;
    // For the widget, only a host that already shows it takes the line over; any other one
    // steps down, also one of the same version that does not know the argument.
    DWORD owner = 0;
    if (HWND window = args_.widget ? FindWindowW(addon::kHostWindowClass, nullptr) : nullptr)
        GetWindowThreadProcessId(window, &owner);
    const bool sameRoute = !args_.widget || ServesWidget(other.state(), owner);
    if (choosesMode_ && StopPending()) {
        // Do not hand a cancelled launch to the old owner. Wait for it below.
        Log(L"stop already pending at hand-over");
    } else if (sameRoute && (running.empty() || running == addon::kVersion)) {
        if (ForwardToHost(GetCommandLineW())) {
            Log(L"a host is running; handed it this command line");
            return addon::kExitOk;
        }
        // A host that has decided to stop refuses the line, and one that is ending may
        // have no window left: this one takes over once it has exited.
        Log(L"a host is running but did not take this command line; waiting for it to exit");
    } else {
        // An add-on update, or the change to the widget: the old host steps down and this
        // one takes over.
        Log(L"host %ls is running; asking it to stop", running.c_str());
        ForwardToHost(L"--stop");
    }
    // A Stop that comes meanwhile ends this host without serving, once the old one is
    // gone, so whoever asked for it can count on no host being left. A Stop left from
    // before cannot be told apart from a new one; then only the mutex is waited for.
    if (stopEvent_ && !staleStop) {
        HANDLE both[] = {stopEvent_.get(), mutex_.get()};
        DWORD r = WaitForMultipleObjects(2, both, FALSE, kOldHostExitMs);
        if (r == WAIT_TIMEOUT) {
            Handle client;
            std::wstring why;
            if (WaitForHandoff(r, true, OpenBloom(args_.bloomPid, args_.bloomExe, client, why))) {
                // No parallel owners and no stream of short-lived hosts while
                // another add-on delays the old runtime's teardown.
                Log(L"old host still busy; waiting for its mutex, Stop or Bloom");
                HANDLE handoff[] = {stopEvent_.get(), mutex_.get(), client.get()};
                r = WaitForMultipleObjects(3, handoff, FALSE, INFINITE);
                if (r == WAIT_OBJECT_0 + 2) return addon::kExitOk;
            }
        }
        if (r == WAIT_OBJECT_0) {
            Log(L"stop asked for while waiting for the old host; ending once it has exited");
            r = WaitForSingleObject(mutex_.get(), addon::kUnloadWaitMs);
            if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) {
                Log(L"the old host did not stop");
                return addon::kExitError;
            }
            return addon::kExitOk;
        }
        if (r != WAIT_OBJECT_0 + 1 && r != WAIT_ABANDONED_0 + 1) {
            Log(L"the old host did not stop");
            return addon::kExitError;
        }
        return choosesMode_ && StopPending() ? addon::kExitOk : kContinue;
    }
    DWORD r = WaitForSingleObject(mutex_.get(), kOldHostExitMs);
    if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) {
        Log(L"the old host did not stop");
        return addon::kExitError;
    }
    if (staleStop) ResetEvent(stopEvent_.get());
    return kContinue;
}

bool Host::OnCommand(std::wstring line) {
    Args a;
    if (ParseArgs(SplitCommandLine(line), a) && a.command == Command::Serve) {
        // For another taskbar than this host's: it makes room, and the host that sent the
        // line takes over once it has exited. Settings that cannot be read ask for nothing.
        if (!leaving_ && a.widget != args_.widget) {
            Log(L"asked to run the add-on another way");
            stopAsked_ = true;
        }
        const TaskbarMode asked = ReadTaskbarMode(kPill && a.standIn, dataDir_);
        if (!leaving_ && asked != TaskbarMode::Unknown && asked != mode_) {
            Log(L"the settings ask for another taskbar now");
            stopAsked_ = true;
        }
        if (leaving_ || stopAsked_ || (choosesMode_ && StopPending())) {
            Log(L"forwarded --serve refused: this host is stopping");
            return false;
        }
    }
    commands_.push_back(std::move(line));
    return true;
}

void Host::ProcessCommands() {
    while (!commands_.empty()) {
        std::wstring line = std::move(commands_.front());
        commands_.pop_front();
        Args a;
        if (!ParseArgs(SplitCommandLine(line), a)) {
            Log(L"ignored a forwarded command: %ls", a.error.c_str());
            continue;
        }
        switch (a.command) {
            case Command::Stop:
                Log(L"stop asked for");
                stopAsked_ = true;
                break;
            case Command::SafeMode:
                Log(L"safe mode asked for");
                stopAsked_ = safeModeAsked_ = true;
                break;
            case Command::Serve:
                if (TakeOverBloom(a.bloomPid, a.bloomExe) && a.resetSafeMode) {
                    auto& s = state_.state();
                    DWORD resume = IsolatedGroup(s, NowTicks());
                    ResetBreakers(s);
                    pendingCrash_.resetSinceExit = true;
                    panelOff_ = false;
                    panelResumeAt_ = 0;
                    state_.Save();
                    if (resume && ex_.runtimeIn) {
                        PublishTaskbar();
                        RequestRepair(resume, kRetryStartMs);
                    }
                }
                break;
            default: Log(L"ignored a forwarded command"); break;
        }
    }
}

bool Host::TakeOverBloom(DWORD pid, const std::wstring& exe) {
    Handle h;
    std::wstring why;
    if (!OpenBloom(pid, exe, h, why)) {
        Log(L"forwarded --serve ignored: %ls", why.c_str());
        return false;
    }
    bloom_ = std::move(h);
    args_.bloomPid = pid;
    graceStart_ = 0;
    Log(L"now serving Bloom %lu", pid);
    return true;
}

bool Host::StopPending() {
    return stopAsked_ || (stopEvent_ && WaitForSingleObject(stopEvent_.get(), 0) == WAIT_OBJECT_0);
}

int Host::Wait(const std::vector<HANDLE>& handles, DWORD ms, bool honorStop) {
    ULONGLONG start = GetTickCount64();
    std::vector<HANDLE> all = handles;
    if (honorStop && stopEvent_) all.push_back(stopEvent_.get());
    while (true) {
        ProcessCommands();
        if (honorStop && StopPending()) return kWaitStop;
        DWORD left = INFINITE;
        if (ms != INFINITE) {
            ULONGLONG spent = GetTickCount64() - start;
            left = spent >= ms ? 0 : (DWORD)(ms - spent);
        }
        DWORD r = MsgWaitForMultipleObjects((DWORD)all.size(), all.data(), FALSE, left, QS_ALLINPUT);
        if (r < WAIT_OBJECT_0 + handles.size()) return (int)(r - WAIT_OBJECT_0);
        if (r == WAIT_OBJECT_0 + all.size()) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            // TakeOverBloom replaces a handle in the main wait. Rebuild the
            // wait set before using it again, including during a long pause.
            if (wakeOnTaskbar_ && (taskbarCreated_ || !commands_.empty())) return kWaitTimeout;
            continue;
        }
        if (r < WAIT_OBJECT_0 + all.size()) continue;  // the stop event: handled above
        if (r == WAIT_TIMEOUT) return kWaitTimeout;
        Sleep(50);  // WAIT_FAILED; let the main loop rebuild the handle list (e.g. TakeOverBloom closed bloom_)
        return kWaitTimeout;
    }
}

addon::Config Host::MakeConfig() const {
    addon::Config c{};
    c.size = sizeof(c);
    c.protocol = addon::kProtocol;
    c.hookProtocol = addon::kHookProtocol;
    // A test build (a version like 0.4.6-t01) logs from the start: it is made to be
    // looked at on someone else's PC, where nothing turns the log on.
    bool test = wcschr(addon::kVersion, L'-') != nullptr;
    c.flags = args_.log || test ? addon::kConfigLog : 0;
    if (kPill) c.flags |= taskbar_recovery::kRequireReady;
    c.hostPid = GetCurrentProcessId();
    wcsncpy(c.version, addon::kVersion, ARRAYSIZE(c.version) - 1);
    wcsncpy(c.dataDir, dataDir_.c_str(), ARRAYSIZE(c.dataDir) - 1);
    wcsncpy(c.modPath, ModPath().c_str(), ARRAYSIZE(c.modPath) - 1);
    return c;
}

void Host::Leave() {
    if (leaving_) return;
    repair_.Cancel();
    leaving_ = true;
    leaveBy_ = GetTickCount64() + addon::kUnloadWaitMs;
    // Every way out takes ShellHost's runtime out too; asked now, it unloads while
    // explorer's does instead of after it.
    if (havePanel_ && panel_.runtimeIn) AskUnload(panel_);
}

int Host::Finish(int code, const std::wstring& reason) {
    Leave();
    const bool restored = FallsBack(code) || StopStandIn(standIn_.get());
    if (!restored && code == addon::kExitOk) code = addon::kExitError;
    StopPanel(MsUntil(leaveBy_));
    HostState& s = state_.state();
    if (code == addon::kExitCrashes) s.safeMode = true;
    std::wstring why = reason.empty() && code != addon::kExitOk ? std::wstring(ExitReason(code)) : reason;
    bool failed = !restored || (code != addon::kExitOk && !(code == addon::kExitCrashes && safeModeAsked_));
    state_.SetPhase(failed ? L"failed" : L"stopped", why);
    Log(L"exit %d%ls%ls", code, why.empty() ? L"" : L", ", why.c_str());
    return code;
}

// Takes the runtime out (if one is in) and ends the host.
int Host::Shutdown(int code) {
    Leave();
    bool residual = waitingUnload_ || state_.state().reason == L"restart";
    if (ex_.runtimeIn && state_.state().loaded && state_.state().phase == L"running")
        HealthyRun(state_.state(), *state_.state().loaded, NowTicks());
    state_.SetPhase(L"stopping");
    std::wstring reason;
    // A stop that cut the hook wait short can race a runtime that was just arriving.
    if (haveExplorer_ && !ex_.runtimeIn && ex_.injectedAt && ex_.loaded &&
        Wait({ex_.loaded.get()}, 500, false) == 0)
        ex_.runtimeIn = true;
    // One that reports later still finds Unload on and leaves again: nobody would ask it
    // once the host is gone.
    if (haveExplorer_ && !ex_.runtimeIn && ex_.injectedAt) AskUnload(ex_);
    if (!ex_.runtimeIn && !residual) state_.state().loaded.reset();
    // Explorer's runtime and ShellHost's are asked at once and share one budget: Bloom
    // kills a host that has not ended soon after kUnloadWaitMs, and waiting for one
    // after the other could leave the ShellHost runtime without a host.
    ULONGLONG deadline = leaveBy_;
    bool inExplorer = haveExplorer_ && ex_.runtimeIn;
    if (inExplorer) AskUnload(ex_);
    if (havePanel_ && panel_.runtimeIn) AskUnload(panel_);
    if (inExplorer) {
        if (UnloadRuntime(ex_, MsUntil(deadline), Waiter())) {
            Log(L"runtime unloaded");
            state_.state().loaded.reset();
        } else {
            // Explorer is left alone; the runtime goes with the next explorer restart.
            Log(L"runtime did not unload within %lu ms", addon::kUnloadWaitMs);
            reason = L"unloadTimeout";
        }
    }
    StopPanel(MsUntil(deadline));
    if (safeModeAsked_) return Finish(addon::kExitCrashes, reason);
    return Finish(code, reason);
}

int Host::Serve() {
    int r = AcquireInstance();
    if (r != kContinue) return r;
    g_host = this;
    if (!CreateHostWindow()) {
        Log(L"could not create the host window (%lu)", GetLastError());
        return addon::kExitError;
    }
    do {
        r = Run();
        if (FallsBack(r)) r = StandIn(r);
    } while (r == kContinue);
    return r;
}

}  // namespace host::serving

namespace host {

int RunServe(const Args& a) {
    std::wstring dataDir = serving::FullPath(DataDirFor(a.bloomLocal));
    if (a.dryRun) EnablePrint();
    if (!CreateDirs(dataDir)) {
        Print(L"could not create the data folder");
        return addon::kExitError;
    }
    OpenLog(dataDir);
    Log(L"start: --serve%ls%ls, version %ls", a.widget ? L" --widget" : L"", a.dryRun ? L" --dry-run" : L"",
        addon::kVersion);
    serving::Host h(a);
    int code = a.dryRun ? h.DryRun() : h.Serve();
    // A stalled WinHTTP read cannot hold up a completed unload. As with
    // porting, stop the worker with the process before destroying its data.
    if (!h.RepairStopped()) ExitProcess((UINT)code);
    return code;
}

}  // namespace host
