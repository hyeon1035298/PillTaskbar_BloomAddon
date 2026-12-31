// SPDX-License-Identifier: GPL-3.0-only
// The names, pictures and app keys of the bar's folders, read while the spare waits for its press. The first shell read
// in a new process is most of what a folder costs to open. A press takes only what still matches the files it was read
// from and reads the rest itself, so a spare that has waited for days shows nothing old.
#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <mutex>

#include "../../host/json.h"
#include "../src/file.h"

namespace pages {

// What something read from the shell depends on.
struct Origin {
    std::vector<std::pair<std::wstring, ULONGLONG>> files;  // and when each was written
    ULONGLONG packages = 0;                                 // for an app without a program file of its own
    DWORD theme = Theme();
    bool checkable = true;  // otherwise read anew at every press, as a file on a network or removable drive is

    void File(const std::wstring& path) {
        const bool local = Local(path);
        checkable = checkable && local;
        if (local) files.emplace_back(path, Written(path));
    }

    bool Same() const {
        return checkable && theme == Theme() && (!packages || packages == Packages()) &&
               std::ranges::all_of(files, [](const auto& file) { return Written(file.first) == file.second; });
    }

    static bool Local(const std::wstring& path) {
        return own::identity::DrivePath(path) && GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_FIXED;
    }

    static Origin Of(const std::wstring& path) {
        Origin from;
        from.File(path);
        auto link = folders::IsShortcut(path) ? folders::LoadShellLink(path) : nullptr;
        if (!link) return from;
        wchar_t text[MAX_PATH]{}, icon[MAX_PATH]{};
        int index = 0;
        if (link->GetPath(text, MAX_PATH, nullptr, 0) == S_OK && *text)
            from.File(text);
        else
            from.packages = Packages();
        if (SUCCEEDED(link->GetIconLocation(text, MAX_PATH, &index)) && *text &&
            ExpandEnvironmentStringsW(text, icon, MAX_PATH))
            from.File(icon);
        return from;
    }

    static ULONGLONG Written(const std::wstring& path) {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) ? host::ToTicks(info.ftLastWriteTime)
                                                                                : 0;
    }

    // Installing, updating or removing any packaged app changes this key.
    static ULONGLONG Packages() {
        constexpr wchar_t kPackages[] =
            L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\"
            L"Repository\\Packages";
        HKEY key = nullptr;
        FILETIME written{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kPackages, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return 1;
        RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                         &written);
        RegCloseKey(key);
        return host::ToTicks(written) | 1;
    }

    // A packaged app can have a picture for each theme.
    static DWORD Theme() {
        DWORD theme = 0;
        for (PCWSTR name : {L"AppsUseLightTheme", L"SystemUsesLightTheme"}) {
            DWORD light = 1, size = sizeof(light);
            RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", name,
                         RRF_RT_REG_DWORD, nullptr, &light, &size);
            theme = theme * 2 + (light != 0);
        }
        return theme;
    }
};

class ReadAhead {
public:
    // `data` is the add-on's folder, where the bar publishes its folders and running apps for the settings editor.
    // The thread comes last for the processor, not for the disk. Background mode would cover both, but only the thread
    // itself can leave that mode, so a press would wait for the item in hand at the pace the disk gives idle work.
    void Start(const std::wstring& data, int iconSize) {
        stop_ = host::Handle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!stop_) return;
        data_ = data;
        iconSize_ = iconSize;
        thread_ = host::Handle(CreateThread(nullptr, 0, Work, this, CREATE_SUSPENDED, nullptr));
        if (!thread_) return;
        SetThreadPriority(thread_.get(), THREAD_PRIORITY_LOWEST);
        ResumeThread(thread_.get());
    }

    // At the press. The item in hand is finished at the page's own priority, as it may hold a lock of the shell.
    void Stop() {
        if (!thread_) return;
        SetEvent(stop_.get());
        SetThreadPriority(thread_.get(), THREAD_PRIORITY_NORMAL);
    }

    // The page is about to read its folder, now or again after a change. One view asks for each item several times (all
    // names first, then all pictures), and what it has read or checked stays good for as long as that takes.
    void NextView() { ++view_; }

    folders::ItemLook File(const std::wstring& path, int iconSize) {
        return Get(files_, path, iconSize, [&] { return FileItem(path, iconSize); })->look;
    }

    std::vector<std::wstring> Keys(const std::wstring& path, const std::wstring& recorded) {
        // The recorded ID is a line of the folder's own list, which can change without the shortcut.
        return Get(keys_, path + L"|" + recorded, 0,
                   [&] {
                       Item item(Origin::Of(path));
                       item.keys = own::identity::ItemKeys(path, recorded);
                       for (auto& key : item.keys) key = folders::Upper(std::move(key));
                       return item;
                   })
            ->keys;
    }

    // An icon size of zero asks for the shell item alone.
    folders::LooseWindow App(const std::wstring& id, const std::wstring& path, int iconSize) {
        auto app = Asked(id, path);
        app.item = AppItem(app, iconSize)->shell;
        return app;
    }
    folders::ItemLook AppLook(const folders::LooseWindow& app, int iconSize) { return AppItem(app, iconSize)->look; }

    // For the log: how many of these came from before the press, and the processor time that took.
    int Served(const folders::PopupModel& model) const {
        std::lock_guard hold(lock_);
        return int(std::ranges::count_if(model.items, [&](const folders::PopupItem& item) {
            const auto& from = folders::IsLoose(model.folder) ? apps_ : files_;
            const auto it = from.find(folders::IsLoose(model.folder) ? Name(item.loose) : item.path);
            return it != from.end() && it->second->ahead;
        }));
    }
    LONGLONG CpuMs() const {
        FILETIME created, ended, kernel, user;
        if (!thread_ || !GetThreadTimes(thread_.get(), &created, &ended, &kernel, &user)) return 0;
        return LONGLONG((host::ToTicks(kernel) + host::ToTicks(user)) / host::kTicksPerMs);
    }

