// SPDX-License-Identifier: GPL-3.0-only
#include "bar.h"

#include <dwmapi.h>
#include <objbase.h>

#include <algorithm>
#include <memory>
#include <set>

#include "deadman.h"
#include "guard.h"
#include "names.h"
#include "process.h"
#include "settings.h"
#include "windows_bar.h"

namespace own {

namespace {

enum Timer : UINT_PTR { kGather = 1, kMinute = 2, kSettings = 3, kAskForIcons = 4 };
constexpr UINT kGatherMs = 15;     // changes that come together are drawn once
constexpr UINT kSettingsMs = 300;  // Bloom writes a file more than once while a slider moves
constexpr UINT kAwayMs = 400;      // Windows' taskbar has gone in by then
constexpr int kMarkDips = 14;

// What the pill's thread waits for besides messages.
enum Signal : size_t { kGuardEnded, kSettingsWritten, kUsageWritten, kSignals };

struct Fetched {
    std::vector<App> apps;
    bool order;  // the answer is the order of Windows' taskbar
};

class Bar {
public:
    explicit Bar(const Start& start) : start_(start) {}
    int Run();

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    LRESULT On(UINT message, WPARAM w, LPARAM l);
    void Monitors();
    void Gather();
    void Refresh();
    void Clock();
    void Learn(const std::vector<std::wstring>& ids, int dips);
    void ReadUsage();
    void Signalled(size_t which);
    void SettingsMayDiffer();
    void Take(Fetched& fetched);
    void PutWindowsAway();
    void Leave(int code);
    const App* Known(const AppWindow& window) const;

    Start start_;
    HWND host_ = nullptr;
    HANDLE signals_[kSignals]{};
    std::vector<std::unique_ptr<Pill>> pills_;
    std::vector<App> apps_;            // read so far
    std::vector<std::wstring> order_;  // the pinned ones, then others in the order they came
    size_t pinned_ = 0;
    std::set<std::wstring> asked_;
    std::vector<usage::Meter> meters_;
    std::map<std::wstring, App> marks_;
    std::vector<system_signs::Sign> signs_;
    bool signsOld_ = true;
    std::wstring clock_, date_, day_;
    UINT taskbarCreated_ = 0;
    HWND windows_ = nullptr;  // Windows' taskbar as last seen
    int made_ = 0;            // pills, to number them
    int exit_ = kStopped;
    bool leaving_ = false;
};

HICON IconOf(HWND window) {
    DWORD_PTR icon = 0;
    SendMessageTimeoutW(window, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &icon);
    if (!icon) icon = DWORD_PTR(GetClassLongPtrW(window, GCLP_HICON));
    return HICON(icon);
}

// Whether the window in front covers a whole monitor, as a film or a game does.
HMONITOR Covered() {
    HWND front = GetForegroundWindow();
    if (!front || front == GetShellWindow()) return nullptr;
    wchar_t name[64] = L"";
    GetClassNameW(front, name, ARRAYSIZE(name));
    if (!wcscmp(name, L"WorkerW") || !wcscmp(name, kPillClass) || windows_bar::Is(front)) return nullptr;
    HMONITOR monitor = MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    RECT r;
    GetMonitorInfoW(monitor, &info);
    GetWindowRect(front, &r);
    const bool all = r.left <= info.rcMonitor.left && r.top <= info.rcMonitor.top && r.right >= info.rcMonitor.right &&
                     r.bottom >= info.rcMonitor.bottom;
    return all && !(GetWindowLongPtrW(front, GWL_STYLE) & WS_CAPTION) ? monitor : nullptr;
}

int Bar::Run() {
    WNDCLASSW c{};
    c.lpfnWndProc = Proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = kHostClass;
    RegisterClassW(&c);
    const HWND before = FindRunning();
    Deadman deadman(Deadman::kThreads[0]);
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    // A top-level window, not a message-only one: those get no broadcasts.
    host_ =
        CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, c.hInstance, this);

    const Options& options = start_.options;
    if (options.volume || options.network) CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    windows_list::Watch(host_);
    Clock();
    ReadUsage();
    Monitors();
    Refresh();
    // The copies that stood in for a pill before this one go when this one is on the screen.
    DwmFlush();
    guard::ReleaseOthers();
    front::Start(host_);
    windows_list::Announce();

