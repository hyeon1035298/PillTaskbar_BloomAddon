// SPDX-License-Identifier: GPL-3.0-only
#include "bar_session.h"

#include <algorithm>
#include <utility>
#include <shellapi.h>

#include "folder_pins.h"
#include "local_group.h"
#include "process.h"

namespace own::bar_session {

// A simulated desktop or command-line seed must never update the installed taskbar's data by default.
std::wstring PinDirectory(const Start& start) {
    if (start.options.launches && start.pinned.empty() && pins::Same(DesktopName(), kDesktop))
        return start.options.data;
    int count = 0;
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &count);
    bool isolated = false;
    for (int i = 1; args && i + 1 < count; ++i)
        if (std::wstring_view(args[i]) == L"--data" && args[i + 1][0]) isolated = true;
    LocalFree(args);
    return isolated ? start.options.data : L"";
}

void Bar::RetryPins(UINT limit) {
    pinRetryMs_ = pinRetryMs_ ? std::min(pinRetryMs_ * 2, limit) : kPinRetryMs;
    SetTimer(host_, kRetryPins, pinRetryMs_, nullptr);
}

void Bar::StopFollowing() {
    signals_[kPinsWritten] = nullptr;
    pinWatch_.Stop();
    pinRequest_ = 0;
}

bool Bar::CheckPins(HWND bar, bool reconnect) {
    if (!pinWatch_.Changed(bar, reconnect)) return false;
    signals_[kPinsWritten] = pinWatch_.Signal();
    ++generation_;  // invalidate menus, drags and any outstanding answer before the debounce
    if (order_.custom && pinRead_ == PinRead::kReady) {
        StopFollowing();  // a raced explicit restore must leave the local file alone
    } else {
        pinRead_ = PinRead::kPending;
        if (pinWatch_.Present())
            RetryPins(kPinRetryMs);
        else
            KillTimer(host_, kRetryPins);
    }
    Gather();
    return true;
}

void Bar::LoadPins(bool retry) {
    if (!retry) pinDirectory_ = PinDirectory(start_);
    auto saved = pinStore_.Read(pinDirectory_);
    if (pinStore_.Status() == pins::Source::kUnavailable) {
        RetryPins();
        if (retry) return;  // keep the display; don't ask Windows for the same list on every retry
    }
    ++generation_;  // ignore a Windows fallback still in flight when the file became readable
    if (!saved.custom && start_.pinned.empty()) {
        // Retrying a failed enumeration must not take the first-pin action away while the reader runs.
        if (pinRead_ != PinRead::kIncomplete) pinRead_ = PinRead::kPending;
        Gather();
        return Learn({}, start_.options.icon);
    }
    StopFollowing();
    if (pinStore_.Status() != pins::Source::kUnavailable) pinRetryMs_ = 0;
    pinRead_ = PinRead::kReady;
    unverified_.clear();
    if (saved.custom) {
        for (size_t i = order_.pinned; i < order_.items.size(); ++i) {
            auto& running = order_.items[i];
            if (saved.Find(running.id) == saved.items.size()) saved.items.push_back(std::move(running));
        }
        order_ = std::move(saved);
    } else {
        order_.Seed(start_.pinned);
    }
    LearnPins();
    Gather();
}

void Bar::ReloadIcons() {
    // Keep the previous images until their replacements arrive. Refresh asks about open windows, and
    // an app that was closed during the resize needs a new image the next time it opens too.
    const bool all = std::exchange(resizeIcons_, false);
    if (all) std::erase_if(asked_, [](const auto& id) { return fetch::MarkOf(id) == fetch::Mark::kNone; });
    LearnPins();
    if (all) Gather();
}

void Bar::LearnPins(bool missingOnly) {
    std::vector<std::wstring> questions;
    for (size_t i = 0; i < order_.pinned; ++i) {
        const auto& pin = order_.items[i];
        if (!asked_.insert(pin.id).second && missingOnly) {
            auto it = detailRequests_.find(pin.id);
            if (it == detailRequests_.end() || !it->second.retry) continue;
        }
        questions.push_back(pin.path.empty() ? pin.id : pin.id + fetch::kProgram + pin.path);
    }
    if (!questions.empty()) Learn(questions, start_.options.icon);
}

