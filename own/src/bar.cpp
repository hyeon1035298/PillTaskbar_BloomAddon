// SPDX-License-Identifier: GPL-3.0-only
#include "bar_session.h"

#include <algorithm>
#include <utility>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>

#include "bloom_motion.h"
#include "calls.h"
#include "fullscreen.h"
#include "guard.h"
#include "media.h"
#include "pages.h"
#include "process.h"
#include "settings.h"
#include "taskbar_environment.h"

namespace own::bar_session {

Bar::~Bar() {
    fullscreen::Stop();
    calls::Stop();
    // A synchronous shell callback can request shutdown from inside Room::Settle or a drawing.
    // Destroy the pills only after those calls have unwound.
    while (!pills_.empty()) {
        deadman_.Work(kStuckMs);
        pills_.pop_back();
    }
    windows_bar::Protect(nullptr, {});
    system_signs::Stop();
    if (host_) {
        SetWindowLongPtrW(host_, GWLP_USERDATA, 0);
        DestroyWindow(host_);
    }
    for (Signal which : {kOwnerEnded, kGuardEnded})
        if (signals_[which]) CloseHandle(signals_[which]);
    for (Signal which : {kSettingsWritten, kBloomWritten, kUsageWritten})
        if (signals_[which]) FindCloseChangeNotification(signals_[which]);
}

int Bar::Run() {
    if (start_.owner) {
        signals_[kOwnerEnded] = OpenProcess(SYNCHRONIZE, FALSE, start_.owner);
        if (!signals_[kOwnerEnded] || Stopping()) return kRefused;
    }
    WNDCLASSW c{};
    c.lpfnWndProc = Proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = kHostClass;
    if (!RegisterClassW(&c)) return kFailed;
    const HWND before = FindRunning();
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (!taskbarCreated_) return kFailed;
    // A top-level window, not a message-only one: those get no broadcasts.
    const std::wstring owner = start_.owner ? std::to_wstring(start_.owner) : L"";
    host_ = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, owner.c_str(), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            c.hInstance, this);
    if (!host_) return kFailed;

    // A launch during docking may predate even the first usable rectangle. Do not claim the shell yet.
    auto initial = windows_bar::Positions();
    const ULONGLONG until = GetTickCount64() + kLayoutGraceMs;
    while (initial.empty()) {
        MSG stop{};
        if (Stopping() || PeekMessageW(&stop, host_, kMsgStop, kMsgStop, PM_REMOVE)) return kStopped;
        if (GetTickCount64() >= until) return kRefused;
        Sleep(kArrangeMs);
        initial = windows_bar::Positions();
    }
    // A successor may have read the files before its predecessor saw another write. Subscribe before
    // taking the snapshot used to build the pills; later writes stay signalled throughout handover.
    if (!start_.options.data.empty()) {
        signals_[kSettingsWritten] = WatchDirectory(start_.options.data);
        if (start_.options.roaming) signals_[kBloomWritten] = WatchBloom();
        if (start_.read) {
            start_.options = start_.read();
            if (start_.options.valuesUnread || start_.options.prefsUnread) QueueSettings(kReadAgainMs);
        }
    }
    const Options& options = start_.options;
    system_signs::Configure(host_, options, signs_);
    windows_list::Watch(host_, front::Forget);
    Clock();
    if (!Monitors(initial, true)) {
        Leave(kFailed);
        return exit_;
    }
    ReadUsage();
    system_signs::Take(signs_, kFirstSignsMs);  // the first picture is to have them; later ones come as a message
    Refresh();
    DwmFlush();
    if (leaving_) return exit_;
    signals_[kFrontEnded] = front::Start(host_, signals_[kOwnerEnded]);
    if (!signals_[kFrontEnded] || Stopping()) {
        Leave(Stopping() ? kStopped : kFailed);
        return exit_;
    }
    // Both watched threads must exist before the guard opens their deadman timers.
    deadman_.Work(kStuckMs);
    Signalled(kGuardEnded);
    if (leaving_) return exit_;
    windows_list::Announce();

    if (before && IsWindow(before)) {
        // The one before gives its tray icons, and leaves when it has seen this one's pill.
        DWORD previous = 0;
        GetWindowThreadProcessId(before, &previous);
        HANDLE ended = OpenProcess(SYNCHRONIZE, FALSE, previous);
        DWORD_PTR transferred = 0;
        deadman_.Work(kStuckMs + kForwardMs);
        const bool accepted =
            SendMessageTimeoutW(before, kMsgHandOver, WPARAM(host_), 0, SMTO_ABORTIFHUNG, kStuckMs, &transferred) &&
            transferred;
        deadman_.Work(kStuckMs);
        if (ended) {
            if (accepted) WaitForSingleObject(ended, kForwardMs);
            CloseHandle(ended);
        }
        if (!accepted && IsWindow(before)) {
            Leave(kRefused);
            return exit_;
        }
    }
    LoadPins();
    ConfigureFolders();
    HWND windows = windows_bar::Main();
    const bool goesIn = windows && windows_bar::Out(windows);
    running_ = true;
    deadman_.Work(kStuckMs);
    PutWindowsAway();
    if (leaving_) return exit_;
    // While Windows' taskbar moves it comes to the front again and again, and icons added then would go past the pill.
    if (!before && start_.askForIcons) SetTimer(host_, kAskForIcons, goesIn ? kAwayMs : 0, nullptr);
    // The directory might not have existed yet at the early subscription.
    if (!signals_[kSettingsWritten] && !options.data.empty()) QueueSettings();
    WatchUsage();
    if (options.launches) PreparePage();
    if (options.media && options.launches) media::Start(host_);
    if (options.discord && options.launches) calls::Start(host_);
    SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1));

    RunMessages(deadman_, signals_, [&](size_t which) { Signalled(which); });
    if (!leaving_) Leave(kStopped);
    media::Stop();
    return exit_;
}

