// SPDX-License-Identifier: GPL-3.0-only
//
// --serve: prepare symbols, put the runtime into the taskbar's explorer, watch
// explorer and Bloom, and take the runtime out again (docs/addon-protocol.md
// section 4). --dry-run walks the same checks and stops before touching explorer.

#include <algorithm>
#include <deque>
#include <utility>

#include "addon_protocol.h"
#include "../own/src/names.h"
#include "autohide.h"
#include "commands.h"
#include "eventlog.h"
#include "inject.h"
#include "panel.h"
#include "pe.h"
#include "ported.h"
#include "recovery.h"
#include "standin.h"
#include "state.h"
#include "symbol_repair.h"
#include "symbols.h"
#include "taskbar.h"
#include "util.h"
#include "windhawk.h"

namespace host {

namespace {

constexpr DWORD kBloomGraceMs = 10000;
// This overlaps the XAML readiness gate. A delayed Application Error event
// gets one more chance to arrive before another process is touched.
constexpr DWORD kAfterCrashDelayMs = 1000;
constexpr DWORD kRetryStartMs = 1000;
constexpr DWORD kLateLoadGraceMs = 30000;
constexpr DWORD kRebuildSettleMs = 350;
constexpr DWORD kRuntimeStartMs = 60000;
constexpr DWORD kTaskbarPollMs = 1000;
// How often a new taskbar is looked at while it is not ready yet.
constexpr DWORD kTaskbarReadyPollMs = 250;
// How often a stand-in taskbar that is on its way is looked for.
constexpr DWORD kStandInPollMs = 100;
// While the runtime is in, the host waits for a change in the data folder or in
// Windhawk's registry (Look) and nothing ticks. This is how often it looks by the
// clock for what no wait can be put on: the same mod is on in Windhawk's registry and
// windhawk.exe may start, or its service be set to start by itself, at any moment. Also
// the pace of every look while one of the two waits could not be had.
constexpr DWORD kWindhawkPollMs = 5000;
// Host::lookAt_ when nothing is looked at by the clock.
constexpr ULONGLONG kNoLook = ~0ull;
// After a look one of the two waits asked for, how long both are left out of the main
// wait: a state file replaced through a temporary one or a log being written is a
// burst of changes, and it gets one more look when this is over, not one each.
constexpr DWORD kWatchQuietMs = 1000;
// ShellHost not there: looked for again 5, 10 and 20 seconds after a try that left no
// runtime in it, then every 60. A Windows build without ShellHost.exe is so asked once
// a minute, not every 5 seconds. The first is also the least time between any two tries.
constexpr DWORD kPanelRetryMs[] = {5000, 10000, 20000, 60000};
// From one try to the next after `misses` tries in a row that left no runtime in it.
constexpr DWORD PanelRetryMs(size_t misses) {
    return kPanelRetryMs[std::min<size_t>(misses ? misses - 1 : 0, ARRAYSIZE(kPanelRetryMs) - 1)];
}
static_assert(PanelRetryMs(0) == 5000 && PanelRetryMs(1) == 5000 && PanelRetryMs(2) == 10000 &&
              PanelRetryMs(3) == 20000 && PanelRetryMs(4) == 60000 && PanelRetryMs(1000) == 60000);
// Returned by steps that leave the main loop running.
constexpr int kContinue = -100;
// How long the runtime in ShellHost gets to bring the mod up.
constexpr DWORD kPanelStartMs = 15000;
// How long a new host waits for one that is stopping (or stepping down for an update)
// to exit: a host that has decided to end takes its runtimes out within one
// kUnloadWaitMs budget (Leave), so a little more.
constexpr DWORD kOldHostExitMs = 15000;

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

// A wait handle that is signaled when a file right in a folder is made, renamed, removed
// or written. runtime-state.json is replaced through a temporary file (a rename); the
// write filter is there for a file written in place.
class FolderWatch {
public:
    FolderWatch() = default;
    FolderWatch(const FolderWatch&) = delete;
    FolderWatch& operator=(const FolderWatch&) = delete;
    ~FolderWatch() { Close(); }
    explicit operator bool() const { return h_ != nullptr; }
    HANDLE get() const { return h_; }

