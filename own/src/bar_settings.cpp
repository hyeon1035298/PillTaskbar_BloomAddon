// SPDX-License-Identifier: GPL-3.0-only
#include "bar_session.h"

#include <algorithm>
#include <utility>

#include "bloom_accent.h"
#include "bloom_motion.h"
#include "calls.h"
#include "guard.h"
#include "island_position.h"
#include "local_group.h"
#include "media.h"
#include "meter.h"
#include "popups.h"
#include "settings.h"

namespace own::bar_session {

HANDLE WatchDirectory(const std::wstring& path) {
    constexpr DWORD kWritten = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE;
    HANDLE watch = FindFirstChangeNotificationW(path.c_str(), FALSE, kWritten);
    return watch == INVALID_HANDLE_VALUE ? nullptr : watch;
}

HANDLE WatchBloom() {
    const auto path = bloom::SettingsPath();
    const auto end = path.rfind(L'\\');
    return end == std::wstring::npos ? nullptr : WatchDirectory(path.substr(0, end));
}

void Bar::ConfigureFolders() {
    const auto& options = start_.options;
    if (options.folders && !options.foldersPath.empty() && !pinDirectory_.empty()) {
        const auto name = bloom::Say({L"폴더", L"Folder", L"フォルダー", L"文件夹"});
        UINT dpi = 96;
        for (const auto& pill : pills_) dpi = std::max(dpi, pill->Dpi());
        folders_.Configure(host_,
                           {pinDirectory_, options.foldersPath, name, options.runningName,
                            std::clamp(MulDiv(options.icon, int(dpi), 96), 1, 512), options.dark, options.autoRunning});
    } else
        folders_.Stop();
}

void Bar::WatchUsage() {
    const auto& options = start_.options;
    if (signals_[kUsageWritten]) FindCloseChangeNotification(std::exchange(signals_[kUsageWritten], nullptr));
    if (options.usage && !options.usageFile.empty())
        signals_[kUsageWritten] = WatchDirectory(options.usageFile.substr(0, options.usageFile.rfind(L'\\')));
}

bool Bar::Stopping() const {
    HANDLE owner = signals_[kOwnerEnded];
    return leaving_ || guard::Stopping() || (owner && WaitForSingleObject(owner, 0) != WAIT_TIMEOUT);
}

void Bar::Signalled(size_t which) {
    if (Stopping() || which == kOwnerEnded) return Leave(kStopped);
    if (which == kFrontEnded) return Leave(kFailed);
    HANDLE& signal = signals_[which];
    if (which == kPinsWritten) {
        CheckPins(windows_bar::Main());
        return;
    }
    if (which == kGuardEnded) {
        if (signal) {
            RemovePropW(host_, kBarReadyProp);
            windows_bar::Protect(&deadman_, {});
            CloseHandle(signal);
        }
        const HANDLE owner = signals_[kOwnerEnded];
        signal = guard::Start(start_.arguments, start_.deaths, start_.owner, &deadman_, owner);
        if (!signal) return Leave(Stopping() ? kStopped : kFailed);
        if (Stopping()) return Leave(kStopped);
        const HANDLE frontThread = signals_[kFrontEnded];
        if (WaitForSingleObject(frontThread, 0) != WAIT_TIMEOUT) return Leave(kFailed);
        windows_bar::Protect(&deadman_, [guardProcess = signal, frontThread, owner] {
            return !guard::Stopping() && WaitForSingleObject(guardProcess, 0) == WAIT_TIMEOUT &&
                   WaitForSingleObject(frontThread, 0) == WAIT_TIMEOUT &&
                   (!owner || WaitForSingleObject(owner, 0) == WAIT_TIMEOUT);
        });
        for (auto& pill : pills_) pill->Tell();
        if (running_) Arrange();
        return;
    }
    if (!FindNextChangeNotification(signal)) {
        FindCloseChangeNotification(signal);
        signal = nullptr;
    }
    if (which == kBloomWritten && signal && !settings::HostChanged()) return;
    if (which == kSettingsWritten || which == kBloomWritten) {
        readRetries_ = 0;
        QueueSettings();
    } else {
        ReadUsage();
        Gather();
    }
}

void Bar::QueueSettings(UINT wait) {
    if (!settingsPending_) settingsPending_ = SetTimer(host_, kSettings, wait, nullptr) != 0;
}

void Bar::SettingsMayDiffer() {
    if (Stopping() || !start_.read) return;
    if (!signals_[kSettingsWritten] && !start_.options.data.empty())
        signals_[kSettingsWritten] = WatchDirectory(start_.options.data);
    if (!signals_[kBloomWritten] && start_.options.roaming) signals_[kBloomWritten] = WatchBloom();
    if (island_position::waitingForLock) island_position::Flush(start_.options.data);
    const auto language = bloom::g_language.load();
    const auto animation = bloom::motion::g_animation.load();
    Options next = start_.read();
    // Retry short writer locks, then share the existing clock wake for unresolved reads.
    if (next.valuesUnread || next.prefsUnread || (next.roaming && settings::HostChanged())) {
        if (readRetries_ < kReadRetries) {
            ++readRetries_;
            QueueSettings(kReadAgainMs);
        }
    } else
        readRetries_ = 0;
    if (next.prefsUnread) {
        next.islandPlaces = start_.options.islandPlaces;
        next.monitorEdges = start_.options.monitorEdges;
        next.usageHidden = start_.options.usageHidden;
    }
    start_.options.prefsUnread = next.prefsUnread;
    start_.options.valuesUnread = next.valuesUnread;
    const bool languageChanged = language != bloom::g_language.load();
    if (next == start_.options && !languageChanged && animation == bloom::motion::g_animation.load()) return;
    ApplySettings(std::exchange(start_.options, std::move(next)), languageChanged);
}

void Bar::ApplySettings(const Options& before, bool languageChanged) {
    const Options& o = start_.options;
    if (before.glass != o.glass || before.see != o.see || before.cards != o.cards || before.tint != o.tint ||
        before.style != o.style || before.dark != o.dark || before.accent != o.accent)
        popups::VisitOpen(popups::kPage, nullptr, 0, [](HWND strip, HMONITOR) {
            PostMessageW(strip, popups::kAppearance, 0, 0);
            return false;
        });
    const bool foldersChanged = before.folders != o.folders || before.foldersPath != o.foldersPath;
    if (foldersChanged || before.dark != o.dark || before.icon != o.icon || before.autoRunning != o.autoRunning ||
        before.runningName != o.runningName || languageChanged)
        ConfigureFolders();
    resizeIcons_ |= before.icon != o.icon;
    if (foldersChanged) {
        // An external folder can cease to own its windows when its root changes.
        std::erase_if(apps_,
                      [](const auto& entry) { return entry.second.folder && !local_group::IsLocal(entry.first); });
        ReloadIcons();
    } else if (before.icon != o.icon || before.dark != o.dark) {
        // Draw from the cached originals throughout a resize. Fetch sharper icons once the drag settles.
        if (!SetTimer(host_, kFolderRefresh, kIconRefreshMs, nullptr)) ReloadIcons();
    }
    const bool resizeMarks = meter::MarkDips(before.usageShape) != meter::MarkDips(o.usageShape);
    if (resizeMarks) std::erase_if(asked_, [](const auto& id) { return fetch::MarkOf(id) != fetch::Mark::kNone; });
    if (before.usage != o.usage) WatchUsage();
    if (!o.usage)
        meters_.clear();
    else if (!before.usage || before.usageHidden != o.usageHidden || languageChanged || resizeMarks)
        ReadUsage();
    if (o.launches && before.media != o.media) {
        if (o.media)
            media::Start(host_);
        else {
            media::Stop(false);
            song_ = {};
        }
    }
    if (o.launches && before.discord != o.discord) {
        if (o.discord)
            calls::Start(host_);
        else
            calls::Stop(false);
    }
    system_signs::Configure(host_, o, signs_);
    if (languageChanged) system_signs::Look();
    if (before.clock != o.clock || before.clock12 != o.clock12 || wall_clock::Needed(before) != wall_clock::Needed(o))
        Clock();

    const bool edges =
        before.edge != o.edge || before.windowsEdge != o.windowsEdge || before.monitorEdges != o.monitorEdges;
    // Paint the live geometry, but keep the current visibility and reservation until the same
    // layout pass can update both. Never retain pointers to pills across a display change.
    bool reserve = before.hides != o.hides || before.followWindowsHide != o.followWindowsHide ||
                   (roomDue_ && before.height != o.height);
    Options options = o;
    options.hides = hides_;
    options.islandWritable = o.island && !pinDirectory_.empty();
    for (auto& pill : pills_) {
        Edge edge = pill->At();
        if (edges) {
            for (const auto& at : positions_)
                if (at.monitor == pill->Monitor()) edge = settings::EdgeOn(o, at.monitor, at.edge);
        }
        reserve |= pill->Configure(edge, options);
    }
    Refresh();
    if (reserve) {
        roomDue_ = GetTickCount64() + kRoomQuietMs;
        if (!SetTimer(host_, kRoom, kRoomQuietMs, nullptr)) {
            roomDue_ = 0;
            Arrange();
        }
    }
}

void Bar::CancelRoomChange() {
    if (roomDue_) KillTimer(host_, kRoom);
    roomDue_ = 0;
}

void Bar::ReadUsage() {
    if (!start_.options.usage) return;
    meters_ = usage::Read(start_.options.usageFile, usageDirection_, start_.options.usageHidden);
    std::vector<std::wstring> unknown;
    for (const usage::Meter& m : meters_)
        if (fetch::MarkOf(m.icon) != fetch::Mark::kNone && asked_.insert(m.icon).second) unknown.push_back(m.icon);
    if (!unknown.empty()) Learn(unknown, meter::MarkDips(start_.options.usageShape));
}

}  // namespace own::bar_session
