// SPDX-License-Identifier: GPL-3.0-only
#include "folder_bridge.h"

#include <objbase.h>

#include <algorithm>
#include <mutex>
#include <utility>

#include "local_group.h"

namespace own::folder_book {

namespace {
HANDLE Watch(const std::wstring& path, bool children) {
    if (!local_group::SafeDirectory(path)) return nullptr;
    const auto flags = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
                       FILE_NOTIFY_CHANGE_ATTRIBUTES;
    auto handle = FindFirstChangeNotificationW(path.c_str(), children, flags);
    return handle == INVALID_HANDLE_VALUE ? nullptr : handle;
}

// Prepare reads each folder again after copying. Keep a notification on the source
// across that read and the posted commit; do not resolve links on the UI thread.
// Watch just the inputs, not the newly created version or the editor's own replies.
class Sources {
public:
    explicit Sources(const Book& book) {
        for (const auto& folder : book.folders) {
            const auto parent = folder.view.path.substr(0, folder.view.path.rfind(L'\\'));
            if (local_group::IsLocal(folder.id)) {
                // Include the version's sole-child invariant, without watching newly staged sibling versions.
                handles_.push_back(Watch(parent, true));
            } else {
                handles_.push_back(Watch(folder.view.path, false));
                const auto pins = parent + L"\\.pins";
                if (GetFileAttributesW(pins.c_str()) != INVALID_FILE_ATTRIBUTES && pins != pins_) {
                    handles_.push_back(Watch(pins, false));
                    pins_ = pins;
                }
            }
        }
    }
    Sources(const Sources&) = delete;
    Sources& operator=(const Sources&) = delete;
    ~Sources() {
        for (const auto handle : handles_)
            if (handle) FindCloseChangeNotification(handle);
    }
    bool Current() const {
        return std::all_of(handles_.begin(), handles_.end(),
                           [](HANDLE handle) { return handle && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT; });
    }

private:
    std::vector<HANDLE> handles_;
    std::wstring pins_;
};
}  // namespace

struct Bridge::Shared {
    HWND host = nullptr;
    Options options;
    std::optional<Options> nextOptions;
    folder_mail::Exchange mail;
    HANDLE end = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE answer = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::mutex lock;
    View latest;
    std::vector<std::wstring> retired;
    struct Drag {
        unsigned generation;
        Gesture gesture;
    };
    std::optional<Drag> drag;
    struct Pending {
        unsigned generation;
        Change change;
        const Gesture* gesture;
        const folder_mail::Command* request;
        const Sources& sources;
        bool accepted = false;
    };
    Pending* pending = nullptr;  // worker's stack, used only while holding lock

    ~Shared() {
        for (auto handle : {end, wake, answer})
            if (handle) CloseHandle(handle);
    }

    bool Stopping() const { return WaitForSingleObject(end, 0) != WAIT_TIMEOUT; }

    bool Send(unsigned generation,
              Change change,
              const Sources& sources,
              const Gesture* gesture,
              const folder_mail::Command* request) {
        Pending offer{generation, std::move(change), gesture, request, sources};
        {
            std::lock_guard hold(lock);
            if (Stopping() || generation != latest.generation) return false;
            ResetEvent(answer);
            pending = &offer;
        }
        HANDLE signals[] = {end, answer};
        if (PostMessageW(host, kApply, 0, 0)) WaitForMultipleObjects(2, signals, FALSE, 2000);
        std::lock_guard hold(lock);
        pending = nullptr;
        return offer.accepted;
    }