    if (before) {
        // The one before gives its tray icons, and leaves when it has seen this one's pill.
        SendMessageTimeoutW(before, kMsgHandOver, WPARAM(host_), 0, SMTO_ABORTIFHUNG, kStuckMs, nullptr);
    }
    // Windows keeps one strip free for one window: the instance before has let go of its own by now.
    for (auto& pill : pills_) pill->KeepRoom();
    if (!start_.pinned.empty()) {
        order_ = start_.pinned;
        pinned_ = order_.size();
    }
    Learn(start_.pinned, options.icon);
    HWND windows = windows_bar::Main();
    const bool goesIn = windows && windows_bar::Out(windows);
    PutWindowsAway();
    // While Windows' taskbar moves it comes to the front again and again, and icons added then would go past the pill.
    if (!before && start_.askForIcons) SetTimer(host_, kAskForIcons, goesIn ? kAwayMs : 0, nullptr);
    Signalled(kGuardEnded);
    constexpr DWORD kWritten = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE;
    if (!options.data.empty())
        signals_[kSettingsWritten] = FindFirstChangeNotificationW(options.data.c_str(), FALSE, kWritten);
    if (options.usage && !options.usageFile.empty())
        signals_[kUsageWritten] = FindFirstChangeNotificationW(
            options.usageFile.substr(0, options.usageFile.rfind(L'\\')).c_str(), FALSE, kWritten);
    for (HANDLE& signal : signals_)
        if (signal == INVALID_HANDLE_VALUE) signal = nullptr;
    SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1));

    RunMessages(deadman, signals_, [&](size_t which) { Signalled(which); });
    return exit_;
}

void Bar::Signalled(size_t which) {
    HANDLE& signal = signals_[which];
    if (which == kGuardEnded) {
        if (signal) CloseHandle(signal);
        signal = guard::Start(start_.arguments, start_.deaths);
        for (auto& pill : pills_) pill->Tell();
        return;
    }
    if (!FindNextChangeNotification(signal)) {
        FindCloseChangeNotification(signal);
        signal = nullptr;
    }
    if (which == kSettingsWritten)
        SetTimer(host_, kSettings, kSettingsMs, nullptr);
    else {
        ReadUsage();
        Gather();
    }
}

// A new instance is started for other settings, and takes over from this one without a gap.
void Bar::SettingsMayDiffer() {
    if (leaving_ || !start_.read || start_.read() == start_.options) return;
    if (HANDLE next = StartProgram(SelfPath(), start_.arguments)) CloseHandle(next);
}

void Bar::ReadUsage() {
    if (!start_.options.usage) return;
    meters_ = usage::Read(start_.options.usageFile, start_.options.usageLeft, start_.options.usageHidden);
    std::vector<std::wstring> unknown;
    for (const usage::Meter& m : meters_)
        if (!m.icon.empty() && asked_.insert(m.icon).second) unknown.push_back(m.icon);
    if (!unknown.empty()) Learn(unknown, kMarkDips);
}

void Bar::PutWindowsAway() {
    if (leaving_) return;
    if (HWND bar = windows_bar::Main(); bar != windows_) {
        if (std::exchange(windows_, bar) && bar)
            for (auto& pill : pills_) pill->ExplorerIsNew();
    }
    windows_bar::PutAway();
    windows_bar::KeepAll();
}

void Bar::Leave(int code) {
    if (leaving_) return;
    leaving_ = true;
    exit_ = code;
    guard::Leave(code);
    if (code != kHandedOver) windows_bar::BringBack();
    front::Stop();
    windows_list::Unwatch();
    pills_.clear();
    PostQuitMessage(code);
}

void Bar::Monitors() {
    std::vector<HMONITOR> now;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, RECT*, LPARAM out) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(out)->push_back(m);
            return TRUE;
        },
        LPARAM(&now));
    if (now.empty()) return;  // between two arrangements there may be none for a moment
    for (HMONITOR m : now) {
        auto at = std::find_if(pills_.begin(), pills_.end(), [&](auto& p) { return p->Monitor() == m; });
        const Edge edge = settings::EdgeOn(start_.options, m);
        if (at != pills_.end() && (*at)->At() != edge) {
            pills_.erase(at);
            at = pills_.end();
        }
        if (at == pills_.end())
            pills_.push_back(std::make_unique<Pill>(made_++, m, edge, start_.options));
        else
            (*at)->Follow();
    }
    std::erase_if(pills_, [&](auto& p) { return std::find(now.begin(), now.end(), p->Monitor()) == now.end(); });
}

