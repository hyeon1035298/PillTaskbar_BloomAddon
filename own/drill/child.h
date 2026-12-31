// SPDX-License-Identifier: GPL-3.0-only
// Linked only by isolated.sh, never into a shipped binary. The host uses the
// production mode reader and taskbar recovery, not a loader, runtime or installer.
#pragma once

#include "fake_shell.h"

#include "access.h"
#include "autohide.h"
#include "file_hover.h"
#include "island_body.h"
#include "island_line.h"
#include "launcher.h"
#include "load.h"
#include "local_group.h"
#include "media.h"
#include "calls.h"
#include "pages.h"
#include "pill.h"
#include "place_plate.h"
#include "player.h"
#include "preview.h"
#include "process.h"
#include "settings.h"
#include "standin.h"
#include "status_cell.h"
#include "taskbar_mode.h"

int DrillBarMain();
int DrillGuardMain();

namespace drill {
inline HANDLE PinFixture() {
    return GetPropW(Find(own::kTrayClass, L"Drill.Windows"), L"Drill.PinSource");
}
}  // namespace drill

namespace own {

std::wstring DesktopName() {
    return drill::Here();
}
std::wstring SelfPath() {
    return drill::Folder() + kPillProgram;
}

HANDLE ScriptedPage(const std::wstring& arguments);

HANDLE StartProgram(const std::wstring& path, const std::wstring& arguments, HANDLE output, HANDLE* thread) {
    if (!thread && !output && path == drill::Folder() + kPagesProgram) return ScriptedPage(arguments);
    const bool guard = path == drill::Folder() + kGuardProgram;
    if (thread || output || (!guard && path != SelfPath())) drill::Forbidden();
    auto process = drill::Spawn(guard ? L"DrillGuard" : L"DrillBar", arguments);
    return std::exchange(process.value, nullptr);
}

HANDLE StartKeeper(const std::wstring& path, const std::wstring& arguments) {
    return StartProgram(path, arguments);
}

// Neither stock pins, installed apps, real windows nor shell integrations are
// inputs to these tests. In particular, no helper goes to the Default desktop.
namespace fetch {
int Run(int, const std::wstring&, std::vector<std::wstring>) {
    drill::Forbidden();
}
int Probe() {
    drill::Forbidden();
}
void Start(int size, const std::wstring& folders, const std::vector<std::wstring>& ids, Done done) {
    if (drill::PinFixture() == HANDLE(5)) {
        const bool crowd = GetPropW(drill::Find(kTrayClass, L"Drill.Windows"), drill::kCrowd);
        // The production reader of shortcuts runs in a helper with COM. Here it runs on the bar's own thread.
        if (crowd) [[maybe_unused]]
            static const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (folders != drill::Data() + L"\\sources") drill::Forbidden();
        const std::vector<std::wstring> original{L"Drill.A", L"Drill.B", L"Drill.C"};
        std::vector<App> result;
        for (const auto& asked : ids.empty() ? original : ids) {
            const auto id = asked.substr(0, asked.find(L'|'));
            const auto exe = drill::Data() + L"\\" + id + L".exe";
            if (std::find(original.begin(), original.end(), id) != original.end()) {
                result.push_back({id, id, exe, exe});
            } else if (local_group::IsLocal(id)) {
                if (asked != id + L"|D|" + drill::Data()) drill::Forbidden();
                result.push_back(LocalFolder(drill::Data(), id, size, true));
            } else if (crowd && !id.starts_with(L"Drill.")) {
                // As the production reader answers for an app that Windows lists: its address there, not its program.
                result.push_back({id, id, {}, L"shell:AppsFolder\\" + id});
            } else if (id == L"Microsoft.Windows.Explorer") {
                result.push_back({id, id});
            } else if (local_group::OwnsFile(drill::Data(), id)) {
                if (asked != id + L"|P|" + drill::Data()) drill::Forbidden();
                result.push_back({id, id, id, id});
            } else if (crowd) {
                result.push_back({id, id});
            } else
                drill::Forbidden();
        }
        return done(std::move(result), ids.empty() ? Source::kWindowsPins : Source::kDetails);
    }
    if (!folders.empty()) drill::Forbidden();
    if (ids.empty()) {
        HANDLE fixture = drill::PinFixture();
        if (fixture == HANDLE(3)) return done({{L"Drill.A", L"Drill.A"}}, Source::kIncomplete);
        if (fixture == HANDLE(1))
            return done({{L"Drill.A", L"Drill.A"}, {L"Drill.B", L"Drill.B"}, {L"Drill.C", L"Drill.C"}},
                        Source::kVisibleButtons);
        if (fixture == HANDLE(2))
            return done({{L"Drill.C", L"Drill.C"}, {L"Drill.A", L"Drill.A"}}, Source::kWindowsPins);
        if (fixture == HANDLE(4))
            return done({{L"Drill.A", L"Drill.A"}, {L"drill.a", L"drill.a"}}, Source::kWindowsPins);
        drill::Forbidden();
    }
    std::vector<App> apps;
    for (const auto& id : ids) {
        if (id != L"Drill.A" && id != L"Drill.B" && id != L"Drill.C") drill::Forbidden();
        apps.push_back({id, id, {}, id == L"Drill.B" ? id : L""});
    }
    done(std::move(apps), Source::kDetails);
}
}  // namespace fetch

namespace windows_list {
void Watch(HWND, void (*)(HWND)) {}
void Unwatch() {}
void ExplorerIs(bool) {}
void Announce() {}
bool OnMessage(UINT, WPARAM, LPARAM) {
    return false;
}
std::vector<AppWindow> Read() {
    if (drill::PinFixture() == HANDLE(5)) {
        auto tray = drill::Find(kTrayClass, L"Drill.Windows");
        if (GetPropW(tray, drill::kCrowd)) {
            std::vector<AppWindow> crowd;
            for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"STATIC", nullptr));) {
                const auto arrival = UINT_PTR(GetPropW(w, drill::kCrowd));
                wchar_t app[128];
                // The driver is outside the job, but only it puts this property on a window of the private desktop.
                if (!arrival || !GetWindowTextW(w, app, ARRAYSIZE(app))) continue;
                crowd.push_back({.handle = w,
                                 .app = app,
                                 .path = drill::Folder() + L"drill.exe",
                                 .monitor = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST),
                                 .process = drill::Pid(w),
                                 .arrival = arrival});
            }
            std::ranges::sort(crowd, {}, &AppWindow::arrival);
            return crowd;
        }
        if (!GetPropW(tray, L"Drill.Explorer")) return {};
        return {{.handle = tray,
                 .app = L"Microsoft.Windows.Explorer",
                 .monitor = MonitorFromWindow(tray, 0),
                 .process = drill::Pid(tray),
                 .arrival = 17}};
    }
    if (drill::PinFixture()) {
        auto tray = drill::Find(kTrayClass, L"Drill.Windows");
        return {{.handle = tray, .app = L"Drill.B", .process = drill::Pid(tray), .arrival = 1}};
    }
    return {};
}
bool Current(const AppWindow& window, LONGLONG* rank) {
    if (rank) *rank = LONGLONG(GetPropW(window.handle, drill::kRank));
    return window.arrival && window.process && drill::Pid(window.handle) == window.process;
}
void Activate(HWND) {
    drill::Forbidden();
}
void Show(HWND) {
    drill::Forbidden();
}
void Front(const AppWindow& window) {
    SetForegroundWindow(window.handle);
}
void CloseIt(HWND) {
    drill::Forbidden();
}
}  // namespace windows_list