    bool Open(const std::wstring& dir) {
        Close();
        HANDLE h = FindFirstChangeNotificationW(dir.c_str(), FALSE,
                                                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        if (h != INVALID_HANDLE_VALUE) h_ = h;
        return h_ != nullptr;
    }
    // After the handle was signaled: asks for the next change. One made since the signal
    // counts, so nothing between two looks is lost. A folder that can no longer be
    // watched (removed) is let go.
    void Next() {
        if (h_ && !FindNextChangeNotification(h_)) Close();
    }
    void Close() {
        if (h_) FindCloseChangeNotification(h_);
        h_ = nullptr;
    }

private:
    HANDLE h_ = nullptr;
};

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

class Host {
public:
    explicit Host(const Args& a) : args_(a) {
        exeDir_ = ExeDir();
        args_.standIn &= HasStandIn();
        dataDir_ = FullPath(DataDirFor(a.bloomLocal));
    }

    int Serve();
    int DryRun();
    bool RepairStopped() const { return repair_.Stopped(); }

    // Window procedure side. False refuses the line.
    bool OnCommand(std::wstring line);
    void OnTaskbarCreated() { taskbarCreated_ = true; }
    void OnSettingsChange() {
        int mode = GetSystemMetrics(SM_CONVERTIBLESLATEMODE);
        if (std::exchange(slateMode_, mode) != mode) OnTaskbarCreated();
    }
    UINT taskbarCreatedMsg = 0;

private:
    int Run();
    // Shows the stand-in taskbar for an injected one that ended with this code, until Bloom
    // or a command ends it. The exit code, or kContinue: try the injected one again.
    int StandIn(int code);
    Handle WaitForStandIn();
    // Bloom's process ended: a new one gets kBloomGraceMs to take this host over.
    void OnBloomExit();
    bool BloomStaysAway() const { return graceStart_ && GetTickCount64() - graceStart_ >= kBloomGraceMs; }
    int AcquireInstance();
    bool CreateHostWindow();
    void ProcessCommands();
    bool StopPending();
    int Wait(const std::vector<HANDLE>& handles, DWORD ms, bool honorStop);
    WaitFn Waiter() {
        return [this](const std::vector<HANDLE>& h, DWORD ms, bool stop) { return Wait(h, ms, stop); };
    }

    // Marks the host leaving and starts the one budget its runtimes get to unload in.
    void Leave();
    int Finish(int code, const std::wstring& reason = {});
    // code: the exit code when nothing else decides it (safe mode asked wins).
    int Shutdown(int code = addon::kExitOk);
    // True when it quarantined ported offsets (an explorer crash the last host missed).
    bool CountLeftoverLoaded();
    int Symbols(const std::vector<std::wstring>& explorerModules, bool forDryRun);
    // After an explorer crash: quarantines the ported offsets the guard holds.
    bool QuarantineOnCrash();
    // initFailed for symbols while ported offsets are in: 14 pdbMissing, not 11.
    int PortedSymbolsFailed();
    // A crash-disabled group is distinct from a missing table.
    void ShowDegraded(const RuntimeState& rs);
    int StartExplorer(const Taskbar& t);
    int Inject();
    int WaitRuntimeReady();
    int AwaitExplorer(const std::wstring& reason, bool retry = false);
    void LateUnload();
    bool TrayStillCurrent();
    bool PublishTaskbar(bool rebuild = false);
    void Rebuild();
    void RequestRepair(DWORD groups, DWORD delay);
    void BeginRepair();
    void EndRepair();
    int OnExplorerExit();
    int RecheckPendingCrash();
    bool FaultInAddon(const AppCrash& c) const;
    DWORD CrashGroup(const LoadedRecord& l, const AppCrash& c) const;
    // With a runtime in: reads its state and Windhawk's registry again. kContinue, or the
    // exit code when the runtime had to come out.
    int Look();
    // An add-on for ShellHost too whose runtime is not in it yet and may still go in.
    bool PanelWanted() {
        return addon::kInShellHost && !havePanel_ && !panelOff_ && haveExplorer_ && ex_.runtimeIn &&
               !args_.mod.empty() && state_.state().phase == L"running";
    }
    ULONGLONG PanelDue() const { return std::max(panelResumeAt_, panelTriedAt_ + PanelRetryMs(panelMisses_)); }
    void StartPanel();
    void WatchPanel(Explorer panel);
    void OnPanelExit();
    void StopPanel(DWORD timeoutMs = addon::kUnloadWaitMs);
    bool TaskbarReady(const Taskbar& t);
    bool TakeOverBloom(DWORD pid, const std::wstring& exe);
    addon::Config MakeConfig() const;
    std::wstring RuntimePath() const { return JoinPath(exeDir_, addon::kRuntimeDll); }
    std::wstring ModPath() const { return args_.mod.empty() ? std::wstring() : JoinPath(exeDir_, args_.mod); }
    // The add-on's DLL file names, as event log records name them.
    std::vector<std::wstring> AddonDlls() const { return {addon::kRuntimeDll, addon::kModDll, FileName(ModPath())}; }