bool Bar::CanStartLocal() const {
    // Even an explicit "follow Windows" file is an existing choice, not an empty local list.
    return pinRead_ == PinRead::kIncomplete && pinStore_.Status() == pins::Source::kMissing && !pinDirectory_.empty() &&
           !order_.custom && !order_.pinned;
}

bool Bar::Use(pins::Order next, bool save) {
    // A button-up or folder commit can run while the change signal is still waiting for dispatch.
    if (pinWatch_.Active() && CheckPins(windows_bar::Main())) return false;
    if (save && !pinDirectory_.empty() && !pinStore_.Save(pinDirectory_, next)) {
        if (order_.custom) StopFollowing();
        if (pinStore_.Status() == pins::Source::kUnavailable) RetryPins();
        if (start_.options.launches) MessageBeep(MB_ICONWARNING);
        Gather();
        return false;
    }
    if (save) {
        if (next.custom || !start_.pinned.empty()) StopFollowing();
        ++generation_;  // a late Windows enumeration cannot undo a direct edit
        pinRead_ = PinRead::kReady;
        unverified_.clear();
        pinRetryMs_ = 0;
        KillTimer(host_, kRetryPins);
    }
    if (!next.custom && pinWatch_.Active()) {
        // A retired pin may still be running. Ask for the window's own details instead
        // of keeping the pin's shortcut, folder members or an outstanding lookup.
        for (size_t i = 0; i < order_.pinned; ++i) {
            const auto& id = order_.items[i].id;
            if (next.Find(id) < next.pinned) continue;
            apps_.extract(id);
            asked_.extract(id);
            detailRequests_.extract(id);
            retryDetails_.extract(id);
        }
    }
    order_ = std::move(next);
    Gather();
    return true;
}

void Bar::Change(pins::Action action, const std::wstring& id, const std::wstring& to) {
    const bool save = action != pins::Action::kMove || order_.Find(id) < order_.pinned;
    const bool firstPin = action == pins::Action::kPin && CanStartLocal();
    if (save && (!pinStore_.Editable() || (pinRead_ != PinRead::kReady && !firstPin))) {
        if (start_.options.launches) MessageBeep(MB_ICONWARNING);
        return Gather();  // undo a drag preview even when the order cannot be committed
    }
    // Keyboard and ordinary drag/unpin commands must use the same checked folder snapshot as the popup.
    if ((action == pins::Action::kMove || action == pins::Action::kUnpin) &&
        (folder_windows::HasPrefix(id, folder_windows::kFolderId) ||
         folder_windows::HasPrefix(to, folder_windows::kFolderId))) {
        using folder_book::Action;
        const auto edit = action == pins::Action::kMove ? Action::kMove : Action::kUnpin;
        if (!folders_.Submit(generation_, {edit, id, to})) Gather();
        return;
    }
    pins::Order next = order_;
    if (action == pins::Action::kRestore) {
        if (!next.custom) return;
        if (start_.pinned.empty()) return Learn({}, start_.options.icon);
        next.Seed(start_.pinned);
        if (!Use(std::move(next), true)) return;
        std::vector<std::wstring> ids;
        for (size_t i = 0; i < order_.pinned; ++i) ids.push_back(order_.items[i].id);
        if (!ids.empty()) Learn(ids, start_.options.icon);
        return;
    }
    if (next.Change(action, id, to))
        Use(std::move(next), save);
    else
        Gather();
}