#ifndef PILL_START_CHECK
namespace access {
// Test-only item lookup uses the real post-layout boxes, not hardcoded DPI
// coordinates. No COM automation client needs to discover the desktop.
LRESULT Give(Toolbar& pill, WPARAM w, LPARAM l) {
    if (l == drill::kItemPoint && w >= 18 && w <= 20 && drill::PinFixture() == HANDLE(5)) {
        // The bar reads modifiers only from its own private input queue.
        const auto window = pill.Window();
        SendMessageW(window, WM_KEYDOWN, VK_HOME, 0);
        for (int i = 0; i < int(pill.Items().size()); ++i) {
            if (pill.Items()[i].part == Part::kApp &&
                (w == 18 ? pill.Identity(i).ends_with(L"Drill.A.lnk") : local_group::IsLocal(pill.Identity(i)))) {
                BYTE keys[256]{};
                keys[VK_CONTROL] = 0x80;
                if (w == 20) keys[VK_SHIFT] = 0x80;
                if (pill.Focused() != i || !SetKeyboardState(keys)) return 0;
                SendMessageW(window, WM_KEYDOWN, w == 20 ? 'R' : 'P', 0);
                keys[VK_CONTROL] = keys[VK_SHIFT] = 0;
                return SetKeyboardState(keys);
            }
            SendMessageW(window, WM_KEYDOWN, VK_RIGHT, 0);
        }
        return 0;
    }
    if (l == drill::kItemPoint && w == 17) {
        auto& bar = dynamic_cast<Pill&>(pill);
        Options options;
        settings::Locate(options, drill::Local());
        settings::Read(options);
        options.launches = false;
        options.hides = options.glass = true;
        options.see = 74;
        options.picture = drill::root + L"\\pill.bmp";
        bar.Configure(bar.At(), options);
        bar.Show({.clock = L"12:34"});
        Canvas frame(160, 64);
        DrawMorph(frame, Edge::kBottom, {40, 40, 80, 24}, {0, 0, 160, 56}, 24, 96, IslandLine::Fill(options),
                  bloom::At(LookOf(options).panel, 0.5), 0.25f, nullptr);
        return frame.Pixels()[48 * 160 + 80] >> 24;
    }
    if (l == drill::kItemPoint && (w == 13 || w == 14 || w == 16) && drill::PinFixture() == HANDLE(5)) {
        // Hold exactly the next page query on the pill thread, independently of helper startup.
        static WNDPROC original;
        static UINT query;
        if (w == 14) return original == nullptr;
        if (original) return 0;
        query = w == 13 ? app_menu::kCurrent : folder_windows::kQuery;
        WNDPROC delay = [](HWND window, UINT message, WPARAM wp, LPARAM lp) -> LRESULT {
            const auto next = original;
            if (message == query) {
                SetWindowLongPtrW(window, GWLP_WNDPROC, LONG_PTR(next));
                original = nullptr;
                Sleep(message == app_menu::kCurrent ? 950 : 320);
            }
            return CallWindowProcW(next, window, message, wp, lp);
        };
        original = WNDPROC(SetWindowLongPtrW(pill.Window(), GWLP_WNDPROC, LONG_PTR(delay)));
        return original != nullptr;
    }
    if (l == drill::kItemPoint && w == 21 && drill::PinFixture() == HANDLE(5)) {
        // The answer of the next folder lookup comes late, as from a busy disk, while the pill goes on taking presses.
        static WNDPROC original;
        static bool held;
        if (original) return 0;
        held = false;
        WNDPROC late = [](HWND window, UINT message, WPARAM wp, LPARAM lp) -> LRESULT {
            const auto next = original;
            if (message == app_menu::kFolderReady && !std::exchange(held, true)) {
                constexpr UINT kLateMs = 200;
                SetTimer(window, 0x4452, kLateMs, [](HWND bar, UINT, UINT_PTR timer, DWORD) {
                    KillTimer(bar, timer);
                    SetWindowLongPtrW(bar, GWLP_WNDPROC, LONG_PTR(std::exchange(original, nullptr)));
                    PostMessageW(bar, app_menu::kFolderReady, 0, 0);
                });
                return 0;
            }
            return CallWindowProcW(next, window, message, wp, lp);
        };
        original = WNDPROC(SetWindowLongPtrW(pill.Window(), GWLP_WNDPROC, LONG_PTR(late)));
        return original != nullptr;
    }
    if (l == drill::kItemPoint && w == 12 && drill::PinFixture() == HANDLE(5)) {
        // Exercise replenishment on a real press, without enabling launches on the host or other pills.
        auto& bar = dynamic_cast<Pill&>(pill);
        Options options;
        settings::Locate(options, drill::Local());
        settings::Read(options);
        options.glass = false;
        options.launches = true;
        bar.Configure(bar.At(), options);
        return 1;
    }
    if (l == drill::kItemPoint && w == 9) {
        pages::Prepare(drill::Data(), GetDpiForWindow(pill.Window()));
        return 1;
    }
    if (l == drill::kItemPoint && (w == 10 || w == 11)) {
        for (const auto& item : pill.Items())
            if (item.part == Part::kUsage)
                return w == 10 ? MAKELPARAM(int(item.box.x + item.box.w / 2), int(item.box.y + item.box.h / 2))
                               : 1 + (&item - pill.Items().data());
        return 0;
    }
    if (l == drill::kItemPoint && (w == 7 || w == 8 || w == 15) && drill::PinFixture() == HANDLE(5)) {
        int i = 0;
        for (const auto& item : pill.Items()) {
            const auto id = pill.Identity(i++);
            if (item.part == Part::kApp && (w == 7 ? local_group::IsLocal(id) : id == folder_windows::kRunningId))
                return w == 15 ? i : MAKELPARAM(int(item.box.x + item.box.w / 2), int(item.box.y + item.box.h / 2));
        }
        return 0;
    }
    if (l == drill::kItemPoint && (w == 5 || w == 6)) {
        LPARAM point = 0;
        for (const auto& item : pill.Items()) {
            if (item.part != Part::kTrayMore) continue;
            if (point || item.name.empty()) return 0;
            if (w == 6) return 1 + (&item - pill.Items().data());
            point = MAKELPARAM(int(item.box.x + item.box.w / 2), int(item.box.y + item.box.h / 2));
        }
        return point;
    }
    if (l == drill::kFolderItem) {
        const int count = int(pill.Items().size());
        for (int i = 0; i < count; ++i) {
            const auto& box = pill.Items()[i].box;
            if (pill.Items()[i].part == Part::kApp && local_group::IsLocal(pill.Identity(i)) && !w--)
                return MAKELPARAM(int(box.x + box.w / 2), int(box.y + box.h / 2));
        }
        return 0;
    }
    if (l == drill::kWindowItem) {
        wchar_t app[128];
        if (!GetWindowTextW(HWND(w), app, ARRAYSIZE(app))) return 0;
        for (int i = 0; i < int(pill.Items().size()); ++i) {
            const auto& box = pill.Items()[i].box;
            if (pill.Items()[i].part == Part::kApp && pins::Same(pill.Identity(i), app))
                return MAKELPARAM(int(box.x + box.w / 2), int(box.y + box.h / 2));
        }
        return 0;
    }
    if (l == drill::kFocusItem) return pill.Focus(int(w)) ? 1 : 2;
    if (l == drill::kFocused) return 1 + pill.Focused();
    if (l == drill::kUseTrayItem || l == drill::kTrayCount) {
        WPARAM index = 0;
        const auto& items = pill.Items();
        for (size_t n = 0; n < items.size(); ++n) {
            if (items[n].part != Part::kTray) continue;
            if (items[n].name.empty()) return -1;
            if (l == drill::kUseTrayItem && index == w) {
                pill.Invoke(int(n));
                return 1;
            }
            ++index;
        }
        return l == drill::kTrayCount ? LRESULT(index) : 0;
    }
    if (l == drill::kItemPoint && w == 4) {
        Sleep(310);  // a shell answer taking longer than one frame request timeout
        return 1;
    }
    if (l != drill::kItemPoint || w > 3) return 0;
    if (w == 3) {
        // Reserve zero for an unhandled request.
        return 1 + std::count_if(pill.Items().begin(), pill.Items().end(),
                                 [](const auto& item) { return item.part == Part::kApp; });
    }
    std::wstring name = L"Drill.A";
    name.back() += wchar_t(w);
    for (const Item& item : pill.Items())
        if (item.part == Part::kApp && item.name == name)
            return MAKELPARAM(int(item.box.x + item.box.w / 2), int(item.box.y + item.box.h / 2));
    return 0;
}
void Came(Toolbar&) {}
void Act(Toolbar& pill, WPARAM request) {
    pill.Invoke(int(request));
}
void Changed(HWND) {}
void Focused(HWND, int) {}
void Gone(HWND) {}
}  // namespace access
#endif

