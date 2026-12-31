// SPDX-License-Identifier: GPL-3.0-only
#include "bar_session.h"

#include <algorithm>
#include <utility>

#include "calls.h"
#include "folder_pins.h"

namespace own::bar_session {

static HICON IconOf(HWND window) {
    DWORD_PTR icon = 0;
    SendMessageTimeoutW(window, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &icon);
    if (!icon) icon = DWORD_PTR(GetClassLongPtrW(window, GCLP_HICON));
    return HICON(icon);
}

void Bar::Gather() {
    // Coalesce the next frame, not the end of a burst: progress can change on every message.
    if (!gatherPending_) gatherPending_ = SetTimer(host_, kGather, kGatherMs, nullptr) != 0;
}

void Bar::Refresh() {
    const std::vector<AppWindow> windows = windows_list::Read();
    const std::map<HWND, Badge> badges = front::Badges();
    for (const auto& [window, badge] : badges)
        if (!IsWindowVisible(window)) front::Hide(window);

    std::vector<std::wstring> unknown;
    std::map<std::wstring, Button, pins::Less> buttons;
    for (const AppWindow& w : windows) {
        auto badge = badges.find(w.handle);
        if (badge != badges.end() && badge->second.noTab) continue;
        const auto* app = Known(w, windows);
        const std::wstring id = app ? app->id : w.app.empty() ? L"|" + std::to_wstring(UINT_PTR(w.handle)) : w.app;
        // Packaged apps may run in a shared frame host. Starting that executable alone is not a fallback.
        const bool packaged = !pins::PathId(id) && id.find(L'!') != id.npos;
        if (!app && order_.Find(id) == order_.items.size()) order_.items.push_back({id, packaged ? L"" : w.path});
        if (pins::ValidId(id) && asked_.insert(id).second)
            unknown.push_back(!packaged && pins::Program(w.path) ? id + fetch::kProgram + w.path : id);
        Button& b = buttons[id];
        b.windows.push_back(w);
        b.badges.push_back(badge != badges.end() ? badge->second : Badge{});
    }
    // One that is not pinned goes with its last window.
    auto& entries = order_.items;
    auto live = std::remove_if(entries.begin() + order_.pinned, entries.end(),
                               [&](const auto& item) { return !buttons.contains(item.id); });
    entries.resize(size_t(live - entries.begin()));

    Shown all;
    const bool editable = pinStore_.Editable() && pinRead_ == PinRead::kReady;
    const bool firstPin = CanStartLocal();
    all.customPins = order_.custom && editable;
    // Repeated failed reads share the same menu ticket context, but a recovered list must invalidate it.
    all.pinGeneration = firstPin ? 0 : generation_;
    if (editable) {
        all.extract = [this, generation = generation_](const std::wstring& id, const std::vector<std::wstring>& paths,
                                                       bool ungroup) {
            if (generation != generation_ || !pinStore_.Editable() || pinRead_ != PinRead::kReady) return Gather();
            pins::Order next = order_;
            if (!folder_pins::Extract(next, id, paths, ungroup)) {
                if (start_.options.launches) MessageBeep(MB_ICONWARNING);
                return;
            }
            if (Use(std::move(next), true)) Learn(paths, start_.options.icon);
        };
    }
    all.change = [this, editable, generation = generation_](pins::Action action, const std::wstring& id,
                                                            const std::wstring& to) {
        // A release on the old fallback can arrive before the recovered order has been drawn.
        if (generation != generation_ || (!editable && pinStore_.Editable() && pinRead_ == PinRead::kReady))
            return Gather();
        Change(action, id, to);
    };
    // Once seen running, the button must disappear with its last window unless Windows confirms it as a pin.
    std::erase_if(unverified_, [&](const App& app) { return buttons.contains(app.id); });
    for (const auto& app : unverified_) all.buttons.push_back({.app = app});
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& id = entries[i].id;
        Button b = std::move(buttons[id]);
        if (auto app = apps_.find(id); app != apps_.end()) b.app = app->second;
        b.app.id = id;
        b.pinned = i < order_.pinned;
        if (!b.app.folder && id.find(L'!') == id.npos && entries[i].path.empty() && !b.windows.empty() &&
            pins::Program(b.windows.front().path))
            entries[i].path = b.windows.front().path;
        b.canPin = (editable || firstPin) && !b.windows.empty() && !b.app.folder && pins::ValidId(id) &&
                   (pins::Program(entries[i].path) || !b.app.launch.empty());
        if (!b.app.size && !b.windows.empty()) b.icon = IconOf(b.windows.front().handle);
        all.buttons.push_back(std::move(b));
    }
    FolderState(all, editable);
    all.overBar = [this](POINT at) {
        return std::any_of(pills_.begin(), pills_.end(), [at](const auto& pill) { return pill->OverBar(at); });
    };
    all.meters = meters_;
    all.flipUsage = [this] {
        usageDirection_.flip = !usageDirection_.flip;
        ReadUsage();
        Gather();
    };
    all.marks = marks_;
    all.signs = signs_;
    all.tray = front::Icons();
    all.clock = clock_.time;
    all.date = clock_.date;
    all.day = clock_.day;
    all.clockRoom = clock_.samples;
    all.song = song_;
    all.call = calls::Current();
    CheckCoverage();
    const auto& options = start_.options;
    const bool local = options.thisMonitor && pills_.size() > 1;
    auto group = [&](Shown& view) {
        if (!options.folders || options.foldersPath.empty() || (!verifiedPins_ && pinRead_ == PinRead::kPending))
            return;
        running::Collect(view.buttons, options.runningName, options.autoRunning, pinRead_ == PinRead::kIncomplete);
    };
    if (!local) group(all);
    for (auto& pill : pills_) {
        if (local) {
            auto here = OnDisplay(all, pill->Monitor());
            group(here);
            pill->Show(here);
        } else {
            pill->Show(all);
        }
    }
    FollowFront();
    if (!unknown.empty()) Learn(unknown, start_.options.icon);
}