const pins::Entry* Bar::Known(const AppWindow& window, const std::vector<AppWindow>&) const {
    const size_t exact = order_.Find(window.app);
    if (exact < order_.pinned) return &order_.items[exact];
    const auto* cached = exact < order_.items.size() ? &order_.items[exact] : nullptr;
    const auto key = identity::WindowKey(window.app, window.path);
    if (key.empty() || folder_windows::HasPrefix(key, folder_windows::kFolderId)) return cached;
    const bool path = identity::Program(key);
    const pins::Entry* link = nullptr;
    const pins::Entry* folder = nullptr;
    const pins::Entry* program = nullptr;
    bool ambiguous = false;
    for (size_t i = 0; i < order_.pinned; ++i) {
        const auto& pin = order_.items[i];
        auto found = apps_.find(pin.id);
        const App* app = found == apps_.end() ? nullptr : &found->second;
        if (app && app->folder) {
            if (!folder && running::Holds(*app, key)) folder = &pin;
            continue;
        }
        // A drive path and its known-folder spelling are the same explicit pin.
        if ((path || key != window.app || pin.id.contains(L':')) && pins::Same(identity::Key(pin.id), key)) return &pin;
        if (app && !app->members.empty()) {
            if (!link && running::Holds(*app, key)) link = &pin;
            continue;
        }
        // A path can identify an unnamed window, never a named profile, PWA or packaged app.
        if (path && !pin.id.contains(L'!') && (pins::Same(pin.path, key) || (app && pins::Same(app->path, key)))) {
            ambiguous |= program != nullptr;
            program = &pin;
        }
    }
    // An extracted shortcut is still on disk in its original folder. Only a live pin outranks that folder.
    if (link) return link;
    if (program && !ambiguous) return program;
    return folder ? folder : cached;
}

void Bar::FolderState(Shown& view, bool editable) {
    if (!folders_.Active()) return;
    folder_book::View snapshot{.generation = generation_, .ready = editable};
    view.dropAt = [this](POINT screen) {
        for (const auto& pill : pills_) {
            auto hit = pill->DropAt(screen);
            if (!hit.id.empty()) return hit;
        }
        return folder_drag::Destination{};
    };
    view.receive = [this](const std::wstring& folder) {
        for (const auto& pill : pills_) pill->Receive(folder);
    };
    // Unknown taskbar buttons are display hints only. Neither the editor nor a drag may
    // promote that list to the user's saved order while Windows is still answering.
    if (editable) {
        for (const auto& button : view.buttons) {
            const App& app = button.app;
            if (!button.pinned &&
                (button.windows.empty() || !start_.options.autoRunning ||
                 identity::WindowKey(button.windows.front().app, button.windows.front().path).empty()))
                continue;
            auto& cards = button.pinned ? snapshot.pins : snapshot.loose;
            const auto i = order_.Find(app.id);
            const auto& path = app.folder || i == order_.items.size() || order_.items[i].path.empty()
                                   ? app.path
                                   : order_.items[i].path;
            cards.push_back({app.id, app.name, path, app.launch, app.members, app.folder,
                             button.pinned ? std::wstring() : button.windows.front().path});
        }
        view.editFolder = [this, generation = generation_](folder_book::Gesture gesture) {
            if (generation != generation_ || !pinStore_.Editable() || pinRead_ != PinRead::kReady ||
                !folders_.Submit(generation, std::move(gesture))) {
                if (start_.options.launches) MessageBeep(MB_ICONWARNING);
                Gather();
            }
        };
    }
    folders_.Show(std::move(snapshot));
}

bool Bar::CommitFolders(unsigned generation, folder_book::Change&& change, const folder_book::Gesture* drag) {
    if (generation != generation_ || !pinStore_.Editable() || pinRead_ != PinRead::kReady || Stopping()) return false;
    if (drag && drag->arrival) {
        const auto windows = windows_list::Read();
        if (std::none_of(windows.begin(), windows.end(), [&](const AppWindow& w) {
                return w.handle == drag->window && w.process == drag->process && w.arrival == drag->arrival &&
                       pins::Same(w.app, drag->from) && IsWindow(w.handle);
            }))
            return false;
    }
    pins::Order next;
    next.items = std::move(change.order);
    next.pinned = next.items.size();
    next.custom = true;
    // A folder card carries its directory, not the original pin's optional fallback.
    for (auto& pin : next.items) {
        if (!folder_windows::HasPrefix(pin.id, folder_windows::kFolderId)) continue;
        const auto old = order_.Find(pin.id);
        if (old < order_.pinned) pin = order_.items[old];
    }
    // Windows can open or close while a shortcut is read. Only replace the pinned prefix.
    for (size_t i = order_.pinned; i < order_.items.size(); ++i) {
        const auto& entry = order_.items[i];
        if (next.Find(entry.id) == next.items.size()) next.items.push_back(entry);
    }
    if (!Use(std::move(next), true)) return false;
    if (!pinDirectory_.empty()) {
        for (const auto& id : change.replaced)
            if (!local_group::Referenced(pinDirectory_, id, order_)) folders_.Retire(id);
    }
    std::vector<std::wstring> pictures;
    for (auto& app : change.details) {
        if (!app.size) pictures.push_back(app.id);
        asked_.insert(app.id);
        apps_[app.id] = std::move(app);
    }
    if (!pictures.empty()) Learn(pictures, start_.options.icon);
    return true;
}

