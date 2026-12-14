// SPDX-License-Identifier: GPL-3.0-only
//
// --serve: prepare symbols, put the runtime into the taskbar's explorer, watch
// explorer and Bloom, and take the runtime out again (docs/addon-protocol.md
// section 4). --dry-run walks the same checks and stops before touching explorer.

#include <algorithm>
#include <deque>

#include "addon_protocol.h"
#include "autohide.h"
#include "commands.h"
#include "eventlog.h"
#include "inject.h"
#include "panel.h"
#include "ported.h"
#include "state.h"
#include "symbols.h"
#include "taskbar.h"
#include "util.h"
#include "windhawk.h"

namespace host {

namespace {

constexpr DWORD kBloomGraceMs = 10000;
constexpr DWORD kAfterCrashDelayMs = 5000;
constexpr DWORD kRuntimeStartMs = 60000;
constexpr DWORD kTaskbarPollMs = 1000;
// How often a new taskbar is looked at while it is not ready yet.
constexpr DWORD kTaskbarReadyPollMs = 250;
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
        dataDir_ = FullPath(DataDirFor(a.bloomLocal));
    }

    int Run();
    int DryRun();

    // Window procedure side. False refuses the line.
    bool OnCommand(std::wstring line);
    void OnTaskbarCreated() { taskbarCreated_ = true; }
    UINT taskbarCreatedMsg = 0;

private:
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
    // phase running, with reason "degraded" while the runtime names unhooked modules.
    void ShowDegraded(const RuntimeState& rs);
    int StartExplorer(const Taskbar& t);
    int Inject();
    int WaitRuntimeReady();
    int OnExplorerExit();
    int RecheckPendingCrash();
    bool FaultInAddon(const AppCrash& c) const;
    // With a runtime in: reads its state and Windhawk's registry again. kContinue, or the
    // exit code when the runtime had to come out.
    int Look();
    // An add-on for ShellHost too whose runtime is not in it yet and may still go in.
    bool PanelWanted() {
        return addon::kInShellHost && !havePanel_ && !panelOff_ && haveExplorer_ && ex_.runtimeIn &&
               !args_.mod.empty() && state_.state().phase == L"running";
    }
    void StartPanel();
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
    bool wakeOnTaskbar_ = false;      // only the main loop's wait returns on TaskbarCreated

    Explorer ex_;
    bool haveExplorer_ = false;
    SymbolReport symbols_;            // the last PrepareSymbols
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
        DWORD pid = 0;
        uint64_t created = 0, injectedAt = 0;
    } pendingCrash_;                  // an exit whose crash event may still be on its way

    // ShellHost, for Quick Settings (panel.h). Its taskbar field holds ShellHost's window.
    Explorer panel_;
    bool havePanel_ = false;          // panel_ holds a runtime and is watched
    bool panelOff_ = false;           // given up on for this host run
    ULONGLONG panelTriedAt_ = 0;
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
    // TaskbarCreated only wakes the main loop; it looks for Shell_TrayWnd itself.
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
    ULONGLONG deadline = GetTickCount64() + kOldHostExitMs;
    if (stopEvent_ && !staleStop) {
        HANDLE both[] = {stopEvent_.get(), mutex_.get()};
        DWORD r = WaitForMultipleObjects(2, both, FALSE, kOldHostExitMs);
        if (r == WAIT_OBJECT_0) {
            Log(L"stop asked for while waiting for the old host; ending once it has exited");
            r = WaitForSingleObject(mutex_.get(), MsUntil(deadline));
            if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) Log(L"the old host did not stop");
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
                TakeOverBloom(a.bloomPid, a.bloomExe);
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
            if (wakeOnTaskbar_ && taskbarCreated_) {
                taskbarCreated_ = false;
                return kWaitTimeout;
            }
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
    // A test build (a version like 0.4.6-t01) logs from the start: it is made to be
    // looked at on someone else's PC, where nothing turns the log on.
    bool test = wcschr(addon::kVersion, L'-') != nullptr;
    c.flags = args_.log || test ? addon::kConfigLog : 0;
    c.hostPid = GetCurrentProcessId();
    wcsncpy(c.version, addon::kVersion, ARRAYSIZE(c.version) - 1);
    wcsncpy(c.dataDir, dataDir_.c_str(), ARRAYSIZE(c.dataDir) - 1);
    wcsncpy(c.modPath, ModPath().c_str(), ARRAYSIZE(c.modPath) - 1);
    return c;
}