// Only a usage page from this private profile may start cold. Folder actions
// are scripted unless the caller has already prepared the real page.
HANDLE ScriptedPage(const std::wstring& arguments) {
    int count = 0;
    auto args = CommandLineToArgvW((L"PillPages " + arguments).c_str(), &count);
    if (!args || count < 14 || count > 15) drill::Forbidden();
    const std::wstring page = args[1], what = args[10];
    if (page == L"usage" && args[7] == drill::Data() && args[8] == drill::Data() + L"\\ai-usage.json" &&
        wcstoul(args[12], nullptr, 10) == GetCurrentProcessId()) {
        LocalFree(args);
        auto process = drill::Spawn(L"PillPages", arguments);
        if (!process.Running() ||
            !SetPropW(drill::Find(kTrayClass, L"Drill.Windows"), L"Drill.UsagePid", HANDLE(UINT_PTR(process.Pid()))))
            drill::Forbidden();
        return std::exchange(process.value, nullptr);
    }
    LocalFree(args);
    HWND tray = drill::Find(kTrayClass, L"Drill.Windows");
    // Presses can follow one another faster than pages can wait for them.
    if (page == L"folder" && GetPropW(tray, drill::kCrowd)) {
        app_menu::Request opened;
        if (!opened.Read(what) || !SetPropW(tray, drill::kOpenFolder, HANDLE(opened.ticket))) drill::Forbidden();
        auto process = drill::Spawn(L"PillPages", arguments);
        if (!process.Running()) drill::Forbidden();
        return std::exchange(process.value, nullptr);
    }
    app_menu::Request request;
    if (page == L"folder" && drill::PinFixture() == HANDLE(5)) {
        if (!request.Read(what) || drill::Pid(request.pill) != GetCurrentProcessId() ||
            !(request.flags & app_menu::kFolder) || (request.flags & app_menu::kLaunch))
            drill::Forbidden();
        auto mode = RemovePropW(tray, L"Drill.FolderInput");
        if (mode == HANDLE(3)) {
            if (request.id != folder_windows::kRunning ||
                !SendMessageW(request.pill, folder_windows::kQuery, 0, LPARAM(request.ticket)))
                drill::Forbidden();
            SetPropW(tray, L"Drill.SawRunning", HANDLE(1));
            return nullptr;
        }
        app_menu::Folder view;
        if (!view.Read(request.id) || view.links.size() < 2 || !(request.flags & app_menu::kPinned)) drill::Forbidden();
        if (mode == HANDLE(1)) {
            SendMessageW(request.pill, app_menu::kReorder, MAKEWPARAM(0, 1), LPARAM(request.ticket));
            SendMessageW(request.pill, app_menu::kDrop, 1, LPARAM(request.ticket));
        } else if (mode == HANDLE(2)) {
            SendMessageW(request.pill, app_menu::kDrop, 0, LPARAM(request.ticket));
        } else if (mode == HANDLE(4)) {
            SendMessageW(request.pill, app_menu::kCommand, app_menu::TakeOut(0), LPARAM(request.ticket));
        } else
            drill::Forbidden();
        return nullptr;
    }
    if (page != L"app" || !drill::PinFixture() || GetPropW(tray, L"Drill.PinMenu") != HANDLE(1) ||
        !request.Read(what) || (request.flags & app_menu::kLaunch) ||
        drill::Pid(request.pill) != GetCurrentProcessId() || (request.id != L"Drill.A" && request.id != L"Drill.B"))
        drill::Forbidden();
    const bool offered = request.flags & app_menu::kPinAllowed;
    if (!SetPropW(tray, L"Drill.PinMenu", offered ? HANDLE(3) : HANDLE(2))) drill::Forbidden();
    // Even a command for a disabled action must be checked against the pill's own ticket and live windows.
    SendMessageW(request.pill, app_menu::kCommand, WPARAM(app_menu::Command::kPin), LPARAM(request.ticket));
    return nullptr;
}