void Bar::PreparePage(bool retry) {
    pages::Prepare(start_.options.data, GetDpiForWindow(pills_.empty() ? host_ : pills_.front()->Window()), retry);
}

void Bar::Clock() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    const auto& o = start_.options;
    clock_.Read(o, now, wall_clock::Needed(o) && wall_clock::Seconds());
    SetTimer(host_, kMinute, wall_clock::Delay(now, false), nullptr);
    if (clock_.samples.seconds)
        SetTimer(host_, kSecond, wall_clock::Delay(now, true), nullptr);
    else
        KillTimer(host_, kSecond);
}

LRESULT Bar::On(UINT message, WPARAM w, LPARAM l) {
    if (message == kMsgUsageChild) {
        return !l && w && w <= MAXDWORD && running_ && start_.owner && !Stopping() &&
               GetPropW(host_, kBarReadyProp) == HANDLE(UINT_PTR(GetCurrentProcessId())) &&
               WaitForSingleObject(signals_[kGuardEnded], 0) == WAIT_TIMEOUT &&
               WaitForSingleObject(signals_[kFrontEnded], 0) == WAIT_TIMEOUT && pages::UsageChild(DWORD(w));
    }
    if (leaving_) return DefWindowProcW(host_, message, w, l);
    if (message == WM_TIMER) {
        deadman_.Work(kStuckMs);
        if (Stopping()) {
            Leave(kStopped);
            return 0;
        }
    }
    if (windows_list::OnMessage(message, w, l)) {
        // Each window has a keyboard language of its own.
        if (w == HSHELL_LANGUAGE)
            system_signs::Look(system_signs::Kind::kLanguage);
        else if (w == HSHELL_WINDOWACTIVATED || w == HSHELL_RUDEAPPACTIVATED)
            system_signs::Activated();
        Gather();
        return 0;
    }
    if (message == taskbarCreated_) {
        windows_list::ExplorerIs(true);
        system_signs::Look();
        CheckPins(windows_bar::Main());
        Arrange();
        Gather();
        return 0;
    }
    switch (message) {
        case WM_TIMER:
            if (w == kSecond) {
                if (!clock_.samples.seconds) return 0;
                SYSTEMTIME now;
                GetLocalTime(&now);
                SetTimer(host_, kSecond, wall_clock::Delay(now, true), nullptr);
                if (clock_.Tick(now, start_.options.clock12))
                    for (auto& pill : pills_) pill->TickClock(clock_.time);
                return 0;
            }
            if (w == fullscreen::kTimer) {
                if (fullscreen::Take()) CheckCoverage();
                return 0;
            }
            if (w == reveal::Foreground::kTimer) {
                FollowFront(true);
                return 0;
            }
            if (w == kFolderRefresh) {
                KillTimer(host_, kFolderRefresh);
                ReloadIcons();
                return 0;
            }
            if (w == kRetryPins) {
                KillTimer(host_, kRetryPins);
                if (pinRetryMs_ && (!pinRequest_ || pinStore_.Status() == pins::Source::kUnavailable)) LoadPins(true);
                return 0;
            }
            if (w == kGather) {
                KillTimer(host_, kGather);
                gatherPending_ = false;
                Refresh();
            } else if (w == kAskForIcons) {
                KillTimer(host_, kAskForIcons);
                front::AskForIcons();
            } else if (w == kSettings) {
                KillTimer(host_, kSettings);
                settingsPending_ = false;
                SettingsMayDiffer();
            } else if (w == kRoom && roomDue_) {
                // A file notification may already be waiting for its short coalescing interval.
                if (settingsPending_) {
                    KillTimer(host_, kSettings);
                    settingsPending_ = false;
                    SettingsMayDiffer();
                }
                const auto now = GetTickCount64();
                if (roomDue_ > now && SetTimer(host_, kRoom, UINT(roomDue_ - now), nullptr)) return 0;
                CancelRoomChange();
                PutWindowsAway();
            } else if (w == kArrange) {
                KillTimer(host_, kArrange);
                arrangePending_ = false;
                const bool force = forceLayout_;
                forceLayout_ = false;
                PutWindowsAway(force);
            } else if (w == kMinute) {
                pages::ReapUsage();
                if (start_.options.launches) PreparePage(true);
                // Recheck missed shell notifications on the existing clock wake, never a polling timer.
                CheckPins(windows_bar::Main(), true);
                PutWindowsAway();
                if (leaving_) return 0;
                for (auto& pill : pills_) pill->CheckButtons(start_.options.hideSearch, false);
                Clock();
                if (start_.options.valuesUnread || start_.options.prefsUnread ||
                    (!signals_[kSettingsWritten] && !start_.options.data.empty()) ||
                    (start_.options.roaming && (!signals_[kBloomWritten] || settings::HostChanged())))
                    SettingsMayDiffer();
                if (!retryDetails_.empty()) {
                    // Rebuild from current pins, meters and windows on the next clock wake.
                    std::erase_if(asked_, [&](const auto& id) {
                        if (!retryDetails_.contains(id) || marks_.contains(id)) return false;
                        auto app = apps_.find(id);
                        return app == apps_.end() || (app->second.launch.empty() && pins::IsShortcut(app->second.path));
                    });
                    retryDetails_.clear();
                    LearnPins(true);
                }
                ReadUsage();  // a number gets old by itself
                system_signs::Look();
                Refresh();
            }
            return 0;
        case kMsgRefresh:
            if (l) announced_ = HWND(l);
            [[fallthrough]];
        case kMsgIcons:
        case kMsgBadge:
            Gather();
            return 0;
        case folder_book::kApply:
            folders_.Apply([this](unsigned generation, folder_book::Change&& change, const folder_book::Gesture* drag) {
                return CommitFolders(generation, std::move(change), drag);
            });
            return 0;
        case folder_book::kFolderChanged:
            if (w) {
                if (start_.options.launches) MessageBeep(MB_ICONWARNING);
            } else if (folders_.Active() && !SetTimer(host_, kFolderRefresh, kArrangeMs, nullptr)) {
                ReloadIcons();
            }
            Gather();
            return 0;
        case kMsgFetched: {
            std::unique_ptr<Fetched> fetched(reinterpret_cast<Fetched*>(l));
            Take(*fetched);
            return 0;
        }
        case calls::kChanged:
            Gather();
            return 0;
        case system_signs::kMsgSigns:
            if (system_signs::Take(signs_)) Gather();
            return 0;
        case media::kMsgSong: {
            if (media::Take(song_)) Gather();
            return 0;
        }
        case kMsgWindowsBar:
            if (!w) CancelRoomChange();
            windows_list::ExplorerIs(w != 0);
            CheckPins(windows_bar::Main());
            Arrange();
            Gather();
            return 0;
        case kMsgRoom:
            Arrange(false, std::clamp<UINT>(UINT(w), kArrangeMs, 250));
            return 0;
        case kMsgHandOver:
            if (!running_ || Stopping() || !IsWindow(HWND(w))) return 0;
            deadman_.Work(kStuckMs);
            front::SendIcons(HWND(w));
            if (!windows_bar::Transfer(HWND(w))) return 0;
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
            bloom::taskbar_environment::Stall();
            return 0;
        case kMsgFocus:
            if (!pills_.empty()) pills_.front()->TakeKeyboard();
            return 0;
        case WM_SETTINGCHANGE:
            for (auto& pill : pills_) pill->CheckButtons(start_.options.hideSearch);
            if (!l || !lstrcmpiW(reinterpret_cast<PCWSTR>(l), L"TraySettings")) system_signs::Look();
            if (!l || !lstrcmpiW(reinterpret_cast<PCWSTR>(l), L"intl") ||
                !lstrcmpiW(reinterpret_cast<PCWSTR>(l), L"TraySettings"))
                Clock();
            if (w == SPI_SETHIGHCONTRAST || (l && !wcscmp(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet")))
                QueueSettings();
            // Check the geometry without tearing down the current menu or drag when
            // an unrelated preference changes. Display and DPI changes still rebuild it.
            Arrange(w == SPI_SETHIGHCONTRAST || w == SPI_SETNONCLIENTMETRICS);
            Gather();
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            CancelRoomChange();
            [[fallthrough]];
        case WM_DWMCOMPOSITIONCHANGED:
            Arrange(true);
            Gather();
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_POWERSETTINGCHANGE) {
                system_signs::Look(system_signs::Kind::kBattery);
                return TRUE;
            }
            if (w == PBT_APMPOWERSTATUSCHANGE || w == PBT_APMRESUMEAUTOMATIC) QueueSettings();
            if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) Clock();
            Arrange();
            system_signs::Look();
            Gather();
            return TRUE;
        case WM_TIMECHANGE:
            Clock();
            Gather();
            return 0;
        case WM_CLOSE:
            Leave(kStopped);
            return 0;
        case WM_ENDSESSION:
            if (w) Leave(kStopped);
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

}  // namespace own::bar_session

namespace own {

int RunBar(const Start& start) {
    bar_session::Bar bar(start);
    return bar.Run();
}

HWND FindRunning() {
    return FindWindowW(kHostClass, nullptr);
}

}  // namespace own