    Args args_;
    std::wstring exeDir_, dataDir_;
    StateFile state_;
    Handle mutex_, stopEvent_, bloom_;
    HWND window_ = nullptr;
    std::deque<std::wstring> commands_;
    bool stopAsked_ = false, safeModeAsked_ = false;
    // Set when the host has decided to end, before anything is torn down; from then on a
    // forwarded --serve is refused, so the host that sent it waits for this one to exit
    // and serves that Bloom itself.
    bool leaving_ = false;
    ULONGLONG leaveBy_ = 0;           // with leaving_: every unload on the way out ends by then
    bool taskbarCreated_ = false;
    int slateMode_ = GetSystemMetrics(SM_CONVERTIBLESLATEMODE);
    ULONGLONG rebuildAt_ = kNoLook;
    ULONGLONG resumeGroupAt_ = kNoLook;
    bool settlingRebuild_ = false;
    bool wakeOnTaskbar_ = false;      // only the main loop's wait returns on TaskbarCreated

    Explorer ex_;
    bool haveExplorer_ = false;
    bool waitingUnload_ = false;
    ULONGLONG missingLoadAt_ = kNoLook;
    bool retriedStart_ = false;
    SymbolReport symbols_;            // the last PrepareSymbols
    std::wstring approved_;           // the exact notice committed before injection
    SymbolRepair repair_;
    bool waitForRepair_ = false;
    DWORD degraded_ = 0, repairGroups_ = 0;
    ULONGLONG repairAt_ = kNoLook;
    bool retriedDownload_ = false;
    bool delayNext_ = false;          // the last explorer crashed: wait after the new taskbar
    ULONGLONG injectNotBefore_ = 0;
    DWORD settlingPid_ = 0;           // the explorer whose new taskbar is not ready yet
    ULONGLONG graceStart_ = 0;        // Bloom went away at this tick; 0 when Bloom runs
    // With a runtime in: the tick of the next Look by the clock (0: at once, after a
    // runtime went in), kNoLook while only the two waits below ask for one.
    ULONGLONG lookAt_ = 0;
    FolderWatch dataWatch_;           // the data folder, for runtime-state.json
    WindhawkWatch windhawkWatch_;     // Windhawk's mods in the registry
    ULONGLONG watchQuietUntil_ = 0;   // both stay out of the main wait until this tick
    struct Pending {
        LoadedRecord loaded;
        HostState before;
        uint64_t diedAt = 0;
        bool resetSinceExit = false;
    } pendingCrash_;                  // an exit whose crash event may still be on its way

    // ShellHost, for Quick Settings (panel.h). Its taskbar field holds ShellHost's window.
    Explorer panel_;
    bool havePanel_ = false;          // panel_ is watched, even after a refusal
    bool panelOff_ = false;           // given up on for this host run
    ULONGLONG panelTriedAt_ = 0;
    ULONGLONG panelResumeAt_ = 0;
    size_t panelMisses_ = 0;          // tries in a row that left no runtime in ShellHost
};

Host* g_host = nullptr;

LRESULT CALLBACK HostWndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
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
    // Opened first: a Stop already set now was left by an earlier session (Bloom clears
    // it before it starts a host), and one set from here on is meant for this host.
    stopEvent_.Reset(CreateEventW(nullptr, TRUE, FALSE, addon::kHostStopEvent));
    bool staleStop = stopEvent_ && WaitForSingleObject(stopEvent_.get(), 0) == WAIT_OBJECT_0;
    mutex_.Reset(CreateMutexW(nullptr, TRUE, addon::kHostMutex));
    if (!mutex_) return addon::kExitError;
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        // A Stop left set by an earlier session would end this host at once.
        if (staleStop) ResetEvent(stopEvent_.get());
        return kContinue;
    }