#ifndef PILL_START_CHECK
namespace launcher {
HWND BloomWindow() {
    drill::Forbidden();
}
void Shell(Action action, HMONITOR, HWND, UINT_PTR, std::shared_ptr<SignPress>) {
    if (action == Action::kCheckSearch && drill::PinFixture() == HANDLE(5)) return;
    drill::Forbidden();
}
void ShowStart() {
    drill::Forbidden();
}
void ShowBloom() {
    drill::Forbidden();
}
void Run(const std::wstring&) {
    drill::Forbidden();
}
void Open(const std::wstring&) {
    drill::Forbidden();
}
}  // namespace launcher
#endif

namespace system_signs {
void Configure(HWND, const Options&, std::vector<Sign>&) {}
void Stop(bool) {}
void Look(Kind) {}
void Look() {}
void Activated() {}
void StepVolume(int) {
    drill::Forbidden();
}
bool Take(std::vector<Sign>&, DWORD) {
    return false;
}
const wchar_t* Opens(Kind) {
    drill::Forbidden();
}
const wchar_t* Settings(Kind) {
    drill::Forbidden();
}
}  // namespace system_signs

bool status_cell::Open(RECT, DWORD) {
    drill::Forbidden();
}

namespace calls {
State Current() {
    return {};
}
void Start(HWND) {
    drill::Forbidden();
}
void Stop(bool) {}
void Mute(uint64_t, bool) {
    drill::Forbidden();
}
}  // namespace calls