private:
    // The popup that this press opens has the processor first: the bar starts the next spare with it.
    static constexpr DWORD kSettleMs = 250;
    static constexpr size_t kMostItems = 200;

    struct Item {
        Origin from;
        int iconSize = 0;
        folders::ItemLook look;
        std::vector<std::wstring> keys;
        decltype(folders::LooseWindow::item) shell;
        bool ahead = false;
        std::atomic<unsigned> view = 0;  // the last one that read or checked it, 0 while the page waits

        Item(Origin origin = {}, int size = 0) : from(std::move(origin)), iconSize(size) {}
        Item(Item&& other) noexcept
            : from(std::move(other.from)),
              iconSize(other.iconSize),
              look(std::move(other.look)),
              keys(std::move(other.keys)),
              shell(std::move(other.shell)) {}
    };
    using Items = std::map<std::wstring, std::shared_ptr<Item>>;

    static Item FileItem(const std::wstring& path, int iconSize) {
        Item item(Origin::Of(path), iconSize);
        item.look = folders::ReadLook(path, iconSize);
        item.from.checkable &= item.look.iconSize == iconSize;  // the shell may have its picture later
        return item;
    }

    std::shared_ptr<Item> AppItem(const folders::LooseWindow& app, int iconSize) {
        return Get(apps_, Name(app), iconSize, [&] {
            Item item({}, iconSize);
            if (!app.path.empty())
                item.from.File(app.path);
            else
                item.from.packages = Origin::Packages();
            auto known = app;
            if (!app.appId.contains(L'\\')) item.shell = folders::PidlFromPath(L"shell:AppsFolder\\" + app.appId);
            known.item = item.shell;
            if (iconSize) item.look = folders::ReadAppLook(known, iconSize);
            item.from.checkable &= item.look.iconSize == iconSize;
            return item;
        });
    }

    static folders::LooseWindow Asked(const std::wstring& id, const std::wstring& path) {
        // Prefer the app item over the shared host executable, especially for a packaged app.
        const bool packaged = id.contains(L'!') && !id.contains(L'\\');
        return {.appId = id, .path = packaged ? std::wstring() : path};
    }

    static std::wstring Name(const folders::LooseWindow& app) { return app.appId + L"|" + app.path; }

    template <class Read>
    std::shared_ptr<Item> Get(Items& items, const std::wstring& name, int iconSize, Read read) {
        const unsigned view = view_;
        std::shared_ptr<Item> known;
        {
            std::lock_guard hold(lock_);
            if (auto it = items.find(name); it != items.end()) known = it->second;
        }
        if (known && (!iconSize || known->iconSize == iconSize)) {
            if (known->view == view) return known;
            if (known->from.Same()) {
                known->view = view;
                return known;
            }
        }
        known = std::make_shared<Item>(read());
        known->ahead = GetCurrentThreadId() == worker_;
        known->view = view;
        std::lock_guard hold(lock_);
        return items[name] = std::move(known);
    }

    bool Stopped() const { return WaitForSingleObject(stop_.get(), 0) != WAIT_TIMEOUT; }

    static DWORD WINAPI Work(void* self) {
        auto& ahead = *static_cast<ReadAhead*>(self);
        ahead.worker_ = GetCurrentThreadId();
        if (WaitForSingleObject(ahead.stop_.get(), kSettleMs) != WAIT_TIMEOUT ||
            FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
            return 0;
        core::Guard(L"Read ahead", [&] { ahead.ReadAll(); });
        CoUninitialize();
        return 0;
    }

    // Nothing here may touch a network or removable drive: the press reads such an item anew in any case, and a spare
    // that starts after every opening would wake the drive or wait for a server that is gone.
    void ReadAll() {
        host::json::Value state;
        if (!host::json::Parse(own::ReadFileText(data_ + L"\\standalone\\state.json"), state)) return;
        size_t left = kMostItems;
        const auto next = [&] { return !Stopped() && left && left--; };
        for (const auto& pin : state.Get(L"pinned").items) {
            const auto folder = pin.Get(L"path").AsString();
            if (pin.Get(L"kind").AsString() != L"folder" || !Origin::Local(folder)) continue;
            const auto notes = own::identity::ReadNotes(folder);
            for (const auto& entry : folders::ListEntries(folder)) {
                if (!next()) return;
                const auto path = folder + L"\\" + entry.name;
                if (!Origin::Of(path).checkable) continue;
                const auto note = notes.find(entry.name);
                File(path, iconSize_);
                Keys(path, note == notes.end() ? L"" : note->second);
            }
        }
        for (const auto& app : state.Get(L"running").Get(L"apps").items) {
            if (!next()) return;
            // A press knows the app by the program of its window. The path is where the editor finds the app.
            const auto window = Asked(app.Get(L"appId").AsString(), app.Get(L"program").AsString());
            if (!window.appId.empty() && (window.path.empty() || Origin::Local(window.path)))
                AppItem(window, iconSize_);
        }
    }

    std::wstring data_;
    int iconSize_ = 0;
    host::Handle stop_, thread_;
    std::atomic<DWORD> worker_ = 0;
    std::atomic<unsigned> view_ = 0;
    mutable std::mutex lock_;
    Items files_, keys_, apps_;
};

}  // namespace pages