void Host::Leave() {
    if (leaving_) return;
    leaving_ = true;
    leaveBy_ = GetTickCount64() + addon::kUnloadWaitMs;
    // Every way out takes ShellHost's runtime out too; asked now, it unloads while
    // explorer's does instead of after it.
    if (havePanel_ && panel_.runtimeIn) AskUnload(panel_);
}

int Host::Finish(int code, const std::wstring& reason) {
    Leave();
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
    state_.SetPhase(L"stopping");
    std::wstring reason;
    // A stop that cut the hook wait short can race a runtime that was just arriving.
    if (haveExplorer_ && !ex_.runtimeIn && ex_.injectedAt && ex_.loaded &&
        Wait({ex_.loaded.get()}, 500, false) == 0)
        ex_.runtimeIn = true;
    // One that reports later still finds Unload on and leaves again: nobody would ask it
    // once the host is gone.
    if (haveExplorer_ && !ex_.runtimeIn && ex_.injectedAt) AskUnload(ex_);
    if (!ex_.runtimeIn) state_.state().loaded.reset();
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
        quarantined = QuarantineOnCrash();
        if (CrashCounts(l.at, c.time, FaultInAddon(c))) {
            Log(L"explorer %lu crashed after the last injection (found in the event log)", l.pid);
            if (RecordCrash(s, c.time, NowTicks())) s.safeMode = true;
        }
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
    std::vector<std::wstring> keys;
    for (auto& m : symbols_.modules)
        if (m.exit == addon::kExitOk) keys.push_back(m.key);
    for (auto& m : symbols_.modules) {
        if (m.exit != addon::kExitOk || m.ported) continue;
        std::wstring lost = LostRequiredName(dataDir_, exeDir_, m.key, keys);
        if (lost.empty()) continue;
        Log(L"%ls no longer has the required %ls (its real PDB says so); not the ported offsets' fault",
            m.module.c_str(), lost.c_str());
        return addon::kExitNoSymbols;
    }
    for (auto& k : RetractPorted(dataDir_, symbols_.PortedKeys(),
                                 L"the runtime found required symbols missing in the ported offsets", NowTicks()))
        Log(L"the runtime found required symbols missing in the ported offsets %ls; dropped them", k.c_str());
    HostState& hs = state_.state();
    hs.symbolsSource.clear();
    hs.portedFrom.clear();
    return Finish(addon::kExitDownload, L"pdbMissing");
}