namespace media {
bool Take(Song&) {
    return false;
}
void Start(HWND) {
    drill::Forbidden();
}
void Stop(bool) {}
void Send(Command) {
    drill::Forbidden();
}
int64_t Now() {
    return 0;
}
}  // namespace media

bool player::Open() {
    drill::Forbidden();
}
load::Figures load::Read() {
    return {42, 17};
}

FileHover::~FileHover() = default;
void FileHover::Watch(HWND, Visit) {}
void FileHover::Stop() {}

struct Glass::Parts {};
Glass::Glass() = default;
Glass::~Glass() = default;
std::unique_ptr<Glass> Glass::Behind(HWND, const bloom::Look&, int) {
    // Exercise the real backing HWND and the translucent paint path without loading a compositor.
    if (!drill::Find(kIslandClass)) drill::Forbidden();
    return std::unique_ptr<Glass>(new Glass);
}
bool Glass::Apply(const bloom::Look&, int, float) {
    return true;
}
void Glass::Opacity(float) {}
void Glass::Shape(int, int, float, POINT) {}

// Tells the driver the place. Nothing is drawn.
struct PlacePlate::Parts {};
PlacePlate::PlacePlate() = default;
PlacePlate::~PlacePlate() {
    for (const auto name : {drill::kPlateFrom, drill::kPlateTo})
        RemovePropW(drill::Find(kTrayClass, L"Drill.Windows"), name);
}
void PlacePlate::Show(HMONITOR, const RECT& place) {
    // A bit past the two coordinates keeps the corner of the screen from being nothing.
    const auto tell = [](PCWSTR name, LONG x, LONG y) {
        const auto corner = UINT_PTR(1) << 32 | DWORD(MAKELONG(x, y));
        if (!SetPropW(drill::Find(kTrayClass, L"Drill.Windows"), name, HANDLE(corner))) drill::Forbidden();
    };
    tell(drill::kPlateFrom, place.left, place.top);
    tell(drill::kPlateTo, place.right, place.bottom);
}

