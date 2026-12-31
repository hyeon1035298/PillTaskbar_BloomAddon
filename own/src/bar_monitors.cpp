// SPDX-License-Identifier: GPL-3.0-only
#include "bar_session.h"

#include <algorithm>
#include <utility>
#include <dwmapi.h>
#include <shellapi.h>

#include "fullscreen.h"
#include "guard.h"
#include "island_position.h"
#include "popups.h"
#include "settings.h"
#include "window_fill.h"

namespace own::bar_session {

// A film on one monitor can stay fullscreen when another display receives focus.
static HMONITOR CoveredBy(HWND window, bool browserIsland, bool allowExclusive) {
    if (!window || !IsWindowVisible(window) || IsIconic(window) || window == GetShellWindow()) return nullptr;
    wchar_t name[64]{};
    if (!GetClassNameW(window, name, ARRAYSIZE(name)) || !wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman") ||
        !wcscmp(name, kPillClass) || windows_bar::Is(window))
        return nullptr;
    const bool browser = !wcscmp(name, L"Chrome_WidgetWin_1") || !wcscmp(name, L"MozillaWindowClass");
    if (browser && browserIsland) return nullptr;
    const auto monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
    MONITORINFO info{sizeof(info)};
    RECT r{};
    if (!monitor || !GetMonitorInfoW(monitor, &info) || !GetWindowRect(window, &r)) return nullptr;
    if (r.left > info.rcMonitor.left || r.top > info.rcMonitor.top || r.right < info.rcMonitor.right ||
        r.bottom < info.rcMonitor.bottom)
        return nullptr;
    DWORD cloaked = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked) return nullptr;
    const auto style = static_cast<unsigned long>(GetWindowLongPtrW(window, GWL_STYLE));
    if (!window_fill::Ordinary(IsZoomed(window), style)) return monitor;
    if (!allowExclusive || browser) return nullptr;
    QUERY_USER_NOTIFICATION_STATE state{};
    return SUCCEEDED(SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN ? monitor : nullptr;
}

void Bar::CheckCoverage() {
    auto& covered = covered_;
    const bool browserIsland = hides_ && start_.options.island;
    const HWND front = GetForegroundWindow();
    DWORD pid = 0;
    const DWORD thread = front ? GetWindowThreadProcessId(front, &pid) : 0;
    const bool app = thread && pid && pid != GetCurrentProcessId() && (covered.empty() || !popups::Foreground());
    // Subscribe before reading the rectangle: a game may switch modes during activation.
    fullscreen::Follow(host_, app ? front : nullptr, pid, thread);
    const auto here = app && !covered.empty() ? MonitorFromWindow(front, MONITOR_DEFAULTTONULL) : nullptr;
    std::erase_if(covered, [&](const auto& pair) {
        if (pair.second == front && app) return pair.first != here;
        return !fullscreen::Current(pair.second) || CoveredBy(pair.second, browserIsland, false) != pair.first;
    });
    // Direct3D reports no monitor. Don't attribute another display's game to a newly focused maximized window.
    const bool allowExclusive = covered.empty() || (covered.size() == 1 && covered.contains(here));
    const auto screen = app ? CoveredBy(front, browserIsland, allowExclusive) : nullptr;
    if (screen)
        covered[screen] = front;
    else if (app && !covered.empty())
        covered.erase(MonitorFromWindow(front, MONITOR_DEFAULTTONULL));
    fullscreen::Keep(app ? front : nullptr, covered);
    for (auto& pill : pills_) pill->Stand(!covered.contains(pill->Monitor()));
}

void Bar::Arrange(bool force, UINT delay) {
    forceLayout_ |= force;
    if (!arrangePending_) arrangePending_ = SetTimer(host_, kArrange, delay, nullptr) != 0;
}

void Bar::RetryLayout(bool usable) {
    if (Stopping()) return Leave(kStopped);
    if (!usable) RemovePropW(host_, kBarReadyProp);
    const ULONGLONG now = GetTickCount64();
    if (!layoutDeadline_) layoutDeadline_ = now + kLayoutGraceMs;
    if (now >= layoutDeadline_) {
        if (!usable) return Leave(kRefused);
        // An unattached monitor has no strip. Keep the working ones and wait for
        // a display notification or the next clock update instead of polling forever.
        layoutDeadline_ = 0;
        return;
    }
    if (pills_.empty()) {
        // No healthy edge remains. Let Windows take over even during the grace period.
        windows_bar::Cover(nullptr, {});
        windows_bar::BringBack(GetCurrentProcessId());
    }
    Arrange(false, kRetryLayoutMs);
    if (!arrangePending_) Leave(kFailed);
}

void Bar::PutWindowsAway(bool force) {
    if (Stopping()) return Leave(kStopped);
    if (!running_ || WaitForSingleObject(signals_[kGuardEnded], 0) != WAIT_TIMEOUT) return;
    const HWND first = windows_bar::Main();
    CheckPins(first);
    if (!first) {
        // No Windows bar to fall back to yet. Keep the pills until TaskbarCreated or the next clock wake.
        CancelRoomChange();
        RemovePropW(host_, kBarReadyProp);
        windows_bar::Cover(nullptr, {});
        positions_.clear();
        layoutDeadline_ = 0;
        return;
    }
    bool complete;
    const auto now = windows_bar::Positions(complete);
    if (first != windows_bar::Main()) return Arrange(true);
    // Auto-hide is shared by all Windows taskbars: make their replacement windows first.
    if (now != positions_ || now.empty()) {
        CancelRoomChange();
        if (!Monitors(now, true)) return RetryLayout();
        force = false;
    }
    if (Stopping()) return Leave(kStopped);
    if (!windows_bar::PutAway(first)) return RetryLayout();
    if (Stopping()) return Leave(kStopped);
    // A crash replacement owns the restoration only after PutAway has claimed the shell.
    if (!claimed_) {
        claimed_ = true;
        guard::ReleaseOthers();
    }
    if (!Monitors(now, force)) return RetryLayout();
    if (Stopping()) return Leave(kStopped);
    // A missing edge gets its Windows reveal line back; healthy monitors retain their pills and reservations.
    const bool covered = windows_bar::Cover(host_, positions_) && positions_ == now;
    for (auto& pill : pills_) {
        if (Stopping()) return Leave(kStopped);
        // A refused registration adds one removal and a second registration before placement.
        deadman_.Work(kStuckMs + 2 * kForwardMs);
        if (!roomDue_ && !pill->KeepRoom()) return RetryLayout();
    }
    if (!covered) return RetryLayout();
    if (!complete)
        RetryLayout(true);
    else
        layoutDeadline_ = 0;
    // The window takes a stop from the start. Only a guarded bar that took over
    // the usable edges may tell its owner it is ready, even on a later layout.
    if (start_.owner && !GetPropW(host_, kBarReadyProp)) {
        if (Stopping()) return Leave(kStopped);
        if (first != windows_bar::Main()) return Arrange(true);
        if (WaitForSingleObject(signals_[kGuardEnded], 0) != WAIT_TIMEOUT) return;
        if (WaitForSingleObject(signals_[kFrontEnded], 0) != WAIT_TIMEOUT) return Leave(kFailed);
        if (!SetPropW(host_, kBarReadyProp, HANDLE(UINT_PTR(GetCurrentProcessId())))) return Leave(kFailed);
    }
}

void Bar::Leave(int code) {
    if (leaving_) return;
    leaving_ = true;
    CancelRoomChange();
    island_position::Flush(start_.options.data);
    folders_.Stop();
    RemovePropW(host_, kBarReadyProp);
    exit_ = code;
    guard::Leave(code);
    windows_bar::Protect(&deadman_, {});
    windows_bar::Cover(nullptr, {});
    deadman_.Work(kStuckMs);
    if (signals_[kFrontEnded]) front::Stop(std::exchange(signals_[kFrontEnded], nullptr));
    windows_list::Unwatch();
    if (code != kHandedOver && !windows_bar::BringBack(GetCurrentProcessId())) exit_ = kFailed;
    PostQuitMessage(exit_);
}

bool Bar::Monitors(const std::vector<windows_bar::Position>& positions, bool force) {
    const bool hides =
        roomDue_ ? hides_ : start_.options.hides || (start_.options.followWindowsHide && windows_bar::UserHides());
    if (!force && positions == positions_ && hides_ == hides && !pills_.empty() &&
        std::all_of(pills_.begin(), pills_.end(), [](const auto& pill) { return pill->HasFrame(); }))
        return true;
    Options options = start_.options;
    options.hides = hides;
    options.islandWritable = options.island && !PinDirectory(start_).empty();
    const auto gone = [&](const auto& pill) {
        return std::none_of(positions.begin(), positions.end(),
                            [&](auto& at) { return at.monitor == pill->Monitor(); });
    };
    const bool removed = std::any_of(pills_.begin(), pills_.end(), gone);
    if (removed)
        for (auto& pill : pills_) pill->AnchorMoved();
    std::erase_if(pills_, [&](auto& p) { return gone(p) || !IsWindow(p->Window()); });
    for (const auto& position : positions) {
        if (Stopping()) return false;
        deadman_.Work(kStuckMs);
        const HMONITOR m = position.monitor;
        auto at = std::find_if(pills_.begin(), pills_.end(), [&](auto& p) { return p->Monitor() == m; });
        const Edge edge = settings::EdgeOn(options, m, position.edge);
        if (at == pills_.end()) {
            auto pill = std::make_unique<Pill>(made_++, m, edge, options);
            if (pill->HasFrame()) pills_.push_back(std::move(pill));
        } else {
            auto& pill = *at;
            if (pill->At() != edge || hides_ != hides) pill->Configure(edge, options);
            if (force || !pill->HasFrame()) pill->Follow();
        }
    }
    std::erase_if(pills_, [](const auto& pill) { return !pill->HasFrame(); });
    // A monitor still waiting for its first frame does not change the set of live anchors.
    if (!removed && !positions_.empty() && pills_.size() != positions_.size())
        for (auto& pill : pills_) pill->AnchorMoved();
    positions_ = positions;
    std::erase_if(positions_, [&](const auto& at) {
        return std::none_of(pills_.begin(), pills_.end(), [&](auto& p) { return p->Monitor() == at.monitor; });
    });
    hides_ = options.hides;
    Gather();
    return !pills_.empty();
}

}  // namespace own::bar_session