void Bar::Learn(const std::vector<std::wstring>& ids, int dips) {
    if (ids.empty() && pinRequest_) return;  // a retry or repeated restore can share the current reader
    UINT dpi = 96;
    for (const auto& pill : pills_) dpi = std::max(dpi, pill->Dpi());
    const unsigned order = ids.empty() ? ++generation_ : 0;
    const auto serial = ++fetchSerial_;
    const std::wstring folders = start_.options.folders ? start_.options.foldersPath : L"";
    const int size = std::clamp(MulDiv(dips, int(dpi), 96), 1, 512);
    auto submit = [&](const std::vector<std::wstring>& request) {
        auto result = [host = host_, order, serial, batch = request](std::vector<App> apps,
                                                                     fetch::Source source) mutable {
            auto* fetched = new Fetched{std::move(apps), order, source, serial};
            if (source == fetch::Source::kIncomplete) fetched->missed = std::move(batch);
            if (!PostMessageW(host, kMsgFetched, 0, LPARAM(fetched))) delete fetched;
        };
        fetch::Start(size, folders, request, std::move(result));
    };
    if (ids.empty()) {
        if (!pinWatch_.Active()) {
            const bool live = start_.options.launches && pins::Same(DesktopName(), kDesktop);
            signals_[kPinsWritten] = pinWatch_.Start(windows_bar::Main(), live);
        }
        if (!pinWatch_.Present()) {
            if (order_.custom) StopFollowing();
            return Gather();
        }
        pinRequest_ = order;
        return submit(ids);
    }
    // Leave room for the executable and folders in CreateProcess's 32K command line.
    constexpr size_t kBatch = 24000;
    size_t used = 0;
    std::vector<std::wstring> batch;
    const auto groups = pinDirectory_ + L"\\groups\\";
    for (const auto& question : ids) {
        std::wstring id = question;
        detailRequests_[id.substr(0, id.find(fetch::kProgram))] = {serial, false};
        if (local_group::IsLocal(id) && !pinDirectory_.empty())
            id += (start_.options.dark ? L"|D|" : L"|L|") + pinDirectory_;
        else if (!pinDirectory_.empty() && folder_windows::HasPrefix(id, groups))
            id = id.substr(0, id.find(fetch::kProgram)) + L"|P|" + pinDirectory_;
        if (!batch.empty() && used + id.size() + 3 > kBatch) {
            submit(batch);
            batch.clear();
            used = 0;
        }
        used += id.size() + 3;
        batch.push_back(id);
    }
    submit(batch);
}