void Bar::FollowFront(bool tick) {
    HWND named = std::exchange(announced_, nullptr);
    if (!hides_ && !frontDelay_) return;
    if (!hides_) foreground_ = {};
    const UINT delay =
        hides_ ? foreground_.Update(GetForegroundWindow(), named, start_.options.keepHiddenForBloom, tick) : 0;
    if (delay != frontDelay_) {
        KillTimer(host_, reveal::Foreground::kTimer);
        frontDelay_ = delay && SetTimer(host_, reveal::Foreground::kTimer, delay, nullptr) ? delay : 0;
    }
    HMONITOR monitor = frontDelay_ ? foreground_.Monitor() : nullptr;
    if (monitor && std::none_of(pills_.begin(), pills_.end(), [&](auto& p) { return p->Monitor() == monitor; }))
        monitor = MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
    for (auto& pill : pills_) pill->HoldForFront(monitor == pill->Monitor() && foreground_.Holds(monitor, pill->At()));
}

Shown Bar::OnDisplay(Shown local, HMONITOR monitor) const {
    // The display-only prefix has no windows to filter.
    const auto from = std::find_if(local.buttons.begin(), local.buttons.end(),
                                   [](const Button& b) { return b.pinned || !b.windows.empty(); });
    for (auto& b : local.buttons) {
        size_t kept = 0;
        for (size_t i = 0; i < b.windows.size(); ++i) {
            const auto screen = b.windows[i].monitor;
            // Keep windows on screens without a bar reachable.
            const auto onOther = [screen](const auto& p) { return p->Monitor() == screen; };
            if (screen && screen != monitor && std::any_of(pills_.begin(), pills_.end(), onOther)) continue;
            if (kept != i) {
                b.windows[kept] = std::move(b.windows[i]);
                b.badges[kept] = std::move(b.badges[i]);
            }
            ++kept;
        }
        b.windows.resize(kept);
        b.badges.resize(kept);
    }
    const auto live =
        std::remove_if(from, local.buttons.end(), [](const Button& b) { return !b.pinned && b.windows.empty(); });
    local.buttons.resize(size_t(live - local.buttons.begin()));
    return local;
}

}  // namespace own::bar_session