namespace preview {
void Refresh(HMONITOR, const std::vector<own::Button>&) {}
void Restyle(HMONITOR, const Options&, const bloom::Look&) {}
void Open(const Options&, HMONITOR, Edge, RECT, std::vector<Shown>, const std::wstring&) {
    drill::Forbidden();
}
void Leave() {}
void Close() {}
void Dismiss(HMONITOR) {}
bool Warm(HMONITOR) {
    return false;
}
HWND Window(HMONITOR) {
    return nullptr;
}
HWND Window() {
    return nullptr;
}
}  // namespace preview
}  // namespace own

namespace drill {

inline int FakeHost(bool offered) {
    using host::TaskbarMode;
    switch (host::ReadTaskbarMode(offered, Data())) {
        case TaskbarMode::Own: {
            auto arguments = Arguments(GetCurrentProcessId());
            if (PinFixture()) arguments.replace(arguments.find(kSeed), ARRAYSIZE(kSeed) - 1, L"");
            Handle bar(own::StartProgram(own::SelfPath(), arguments));
            if (!bar.value) return own::kFailed;
            // Remain the owner even after a guard restart.
            Sleep(INFINITE);
            return own::kStopped;
        }
        case TaskbarMode::Native: {
            if (HWND bar = Find(own::kHostClass)) {
                Handle process(Open(SYNCHRONIZE, FALSE, Pid(bar)));
                return process.value && host::StopStandIn(process.value) ? kNative : own::kFailed;
            }
            for (ULONGLONG end = GetTickCount64() + 6000; GetTickCount64() < end; Sleep(15))
                if (!Find(own::kHostClass) && !Find(own::kGuardClass) && host::RecoverTaskbar()) return kNative;
            return own::kFailed;
        }
        case TaskbarMode::Windows:
            return kNotOffered;  // no injected path exists here
        case TaskbarMode::Unknown:
            return kInvalid;
    }
    return own::kFailed;
}

inline bool Number(const std::wstring& text) {
    return !text.empty() && text.size() <= 10 && text.find_first_not_of(L"0123456789") == text.npos;
}

inline int Child(const std::vector<std::wstring>& args) {
    if (!Join() || args.empty()) return own::kRefused;
    if (args.size() == 2 && args[1] == L"--no-launch" && Find(own::kTrayClass, L"Drill.Windows")) {
        if (args[0] == L"DrillRecover") return host::RecoverTaskbar() ? kNative : own::kFailed;
        if (args[0] == L"DrillIsland") {
            host::KeepAutoHideForIsland(Data());
            return 0;
        }
    }
    if (args[0] == L"DrillWindows" && args.size() == 2 && (args[1] == L"fixed" || args[1] == L"hidden")) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return shell::Run(args[1] == L"hidden");
    }
    if (args[0] == L"DrillHost" && (args.size() == 2 || (args.size() == 3 && args[2] == L"--stand-in")) &&
        args[1] == L"--no-launch")
        return FakeHost(args.size() == 3);