void Bar::Take(Fetched& fetched) {
    // A Windows order also carries details, but its IDs are unknown until it returns.
    // A later request for one folder must not suppress other folders in the same batch.
    auto current = [&](const std::wstring& id, bool retry) {
        auto it = detailRequests_.find(id);
        if (!fetched.order && (it == detailRequests_.end() || it->second.serial != fetched.serial)) return false;
        if (!folder_windows::HasPrefix(id, folder_windows::kFolderId)) {
            // A verified pin takes precedence over an overlapping running-window lookup.
            if (it != detailRequests_.end()) detailRequests_.extract(it);
            return true;
        }
        auto& request = detailRequests_[id];
        if (request.serial > fetched.serial) return false;
        request = {fetched.serial, retry};
        if (!retry) retryDetails_.extract(id);
        return true;
    };
    if (fetched.order) {
        if (fetched.order != pinRequest_) return;
        pinRequest_ = 0;
        if (CheckPins(windows_bar::Main())) return;
        if (fetched.order != generation_) {
            // Changes during a slow read need just one successor, never a second concurrent reader.
            if (pinWatch_.Present()) RetryPins(kPinRetryMs);
            return;
        }
        const bool restore = pinRead_ == PinRead::kReady && order_.custom;
        pins::Order next;
        bool confirmed = fetched.source == fetch::Source::kWindowsPins;
        if (confirmed) {
            std::vector<std::wstring> ids;
            for (const auto& a : fetched.apps) ids.push_back(a.id);
            next = order_;
            next.Seed(ids);
            confirmed = next.pinned == ids.size();  // never commit an order that lost an invalid or duplicate ID
        }
        if (!confirmed) {
            // A failed explicit restore must not replace the custom file now or via a delayed retry.
            if (restore) {
                StopFollowing();
                if (start_.options.launches) MessageBeep(MB_ICONWARNING);
                return Gather();
            }
            pinRead_ = verifiedPins_ ? PinRead::kPending : PinRead::kIncomplete;
            if (!verifiedPins_ && fetched.source == fetch::Source::kVisibleButtons && !order_.custom &&
                !order_.pinned) {
                std::set<std::wstring, pins::Less> seen;
                unverified_.clear();
                for (auto& app : fetched.apps)
                    if (pins::ValidId(app.id) && seen.insert(app.id).second) unverified_.push_back(std::move(app));
            }
            // A locked file has its own pending retry. Re-read the file before retrying Windows too.
            if (pinStore_.Status() != pins::Source::kUnavailable) RetryPins(kMaxWindowsRetryMs);
            return Gather();
        }
        if (!Use(std::move(next), restore)) return;
        verifiedPins_ = true;
        pinRead_ = PinRead::kReady;
        unverified_.clear();
        if (pinStore_.Status() != pins::Source::kUnavailable) pinRetryMs_ = 0;
    } else if (fetched.source == fetch::Source::kIncomplete) {
        // Starting a reader can fail immediately. Never resubmit a failed batch on this same refresh.
        for (const auto& question : fetched.missed) {
            const auto id = question.substr(0, question.find(fetch::kProgram));
            if (current(id, true) && (fetch::MarkOf(question) == fetch::Mark::kNone || ++markFailures_[question] <= 3))
                retryDetails_.insert(id);
        }
        return;
    }
    for (App& a : fetched.apps) {
        if (!current(a.id, a.folderMiss == FolderMiss::kRetry)) continue;
        asked_.insert(a.id);
        if (a.folderMiss == FolderMiss::kRetry) {
            retryDetails_.insert(a.id);
            continue;
        }
        if (a.folderMiss == FolderMiss::kAbsent) {
            apps_.extract(a.id);  // keep the pin for restoration, but release its windows on every display
            continue;
        }
        if (fetch::MarkOf(a.id) != fetch::Mark::kNone) {
            // A completed reader can still miss a file while it is being replaced. Retry on the next clock wake.
            if (a.size)
                marks_[a.id] = std::move(a);
            else if (++markFailures_[a.id] <= 3)
                retryDetails_.insert(a.id);
            continue;
        }
        const size_t at = order_.Find(a.id);
        // A late window lookup must not replace a saved shortcut, even before its details
        // arrive. Only a new pin list may select a different address for the same group.
        const auto& address = a.launch.empty() ? a.path : a.launch;
        if (!fetched.order && at < order_.pinned && !a.folder) {
            const auto& pin = order_.items[at];
            const auto& expected = pins::IsShortcut(pin.id) ? pin.id : pin.path;
            if ((pins::IsShortcut(expected) || pins::IsShortcut(address)) && !pins::Same(expected, address)) continue;
        }
        auto& known = apps_[a.id];
        const bool missingLink = !a.folder && a.launch.empty() && pins::IsShortcut(a.path);
        if (!fetched.order &&
            ((known.folder && !a.folder) ||
             (at >= order_.pinned && pins::IsShortcut(known.launch) && !pins::Same(known.launch, address)) ||
             (!known.launch.empty() && a.launch.empty() && !missingLink)))
            continue;
        if (missingLink && at < order_.pinned) retryDetails_.insert(a.id);
        if (pins::IsShortcut(a.launch)) retryDetails_.extract(a.id);
        if (at < order_.items.size() && !a.folder) {
            auto& path = order_.items[at].path;
            if (pins::Program(a.launch))
                path = a.launch;
            else if (pins::Program(a.path))
                path = a.path;
        }
        known = std::move(a);
    }
    if (!fetched.order) Refresh();
}

}  // namespace own::bar_session