void Bar::Gather() {
    SetTimer(host_, kGather, kGatherMs, nullptr);
}

const App* Bar::Known(const AppWindow& window) const {
    for (const App& a : apps_)
        if (a.id == window.app) return &a;
    // An app in a folder has its windows behind the folder's button.
    auto holds = [](const App& a, const std::wstring& what) {
        const size_t at = what.empty() ? what.npos : a.members.find(what + L'\n');
        return at != what.npos && (!at || a.members[at - 1] == L'\n');
    };
    for (const App& a : apps_)
        if (a.folder && (holds(a, window.app) || holds(a, window.path))) return &a;
    // A program can give itself an ID that nobody else can read; the pinned app is then known by its program.
    for (const App& a : apps_)
        if (!a.folder && !a.path.empty() && !_wcsicmp(a.path.c_str(), window.path.c_str())) return &a;
    return nullptr;
}

void Bar::Refresh() {
    const std::vector<AppWindow> windows = windows_list::Read();
    const std::map<HWND, Badge> badges = front::Badges();
    for (const auto& [window, badge] : badges)
        if (!IsWindow(window)) front::Forget(window);

    std::vector<std::wstring> unknown;
    std::map<std::wstring, Button> buttons;
    for (const std::wstring& id : order_) buttons[id];
    for (const AppWindow& w : windows) {
        auto badge = badges.find(w.handle);
        if (badge != badges.end() && badge->second.noTab) continue;
        const App* app = Known(w);
        const std::wstring id = app ? app->id : w.app;
        if (!app && asked_.insert(id).second) unknown.push_back(id + fetch::kProgram + w.path);
        if (std::find(order_.begin(), order_.end(), id) == order_.end()) order_.push_back(id);
        Button& b = buttons[id];
        b.windows.push_back(w);
        b.badges.push_back(badge != badges.end() ? badge->second : Badge{});
    }
    // One that is not pinned goes with its last window.
    for (size_t i = order_.size(); i-- > pinned_;)
        if (buttons[order_[i]].windows.empty()) order_.erase(order_.begin() + ptrdiff_t(i));

    Shown all;
    for (const std::wstring& id : order_) {
        Button b = std::move(buttons[id]);
        auto app = std::find_if(apps_.begin(), apps_.end(), [&](const App& a) { return a.id == id; });
        if (app != apps_.end())
            b.app = *app;
        else
            b.app.id = id;
        if (!b.app.size && !b.windows.empty()) b.icon = IconOf(b.windows.front().handle);
        all.buttons.push_back(std::move(b));
    }
    all.meters = meters_;
    all.marks = marks_;
    if (std::exchange(signsOld_, false)) signs_ = system_signs::Read(start_.options);
    all.signs = signs_;
    all.tray = front::Icons();
    all.clock = clock_;
    all.date = date_;
    all.day = day_;
    const HMONITOR covered = Covered();
    for (auto& pill : pills_) {
        pill->Stand(pill->Monitor() != covered);
        pill->Show(all);
    }
    if (!unknown.empty()) Learn(unknown, start_.options.icon);
}

void Bar::Learn(const std::vector<std::wstring>& ids, int dips) {
    UINT dpi = pills_.empty() ? 96 : GetDpiForWindow(pills_.front()->Window());
    const bool order = ids.empty();
    const std::wstring folders = start_.options.folders ? start_.options.foldersPath : L"";
    fetch::Start(MulDiv(dips, int(dpi), 96), folders, ids, [host = host_, order](std::vector<App> apps) {
        auto* fetched = new Fetched{std::move(apps), order};
        if (!PostMessageW(host, kMsgFetched, 0, LPARAM(fetched))) delete fetched;
    });
}