void Host::ShowDegraded(const RuntimeState& rs) {
    std::wstring want = rs.degraded.empty() ? L"" : L"degraded";
    HostState& s = state_.state();
    if (s.phase == L"running" && s.reason == want) return;
    if (!rs.degraded.empty()) {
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
    return PrepareSymbols(o, &symbols_);
}

int Host::StartExplorer(const Taskbar& t) {
    if (!OpenExplorer(t, ex_)) {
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
    int r = Symbols(mods, false);
    if (r == kSymbolsStopped) return kContinue;  // the main loop sees the stop
    HostState& hs = state_.state();
    if (r != addon::kExitOk) {
        hs.symbolsSource.clear();
        hs.portedFrom.clear();
        return symbols_.reason.empty() ? r : Finish(r, symbols_.reason);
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
    std::vector<std::wstring> ported = symbols_.PortedKeys();
    // No modules in the report: the add-on hooks no symbols, so there is no source.
    hs.symbolsSource = symbols_.modules.empty() ? L"" : ported.empty() ? L"pdb" : L"ported";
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
            s.loaded = LoadedRecord{t.pid, ex_.created, at};
            ex_.injectedAt = at;
            ex_.runtimeIn = true;
            Log(L"runtime %ls already in explorer %lu (%ls); taking it over", rs.version.c_str(), t.pid,
                rs.state.c_str());
            haveExplorer_ = true;
            if (rs.state == L"starting") return WaitRuntimeReady();
            ShowDegraded(rs);
            KeepAutoHideForIsland(dataDir_);
            TrimMemory();
            return kContinue;
        }
        if (!known || rs.state != L"stopped") {
            Log(L"explorer %lu has runtime %ls; unloading it first", t.pid,
                known ? rs.version.c_str() : L"(unknown)");
            if (!OpenEvents(ex_, false) || !UnloadRuntime(ex_, addon::kUnloadWaitMs, Waiter())) {
                Log(L"the old runtime did not unload");
                return Finish(addon::kExitError, L"unloadTimeout");
            }
        }
    }
    haveExplorer_ = true;
    return Inject();
}

int Host::Inject() {
    HostState& s = state_.state();
    // Written before anything reaches explorer, so a crash that also takes the host
    // down is still counted at the next start.
    ex_.injectedAt = NowTicks();
    s.loaded = LoadedRecord{ex_.taskbar.pid, ex_.created, ex_.injectedAt};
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
            s.loaded.reset();
            ex_.mapping.Reset();
            std::wstring which;
            if (FindCodeIntegrityBlock(AddonDlls(), which)) {
                Log(L"code integrity blocked %ls", which.c_str());
                return addon::kExitBlocked;
            }
            if (hr == HookResult::HookFailed)
                Log(L"could not hook the taskbar thread (%lu)", err);
            else
                Log(L"the runtime did not report Loaded within 10 s");
            return addon::kExitError;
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
            if (rs.state == L"running" || rs.state == L"off" || rs.state == L"reloading") {
                ex_.mapping.Reset();
                ShowDegraded(rs);
                KeepAutoHideForIsland(dataDir_);
                // Symbols, injection and the start are behind the host: from here it waits.
                TrimMemory();
                return kContinue;
            }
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
                if (rs.reason == L"restart") return addon::kExitRestart;
                return addon::kExitError;
            }
            if (rs.state == L"stopped") {
                ex_.runtimeIn = false;
                state_.state().loaded.reset();
                return addon::kExitError;
            }
        }
        int r = Wait({ex_.process.get()}, 250, true);
        if (r == 0 || r == kWaitStop) return kContinue;  // the main loop handles both
    }
    Log(L"the runtime did not leave starting within %lu s", kRuntimeStartMs / 1000);
    Leave();
    UnloadRuntime(ex_, MsUntil(leaveBy_), Waiter());
    if (!ex_.runtimeIn) state_.state().loaded.reset();
    return addon::kExitError;
}

int Host::OnExplorerExit() {
    DWORD code = 0;
    GetExitCodeProcess(ex_.process.get(), &code);
    FILETIME created, exited, kernel, user;
    uint64_t diedAt = GetProcessTimes(ex_.process.get(), &created, &exited, &kernel, &user) ? ToTicks(exited)
                                                                                             : NowTicks();
    HostState& s = state_.state();
    bool ours = ex_.injectedAt != 0;
    // The event names the faulting module, so it is read for crash exit codes too.
    AppCrash c;
    bool found = ours && FindAppCrashEvent(ex_.taskbar.pid, ex_.created, ex_.injectedAt, NowTicks(), c);
    bool crash = IsCrashExitCode(code) || found;
    Log(L"explorer %lu exited with 0x%08lX%ls", ex_.taskbar.pid, code, crash ? L" (crash)" : L"");
    s.loaded.reset();
    pendingCrash_ = {};
    bool counts = ours && crash && CrashCounts(ex_.injectedAt, diedAt, found && FaultInAddon(c));
    bool quarantined = ours && crash && QuarantineOnCrash();
    if (ours && !found && !counts) pendingCrash_ = {ex_.taskbar.pid, ex_.created, ex_.injectedAt};
    ex_ = Explorer{};
    haveExplorer_ = false;
    delayNext_ = false;
    injectNotBefore_ = 0;
    if (counts) {
        if (RecordCrash(s, diedAt, NowTicks())) {
            Log(L"explorer crashed twice within 10 minutes; safe mode on");
            return Finish(addon::kExitCrashes);
        }
        delayNext_ = true;
    }
    if (quarantined) return Finish(addon::kExitDownload, L"portCrashed");
    state_.SetPhase(L"waiting");
    return kContinue;
}