    void Run() {
        auto current = options;
        auto inbox = Watch(folder_mail::Inbox(options.data), false);
        auto source = Watch(options.root, true);
        const auto versions = options.data + L"\\groups";
        auto local = Watch(versions, true);
        View displayed;
        Book book;
        std::wstring revision;
        std::optional<folder_mail::Command> committed;
        unsigned saved = 0;
        bool reread = false, rescan = false;
        DWORD retry = 0;
        while (!Stopping()) {
            HANDLE signals[] = {end, wake, inbox, source, local};
            DWORD count = 2;
            if (inbox) signals[count++] = inbox;
            if (source) signals[count++] = source;
            if (local) signals[count++] = local;
            // A sharing violation on state.json or a failed watch must not strand the editor.
            // The normal idle case has no timer.
            const DWORD timeout = committed || rescan ? 75 : retry ? retry : !inbox ? 1000 : INFINITE;
            const auto wait = WaitForMultipleObjects(count, signals, FALSE, timeout);
            if (wait == WAIT_FAILED || Stopping()) break;
            if (wait >= WAIT_OBJECT_0 + 2 && wait < WAIT_OBJECT_0 + count) {
                const auto signal = signals[wait - WAIT_OBJECT_0];
                auto& handle = signal == inbox ? inbox : signal == source ? source : local;
                const bool external = signal == source;
                if (signal == local) reread = true;
                if (!FindNextChangeNotification(handle)) {
                    FindCloseChangeNotification(handle);
                    handle = nullptr;
                }
                if (external) {
                    reread = true;
                    PostMessageW(host, kFolderChanged, 0, 0);
                }
            }

            if (!inbox) inbox = Watch(folder_mail::Inbox(options.data), false);
            if (!source && (source = Watch(options.root, true))) reread = true;
            if (!local && (local = Watch(versions, true))) reread = true;
            View view;
            std::vector<std::wstring> old;
            std::optional<Drag> moving;
            bool republish = false;
            {
                std::lock_guard hold(lock);
                if (nextOptions) {
                    republish = current.running != nextOptions->running ||
                                current.runningName != nextOptions->runningName || current.dark != nextOptions->dark;
                    current = std::move(*nextOptions);
                    nextOptions.reset();
                }
                view = latest;
                // The save precedes the bar's redraw. Until that view arrives a directory
                // notification can still ask Read to publish the old folder list.
                if (view.generation != displayed.generation) old.swap(retired);
                if (!committed) moving = std::exchange(drag, {});
            }
            for (const auto& id : old) local_group::Retire(options.data, id);
            if (committed && view.generation == saved) {
                if (mail.Current(options.data, *committed)) continue;
                mail.Reply(options.data, *committed, false, {});
                committed.reset();
            }
            const bool ordering =
                view.generation != displayed.generation || view.pins != displayed.pins || view.ready != displayed.ready;
            const bool refresh = revision.empty() || ordering || reread;
            rescan = false;
            bool different = ordering;
            if (refresh) {
                auto read = Read(view, &current);
                different |= read != book;
                book = std::move(read);
                reread = false;
            }
            if (republish || different || revision.empty() || view.loose != displayed.loose) {
                auto state = State(current, view, book);
                const auto next = different || revision.empty() ? folder_mail::Revision() : revision;
                state.revision = next;
                if (Stopping()) break;
                if (mail.Publish(options.data, state)) {
                    displayed = view;
                    revision = next;
                    retry = 0;
                } else {
                    if (committed) mail.Reply(options.data, *committed, false, {});
                    committed.reset();
                    revision.clear();
                    retry = retry ? std::min<DWORD>(retry * 2, 2000) : 125;
                    if (moving) PostMessageW(host, kFolderChanged, 1, 0);
                    continue;
                }
            }
            if (committed) {
                mail.Reply(options.data, *committed, saved + 1 == displayed.generation, revision);
                committed.reset();
                SetEvent(wake);
            }
            if (moving) {
                if (moving->generation == view.generation && !Stopping()) {
                    const Sources sources(book);
                    auto change = Prepare(current, view, book, moving->gesture);
                    if (!change || !Send(view.generation, std::move(*change), sources, &moving->gesture, nullptr)) {
                        reread = true;
                        PostMessageW(host, kFolderChanged, 1, 0);
                    }
                }
                SetEvent(wake);  // a simultaneous inbox notification may have been consumed
                continue;
            }
            if (Stopping()) break;
            auto cmd = mail.Next(options.data, revision);
            if (!cmd) {
                rescan = mail.Held();
                continue;
            }
            const Sources sources(book);
            auto change = Prepare(current, view, book, *cmd);
            if (change && mail.Current(options.data, *cmd) &&
                Send(view.generation, std::move(*change), sources, nullptr, &*cmd)) {
                saved = view.generation;
                committed = std::move(cmd);
            } else {
                mail.Reply(options.data, *cmd, false, {});
                reread = rescan = true;
            }
        }
        // A save can be followed by retirement before the next Show. Never acknowledge
        // unpublished state, or make the old caller wait until its five-second timeout.
        if (committed) mail.Reply(options.data, *committed, false, {});
        if (inbox) FindCloseChangeNotification(inbox);
        if (source) FindCloseChangeNotification(source);
        if (local) FindCloseChangeNotification(local);
    }

    static DWORD WINAPI Worker(void* param) {
        std::unique_ptr<std::shared_ptr<Shared>> shared(static_cast<std::shared_ptr<Shared>*>(param));
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
        (*shared)->Run();
        CoUninitialize();
        return 0;
    }
};

void Bridge::Configure(HWND host, Options options) {
    if (shared_ && shared_->options.root == options.root) {
        // Keep the inbox, its pending acknowledgement and the active drag on the same worker.
        std::lock_guard hold(shared_->lock);
        shared_->nextOptions = std::move(options);
        SetEvent(shared_->wake);
        return;
    }
    Stop();
    if (!host || options.data.empty()) return;
    auto shared = std::make_shared<Shared>();
    if (!shared->answer || !shared->wake || !shared->end) return;
    shared->host = host;
    shared->options = std::move(options);
    auto* param = new std::shared_ptr<Shared>(shared);
    thread_ = CreateThread(nullptr, 0, Shared::Worker, param, 0, nullptr);
    if (thread_)
        shared_ = std::move(shared);
    else
        delete param;
}

void Bridge::Stop() {
    if (!shared_) return;
    SetEvent(shared_->end);
    WaitForSingleObject(thread_, 300);
    CloseHandle(thread_);
    thread_ = nullptr;
    shared_.reset();
}

void Bridge::Retire(const std::wstring& id) {
    shared_->retired.push_back(id);
    SetEvent(shared_->wake);
}

void Bridge::Show(View view) {
    if (!shared_) return;
    std::lock_guard hold(shared_->lock);
    if (view == shared_->latest) return;
    shared_->latest = std::move(view);
    SetEvent(shared_->wake);
}

bool Bridge::Submit(unsigned generation, Gesture gesture) {
    if (!shared_) return false;
    std::lock_guard hold(shared_->lock);
    if (generation != shared_->latest.generation || shared_->drag || shared_->pending) return false;
    shared_->drag.emplace(generation, std::move(gesture));
    SetEvent(shared_->wake);
    return true;
}

void Bridge::Apply(const Commit& commit) {
    if (!shared_) return;
    std::lock_guard hold(shared_->lock);
    auto* pending = std::exchange(shared_->pending, nullptr);
    if (!pending) return;
    if (!shared_->Stopping() && shared_->latest.generation == pending->generation &&
        (!pending->request || shared_->mail.Current(shared_->options.data, *pending->request)) &&
        pending->sources.Current())
        pending->accepted = commit(pending->generation, std::move(pending->change), pending->gesture);
    SetEvent(shared_->answer);
}

}  // namespace own::folder_book