void Bar::Take(Fetched& fetched) {
    if (fetched.order && !fetched.apps.empty()) {
        order_.clear();
        for (const App& a : fetched.apps) order_.push_back(a.id);
        pinned_ = order_.size();
    }
    for (App& a : fetched.apps) {
        asked_.insert(a.id);
        if (a.id.ends_with(L".svg")) {
            marks_[a.id] = std::move(a);
            continue;
        }
        std::erase_if(apps_, [&](const App& b) { return b.id == a.id; });
        apps_.push_back(std::move(a));
    }
    Refresh();
}

void Bar::Clock() {
    wchar_t text[64] = L"", day[128] = L"";
    if (start_.options.clock != own::Clock::kHidden) {
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, start_.options.clock12 ? L"h:mm tt" : L"HH:mm", text,
                        ARRAYSIZE(text));
        clock_ = text;
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, nullptr, nullptr, day, ARRAYSIZE(day), nullptr);
        date_ = day;
    }
    if (start_.options.clock == own::Clock::kTimeDate) {
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, L"M/d ddd", day, ARRAYSIZE(day), nullptr);
        day_ = day;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    SetTimer(host_, kMinute, (60 - now.wSecond) * 1000 - now.wMilliseconds + 20, nullptr);
}

LRESULT Bar::On(UINT message, WPARAM w, LPARAM l) {
    if (windows_list::OnMessage(message, w, l)) {
        signsOld_ |= w == HSHELL_LANGUAGE || w == HSHELL_APPCOMMAND;  // another keyboard, or a volume key
        Gather();
        return 0;
    }
    if (message == taskbarCreated_) {
        windows_list::ExplorerIs(true);
        PutWindowsAway();
        Gather();
        return 0;
    }
    switch (message) {
        case WM_TIMER:
            if (w == kGather) {
                KillTimer(host_, kGather);
                Refresh();
            } else if (w == kAskForIcons) {
                KillTimer(host_, kAskForIcons);
                front::AskForIcons();
            } else if (w == kSettings) {
                KillTimer(host_, kSettings);
                SettingsMayDiffer();
            } else {
                Clock();
                ReadUsage();  // a number gets old by itself
                signsOld_ = true;
                Refresh();
            }
            return 0;
        case kMsgRefresh:
        case kMsgIcons:
        case kMsgBadge:
            Gather();
            return 0;
        case kMsgFetched: {
            std::unique_ptr<Fetched> fetched(reinterpret_cast<Fetched*>(l));
            Take(*fetched);
            return 0;
        }
        case kMsgWindowsBar:
            windows_list::ExplorerIs(w != 0);
            if (w) PutWindowsAway();
            Gather();
            return 0;
        case kMsgHandOver:
            if (!IsWindow(HWND(w))) return 0;
            front::SendIcons(HWND(w));
            Leave(kHandedOver);
            return 1;
        case WM_COPYDATA:
            if (auto& data = *reinterpret_cast<COPYDATASTRUCT*>(l); data.dwData == kCopyIcons) {
                front::Adopt(data);
                Gather();
                return 1;
            }
            return 0;
        case kMsgStop:
            Leave(kStopped);
            return 0;
        case kMsgHang:
            Sleep(INFINITE);
            return 0;
        case kMsgFocus:
            if (!pills_.empty()) pills_.front()->TakeKeyboard();
            return 0;
        case WM_SETTINGCHANGE:
            if (l && !wcscmp(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet"))
                SetTimer(host_, kSettings, kSettingsMs, nullptr);
            [[fallthrough]];
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
        case WM_DWMCOMPOSITIONCHANGED:
            Monitors();
            Gather();
            return 0;
        case WM_POWERBROADCAST:
            signsOld_ = true;
            Gather();
            return TRUE;
        case WM_TIMECHANGE:
            Clock();
            Gather();
            return 0;
        case WM_ENDSESSION:
            if (w) windows_bar::BringBack();
            return 0;
    }
    return DefWindowProcW(host_, message, w, l);
}

LRESULT CALLBACK Bar::Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* self = static_cast<Bar*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(self));
        self->host_ = window;
    }
    auto* self = reinterpret_cast<Bar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->On(message, w, l) : DefWindowProcW(window, message, w, l);
}

}  // namespace

int RunBar(const Start& start) {
    Bar bar(start);
    return bar.Run();
}

HWND FindRunning() {
    return FindWindowW(kHostClass, nullptr);
}

}  // namespace own