// Application Error events can land a little after the process is gone, so an exit
// without one is looked up once more before the next injection.
int Host::RecheckPendingCrash() {
    Pending p = pendingCrash_;
    pendingCrash_ = {};
    if (!p.pid) return kContinue;
    AppCrash c;
    if (!FindAppCrashEvent(p.pid, p.created, p.injectedAt, NowTicks(), c)) return kContinue;
    Log(L"explorer %lu did crash (event log)", p.pid);
    bool quarantined = QuarantineOnCrash();
    if (CrashCounts(p.injectedAt, c.time, FaultInAddon(c))) {
        if (RecordCrash(state_.state(), c.time, NowTicks())) {
            Log(L"explorer crashed twice within 10 minutes; safe mode on");
            return Finish(addon::kExitCrashes);
        }
        state_.Save();
        delayNext_ = true;
    }
    return quarantined ? Finish(addon::kExitDownload, L"portCrashed") : kContinue;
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
    if (state_.state().phase == L"running" && state_.ReadRuntime(rs) && rs.pid == ex_.taskbar.pid &&
        rs.state == L"running")
        ShowDegraded(rs);
    WindhawkConflict wh = CheckWindhawkRegistry();
    if (wh.any()) {
        Log(L"Windhawk: %ls; unloading", wh.detail.c_str());
        return Shutdown(addon::kExitWindhawk);
    }
    lookAt_ = wh.modOn || !watched ? GetTickCount64() + kWindhawkPollMs : kNoLook;
    return kContinue;
}

