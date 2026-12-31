// SPDX-License-Identifier: GPL-3.0-only
#include "folder_view.h"

#include <shlwapi.h>

#include <algorithm>
#include <cstring>
#include <map>

#include "file.h"
#include "local_group.h"
#include "shortcut_identity.h"

namespace own {

void RememberPin(PinnedKeys& pinned, const App& app) {
    if (app.folder) return;
    const auto key = identity::Key(app.id);
    if (!key.empty()) pinned.insert(key);
    // A shortcut can point to a shared host. Its named identity takes precedence.
    if (!app.members.empty()) pinned.insert(app.members.substr(0, app.members.find(L'\n')));
}

// Compatibility metadata is UTF-16. Only names returned by directory enumeration can become pins.
template <class F>
void FolderNotes(const std::wstring& file, F note) {
    const std::string bytes = ReadFileText(file);
    if (bytes.size() % sizeof(wchar_t)) return;
    std::wstring text(bytes.size() / sizeof(wchar_t), L'\0');
    std::memcpy(text.data(), bytes.data(), text.size() * sizeof(wchar_t));
    for (size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find(L'\n', at), text.size());
        if (end > at) note(text.substr(at, end - at));
        at = end + 1;
    }
}

app_menu::Folder FolderSnapshot(const std::wstring& path, const PinnedKeys& pinned, ExtraEntries* extras) {
    app_menu::Folder view{path};
    if (extras) extras->clear();
    if (!local_group::SafeDirectory(path)) return view;
    ExtraEntries unrelated;
    std::vector<std::wstring> links;
    WIN32_FIND_DATAW info{};
    HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &info);
    if (find == INVALID_HANDLE_VALUE) return view;
    size_t characters = path.size();
    do {
        const DWORD flags = info.dwFileAttributes;
        const std::wstring name = info.cFileName, link = path + L"\\" + name;
        if (name == L"." || name == L"..") continue;
        if (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) {
            FindClose(find);
            return {path};
        }
        if (!(flags & FILE_ATTRIBUTE_DIRECTORY) && name.front() == L'.') continue;
        // Leave room for the page program, options and ticket on the process command line.
        constexpr size_t kMaxNames = 20000;
        if ((characters += name.size() + 2) > kMaxNames) {
            FindClose(find);
            return {path};
        }
        if ((flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
            _wcsicmp(PathFindExtensionW(name.c_str()), L".lnk")) {
            unrelated[name] = {
                (ULONGLONG(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime,
                (ULONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow};
        } else if (pins::Program(link)) {
            links.push_back(name);
        } else {
            FindClose(find);
            return {path};
        }
    } while (FindNextFileW(find, &info));
    const bool done = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    if (!done) return {path};
    view.complete = unrelated.empty();
    if (extras) *extras = std::move(unrelated);
    // Check even hidden metadata for redirection before reading any shortcut identities.
    auto notes = identity::ReadNotes(path);
    for (const auto& name : links) {
        const auto link = path + L"\\" + name;
        if (pinned.contains(link) || pinned.contains(identity::Key(link)))
            view.outside.push_back(name);
        else if (pinned.empty()) {
            view.links.push_back(name);
        } else {
            const auto keys = identity::ItemKeys(link, notes[name]);
            if (std::none_of(keys.begin(), keys.end(), [&](const auto& key) { return pinned.contains(key); }))
                view.links.push_back(name);
        }
    }
    std::map<std::wstring, size_t> order;
    FolderNotes(path + L"\\.order", [&](const std::wstring& name) { order.emplace(name, order.size()); });
    auto rank = [&](const std::wstring& name) {
        const auto it = order.find(name);
        return it == order.end() ? order.size() : it->second;
    };
    std::stable_sort(view.links.begin(), view.links.end(), [&](const auto& a, const auto& b) {
        auto left = rank(a), right = rank(b);
        return left != right ? left < right : StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
    });
    std::sort(view.outside.begin(), view.outside.end());
    return view;
}

App LocalFolder(const std::wstring& data, const std::wstring& id, int size, bool dark) {
    App app{.id = id};
    const auto path = local_group::Locate(data, id, true);
    if (path.empty()) return app;
    const auto view = FolderSnapshot(path, {});
    if (view.links.empty()) return app;
    app.name = PathFindFileNameW(path.c_str());
    app.path = path;
    app.folder = true;
    auto notes = identity::ReadNotes(path);
    for (const auto& file : view.links)
        for (const auto& key : identity::ItemKeys(path + L"\\" + file, notes[file])) app.members += key + L'\n';
    app.pixels = local_group::Picture(path, size, dark);
    if (!app.pixels.empty()) app.size = size;
    return app;
}

}  // namespace own