    StateFile other;
    other.Init(dataDir_, true);
    other.Load();
    const std::wstring& running = other.state().version;
    if (running.empty() || running == addon::kVersion) {
        if (ForwardToHost(GetCommandLineW())) {
            Log(L"a host is running; handed it this command line");
            return addon::kExitOk;
        }
        // A host that has decided to stop refuses the line, and one that is ending may
        // have no window left: this one takes over once it has exited.
        Log(L"a host is running but did not take this command line; waiting for it to exit");
    } else {
        // An add-on update: the old host steps down and this one takes over.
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
        return kContinue;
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
    if (leaving_) {
        Args a;
        if (ParseArgs(SplitCommandLine(line), a) && a.command == Command::Serve) {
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
    if (!StandsIn(args_.standIn, code, ex_.runtimeIn)) StopStandIn();  // one an earlier host left
    StopPanel(MsUntil(leaveBy_));
    HostState& s = state_.state();
    if (code == addon::kExitCrashes) s.safeMode = true;
    std::wstring why = reason.empty() && code != addon::kExitOk ? std::wstring(ExitReason(code)) : reason;
    bool failed = code != addon::kExitOk && !(code == addon::kExitCrashes && safeModeAsked_);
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
    StopStandIn();  // the injected one goes in now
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
            uint64_t at = s.loaded && s.loaded->pid == t.pid && s.loaded->created == ex_.created ? s.loaded->at
                                                                                                  : NowTicks();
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
            KeepAutoHideForIsland(dataDir_);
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
        case HookResult::Loaded: break;
        case HookResult::Stopped:
        case HookResult::ExplorerGone: return kContinue;  // the main loop handles both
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
            if (rs.state != last) Log(L"runtime state: %ls%ls%ls", rs.state.c_str(), rs.reason.empty() ? L"" : L" ",
                                      rs.reason.c_str());
            last = rs.state;
            if (rs.version != addon::kVersion) return AwaitExplorer(L"restart");
            if (rs.state == L"running" || rs.state == L"off" || rs.state == L"reloading") {
                ex_.mapping.Reset();
                ShowDegraded(rs);
                KeepAutoHideForIsland(dataDir_);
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
    return kContinue;
}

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

// Holds off injecting until a new explorer has built its taskbar (ExplorerReady). It
// never blocks: the main loop asks again every kTaskbarReadyPollMs.
bool Host::TaskbarReady(const Taskbar& t) {
    // An explorer that cannot be opened counts as ready; StartExplorer reports it.
    uint64_t ageMs = ProcessAgeMs(t.pid);
    bool island = TaskbarHasIsland(t.tray);
    if (ExplorerReady(island, ageMs)) {
        if (settlingPid_ == t.pid)
            Log(L"explorer %lu is %llu ms old%ls; injecting", t.pid, ageMs,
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
        if (StandsIn(args_.standIn, r, ex_.runtimeIn)) r = StandIn(r);
    } while (r == kContinue);
    return r;
}

void Host::OnBloomExit() {
    Log(L"Bloom %lu exited; waiting %lu ms for a new one", args_.bloomPid, kBloomGraceMs);
    bloom_.Reset();
    graceStart_ = GetTickCount64();
}

Handle Host::WaitForStandIn() {
    ULONGLONG until = GetTickCount64() + kStandInBackMs;
    while (true) {
        // A stop waits too: one that is on its way could not be told to go and would stay alone.
        Handle bar = OpenStandIn();
        if (bar || !MsUntil(until)) return bar;
        Wait({}, kStandInPollMs, false);
    }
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
    ULONGLONG started = 0;
    const ULONGLONG retry = StandInRetryMs(code), retryAt = retry ? GetTickCount64() + retry : 0;
    Handle bar = OpenStandIn();  // one from before this try, or left by an earlier host, goes on
    while (true) {
        if (StopPending() || BloomStaysAway()) {
            StopStandIn();
            return Shutdown();
        }
        // Not while Bloom is away: a try begins with a look at its process.
        if (retryAt && !graceStart_ && !MsUntil(retryAt)) {
            Log(L"trying the injected taskbar again");
            return kContinue;
        }
        // Its own guard starts it again after a crash.
        if (!bar && started) bar = WaitForStandIn();
        if (!bar) {
            if (StopPending()) continue;
            ULONGLONG now = GetTickCount64();
            if ((started && !StandInStartsAgain(now - started)) || !StartStandIn(exeDir_, args_.bloomLocal)) {
                Log(L"no stand-in taskbar; Windows' own stays");
                args_.standIn = false;  // one that comes after all is ended too
                return Finish(code, reason);
            }
            started = now;
            continue;
        }
        if (state_.state().phase != L"running") {
            state_.SetPhase(L"running", kStandInReason);
            Log(L"the stand-in taskbar runs");
            TrimMemory();
        }
        std::vector<HANDLE> hs{bar.get()};
        if (bloom_ && !graceStart_) hs.push_back(bloom_.get());
        DWORD timeout = graceStart_ ? MsUntil(graceStart_ + kBloomGraceMs) : retryAt ? MsUntil(retryAt) : INFINITE;
        int r = Wait(hs, timeout, true);
        if (r == 1) OnBloomExit();
        if (r == 0) {
            DWORD end = 0;
            GetExitCodeProcess(bar.get(), &end);
            Log(L"the stand-in taskbar ended with %lu", end);
            bar.Reset();
            if (end == own::kStopped && !OpenStandIn()) return Shutdown();  // somebody asked it to go
            if (!started) started = GetTickCount64();
        }
    }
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
    if (portCrashed && !kPill) return Finish(addon::kExitDownload, L"portCrashed");
    state_.SetPhase(L"starting");

    std::wstring why;
    if (!OpenBloom(args_.bloomPid, args_.bloomExe, bloom_, why)) {
        Log(L"%ls", why.c_str());
        return Finish(addon::kExitError);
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
        int lateUnloadIdx = -1, repairIdx = -1;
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
        if (graceStart_) timeout = std::min<DWORD>(timeout, (DWORD)(kBloomGraceMs - std::min<ULONGLONG>(now - graceStart_, kBloomGraceMs)));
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
    Print(L"host running: " + std::wstring(HostRunning() ? L"yes (a real start would hand it the command line)"
                                                         : L"no"));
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
    Print(Format(L"files: %ls %ls, mod %ls %ls, %ls %ls", addon::kRuntimeDll,
                 FileExists(RuntimePath()) ? L"present" : L"MISSING",
                 args_.mod.empty() ? L"(none)" : args_.mod.c_str(),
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
    Print(Format(L"Windhawk: %ls -> %ls", wh.detail.c_str(), wh.any() ? L"CONFLICT, a real start exits 12"
                                                                         : L"no conflict"));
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
    Print(Format(L"symbols: exit %d in %llu ms%ls%ls", r, GetTickCount64() - t0,
                 symbols_.reason.empty() ? L"" : L", ", symbols_.reason.c_str()));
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
        Print(Format(L"would do: %lswrite loaded, create %ls and the Loaded/Unload/Unloaded events, hook thread %lu "
                     L"with %ls, post WM_NULL until Loaded",
                     loaded ? L"unload the old runtime, " : L"",
                     ObjectName(addon::kConfigMapping, t.pid).c_str(), t.tid, addon::kRuntimeDll));
    }
    return addon::kExitOk;
}

}  // namespace

int RunServe(const Args& a) {
    std::wstring dataDir = FullPath(DataDirFor(a.bloomLocal));
    if (a.dryRun) EnablePrint();
    if (!CreateDirs(dataDir)) {
        Print(L"could not create the data folder");
        return addon::kExitError;
    }
    OpenLog(dataDir);
    Log(L"start: --serve%ls, version %ls", a.dryRun ? L" --dry-run" : L"", addon::kVersion);
    Host h(a);
    int code = a.dryRun ? h.DryRun() : h.Serve();
    // A stalled WinHTTP read cannot hold up a completed unload. As with
    // porting, stop the worker with the process before destroying its data.
    if (!h.RepairStopped()) ExitProcess((UINT)code);
    return code;
}

}  // namespace host