// Puts the runtime into ShellHost once explorer's runs, for an add-on that lists
// ShellHost.exe in ADDON_TARGETS. Quick Settings is all it places, so whatever goes
// wrong here only turns this off for the host run (logged); explorer's runtime and the
// exit code stay as they are.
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
            panelOff_ = true;
            return;
        }
        if (live) {
            p.runtimeIn = true;
            panel_ = std::move(p);
            havePanel_ = true;
            Log(L"runtime already in ShellHost %lu; taking it over", t.pid);
            return;
        }
        if (!UnloadRuntime(p, addon::kUnloadWaitMs, Waiter())) {
            Log(L"the old runtime in ShellHost %lu did not unload", t.pid);
            panelOff_ = true;
            return;
        }
    }
    Log(L"injecting into ShellHost %lu, thread %lu", t.pid, t.tid);
    addon::Config c = MakeConfig();
    c.flags |= addon::kConfigPanel;
    if (!CreateConfig(p, c) || !OpenEvents(p, true)) {
        Log(L"could not create the ShellHost objects (%lu)", GetLastError());
        panelOff_ = true;
        return;
    }
    p.injectedAt = NowTicks();
    DWORD err = 0;
    HookResult hr = HookUntilLoaded(p, RuntimePath(), Waiter(), err);
    if (hr == HookResult::ExplorerGone) return;  // ShellHost exited: tried again once it is back
    if (hr == HookResult::Stopped) {
        if (p.runtimeIn) {  // Finish takes it out
            panel_ = std::move(p);
            havePanel_ = true;
        }
        return;
    }
    if (hr != HookResult::Loaded) {
        if (hr == HookResult::HookFailed)
            Log(L"could not hook ShellHost (%lu)", err);
        else
            Log(L"the runtime did not report Loaded in ShellHost within 10 s");
        panelOff_ = true;
        return;
    }
    ULONGLONG start = GetTickCount64();
    while (true) {
        RuntimeState rs;
        if (state_.ReadRuntime(rs, true) && rs.pid == t.pid && rs.at + 2 * kTicksPerSecond >= p.injectedAt &&
            rs.state != L"starting") {
            if (rs.state == L"running" || rs.state == L"off" || rs.state == L"reloading") {
                p.mapping.Reset();
                panel_ = std::move(p);
                havePanel_ = true;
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
        if (r == 0) return;  // ShellHost exited
        if (r == kWaitStop) {
            panel_ = std::move(p);  // Finish takes it out
            havePanel_ = true;
            return;
        }
    }
    UnloadRuntime(p, addon::kUnloadWaitMs, Waiter());
    panelOff_ = true;
}

void Host::OnPanelExit() {
    DWORD code = 0;
    GetExitCodeProcess(panel_.process.get(), &code);
    bool crash = IsCrashExitCode(code);
    Log(L"ShellHost %lu exited with 0x%08lX%ls", panel_.taskbar.pid, code, crash ? L" (crash)" : L"");
    panel_ = Explorer{};
    havePanel_ = false;
    // Never a crash loop for the sake of a panel's place.
    if (crash) {
        Log(L"not putting the runtime into ShellHost again in this host run");
        panelOff_ = true;
    }
}

// timeoutMs: less than kUnloadWaitMs when the host is leaving, this runtime was asked
// together with explorer's (Leave) and part of the budget is gone.
void Host::StopPanel(DWORD timeoutMs) {
    if (!havePanel_) return;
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

int Host::Run() {
    int r = AcquireInstance();
    if (r != kContinue) return r;
    g_host = this;
    if (!CreateHostWindow()) {
        Log(L"could not create the host window (%lu)", GetLastError());
        return addon::kExitError;
    }

    state_.Init(dataDir_, false);
    state_.Load();
    HostState& s = state_.state();
    s.reason.clear();
    s.symbolsSource.clear();
    s.portedFrom.clear();
    if (args_.resetSafeMode) {
        s.safeMode = false;
        s.crashes.clear();
        Log(L"safe mode and crash list cleared");
    }
    bool portCrashed = CountLeftoverLoaded();
    if (s.safeMode) {
        Log(L"safe mode is on; not injecting");
        return Finish(addon::kExitCrashes);
    }
    if (portCrashed) return Finish(addon::kExitDownload, L"portCrashed");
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
        if (graceStart_ && now - graceStart_ >= kBloomGraceMs) {
            Log(L"Bloom did not come back; stopping");
            return Shutdown();
        }
        Taskbar t;
        bool settling = false;
        if (!haveExplorer_ && FindTaskbar(t)) {
            if (delayNext_ && !injectNotBefore_) {
                injectNotBefore_ = now + kAfterCrashDelayMs;
                Log(L"new taskbar after a crash; waiting %lu ms", kAfterCrashDelayMs);
            }
            settling = now >= injectNotBefore_ && !TaskbarReady(t);
            if (now >= injectNotBefore_ && !settling) {
                r = RecheckPendingCrash();
                if (r != kContinue) return r;
                if (!delayNext_ || injectNotBefore_) {
                    delayNext_ = false;
                    injectNotBefore_ = 0;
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

        if (PanelWanted() && GetTickCount64() - panelTriedAt_ >= PanelRetryMs(panelMisses_)) {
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
        DWORD timeout = haveExplorer_ ? INFINITE : kTaskbarPollMs;
        if (haveExplorer_ && ex_.runtimeIn) {
            // No tick of its own: the wait ends on a change in the data folder or in
            // Windhawk's registry, at the time Look set for itself (if any), or when
            // ShellHost is due to be looked for.
            if (lookAt_ != kNoLook) timeout = MsUntil(lookAt_);
            if (PanelWanted()) timeout = std::min<DWORD>(timeout, MsUntil(panelTriedAt_ + PanelRetryMs(panelMisses_)));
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
        if (injectNotBefore_ > now) timeout = std::min<DWORD>(timeout, (DWORD)(injectNotBefore_ - now));
        if (settling) timeout = std::min<DWORD>(timeout, kTaskbarReadyPollMs);
        wakeOnTaskbar_ = !haveExplorer_;
        r = Wait(hs, timeout, true);
        wakeOnTaskbar_ = false;
        if (r >= 0 && r == bloomIdx) {
            Log(L"Bloom %lu exited; waiting %lu ms for a new one", args_.bloomPid, kBloomGraceMs);
            bloom_.Reset();
            graceStart_ = GetTickCount64();
        } else if (r >= 0 && r == explorerIdx) {
            r = OnExplorerExit();
            if (r != kContinue) return r;
        } else if (r >= 0 && r == panelIdx) {
            OnPanelExit();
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
                                    CrashCounts(s.loaded->at, c.time, in) ? L"counts" : L"does not count")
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
    } else if (r != addon::kExitOk) {
        Print(Format(L"would do: exit %d (symbols)", r));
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
    return a.dryRun ? h.DryRun() : h.Run();
}

}  // namespace host