    const bool guard = args[0] == L"DrillGuard";
    const bool again = !guard && args.size() > 2 && args[1] == L"--deaths";
    const size_t at = guard ? 5 : again ? 3 : 1;
    if ((!guard && args[0] != L"DrillBar") || args.size() != at + 13 || !Number(args[at + 1])) return own::kRefused;
    const DWORD owner = wcstoul(args[at + 1].c_str(), nullptr, 10);
    if (!Member(owner) || owner == GetCurrentProcessId() || (again && !Number(args[2]))) return own::kRefused;
    if (guard && (!Number(args[1]) || !Number(args[2]) || !Number(args[3]) || args[4] != args[at + 1] ||
                  !Member(wcstoul(args[1].c_str(), nullptr, 10))))
        return own::kRefused;
    // Require the exact safe arguments on initial launch, handover and every
    // recovery, including the guard's independent copy of the owner's PID.
    const wchar_t* seed = PinFixture() ? L"" : kSeed;
    const std::vector<std::wstring> expected = {
        L"--owner", std::to_wstring(owner), L"--bloom-local",    Local(),       L"--data",
        Data(),     L"--no-launch",         L"--no-ask",         L"--no-glass", L"--pin",
        seed,       L"--picture",           root + L"\\pill.bmp"};
    if (!std::equal(expected.begin(), expected.end(), args.begin() + at)) return own::kRefused;
    if (!guard && GetPropW(Find(own::kTrayClass, L"Drill.Windows"), L"Drill.BandCollision")) {
        WNDCLASSW clash{};
        clash.hInstance = GetModuleHandleW(nullptr);
        clash.lpfnWndProc = DefWindowProcW;
        clash.lpszClassName = L"PillTaskbar.Own.Band";
        if (!RegisterClassW(&clash)) return own::kRefused;
    }
    if (guard) {
        wchar_t policy[16]{};
        if (GetEnvironmentVariableW(L"PILL_DRILL_GUARD", policy, ARRAYSIZE(policy))) {
            // Count only guard attempts. A console child can add a console process to this job.
            HWND tray = Find(own::kTrayClass, L"Drill.Windows");
            if (!tray || !SetPropW(tray, kLaunches, HANDLE(UINT_PTR(GetPropW(tray, kLaunches)) + 1)))
                return own::kRefused;
            if (!wcscmp(policy, L"fail")) return own::kFailed;
            if (!wcscmp(policy, L"slow")) Sleep(4500);
        }
    }
    return guard ? DrillGuardMain() : DrillBarMain();
}

}  // namespace drill
