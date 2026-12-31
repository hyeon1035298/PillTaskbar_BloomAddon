// SPDX-License-Identifier: GPL-3.0-only
#include "folder_book.h"

#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <set>

#include "folder_windows.h"
#include "local_group.h"
#include "shortcut_identity.h"

namespace own::folder_book {

namespace {
using local_group::Group;
using local_group::Link;
using Names = std::set<std::wstring, pins::Less>;
constexpr size_t kMaxPins = 512;
constexpr std::wstring_view kApps = L"shell:AppsFolder\\";

bool Shortcut(const std::wstring& path) {
    return pins::Program(path) && !_wcsicmp(PathFindExtensionW(path.c_str()), L".lnk");
}

std::wstring Label(const std::wstring& path) {
    std::wstring name = PathFindFileNameW(path.c_str());
    if (name.size() > 4 &&
        (!_wcsicmp(name.c_str() + name.size() - 4, L".lnk") || !_wcsicmp(name.c_str() + name.size() - 4, L".exe")))
        name.resize(name.size() - 4);
    return name;
}

std::wstring Address(const Card& card) {
    if (card.folder) return card.path;
    if (Shortcut(card.path)) return card.path;
    if (pins::Program(card.launch) || folder_windows::HasPrefix(card.launch, kApps)) return card.launch;
    return pins::Program(card.path) ? card.path : L"";
}

std::wstring Title(const Card& card) {
    if (!card.name.empty()) return card.name;
    auto label = Label(card.path);
    return label.empty() ? card.id : label;
}

ULONGLONG Stamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file) ||
        (file.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return 0;
    return (ULONGLONG(file.ftLastWriteTime.dwHighDateTime) << 32) | file.ftLastWriteTime.dwLowDateTime;
}

const Folder* Find(const Book& book, const std::wstring& id) {
    for (auto& folder : book.folders)
        if (pins::Same(folder.id, id)) return &folder;
    return nullptr;
}

const Card* Find(const std::vector<Card>& cards, const std::wstring& id) {
    for (auto& card : cards)
        if (pins::Same(card.id, id)) return &card;
    return nullptr;
}

// Extra entries never excuse a missing version, an ambiguous owner or a path outside the configured root.
bool Owned(const Options& options, const std::vector<Card>& cards) {
    auto root = options.root;
    std::replace(root.begin(), root.end(), L'/', L'\\');
    if (root.ends_with(L'\\')) root.pop_back();
    for (const auto& card : cards) {
        if (!card.folder) continue;
        if (local_group::IsLocal(card.id)) {
            const auto path = local_group::Locate(options.data, card.id, true);
            if (path.empty() || !pins::Same(path, card.path)) return false;
        } else if (!pins::Same(root + L"\\" + card.name, card.path))
            return false;
    }
    return true;
}

std::wstring Path(const Folder& folder, size_t i) {
    return folder.view.path + L"\\" + folder.view.links[i];
}

Group Open(const Card& card, const Folder& folder) {
    Group group{Title(card)};
    group.icon = local_group::ReadIcon(folder.view.path);
    for (size_t i = 0; i < folder.view.links.size(); ++i)
        group.links.push_back({Path(folder, i), folder.view.links[i], folder.keys[i], true});
    return group;
}

Link FromCard(const Card& card) {
    auto name = Title(card);
    if (!local_group::NameAllowed(name)) name = Label(Address(card));
    auto id = identity::Named(card.id);
    if (id.empty() && !card.members.empty()) id = identity::Named(card.members.substr(0, card.members.find(L'\n')));
    return {Address(card), name, id, true};
}

// Only pinned addresses and shortcuts from the application's Start menu picker can enter a group.
// Never promote a string supplied by the settings page to an executable or AppsFolder identifier.
bool StartLink(const std::wstring& path) {
    if (!Shortcut(path) || !identity::DrivePath(path) || !pins::Same(identity::Key(path), path)) return false;
    for ([[maybe_unused]] const auto& known : {FOLDERID_StartMenu, FOLDERID_CommonStartMenu}) {
        PWSTR name = nullptr;
        if (FAILED(SHGetKnownFolderPath(known, KF_FLAG_DONT_VERIFY, nullptr, &name))) continue;
        const auto prefix = std::wstring(name) + L'\\';
        CoTaskMemFree(name);
        if (folder_windows::HasPrefix(path, prefix)) return true;
    }
    return false;
}

bool Append(Group& group, Link item) {
    if (item.path.empty()) return false;
    for (const auto& member : group.links)
        if (pins::Same(member.path, item.path) ||
            (!item.id.empty() && pins::Same(identity::Key(member.id), identity::Key(item.id))))
            return false;
    group.links.push_back(std::move(item));
    return true;
}

class Draft {
public:
    Draft(const Options& options, const View& view, const Book& book) : options_(options), view_(view), book_(book) {
        for (const Card& card : view.pins)
            change_.order.push_back({card.id, !card.folder && pins::Program(card.path) ? card.path : L""});
    }

    bool Apply(const folder_mail::Command& cmd);
    bool Apply(const Gesture& gesture);
    std::optional<Change> Finish() {
        if (change_.order.size() > kMaxPins) return {};
        Names ids;
        for (auto& pin : change_.order)
            if (!pins::ValidId(pin.id) || !ids.insert(pin.id).second) return {};
        return std::move(change_);
    }

private:
    const Options& options_;
    const View& view_;
    const Book& book_;
    Change change_;

    using Pins = std::vector<pins::Entry>;
    Pins::iterator At(const std::wstring& id) {
        return std::find_if(change_.order.begin(), change_.order.end(),
                            [&](const pins::Entry& pin) { return pins::Same(pin.id, id); });
    }
    bool Remove(const std::wstring& id) {
        const auto it = At(id);
        if (it == change_.order.end()) return false;
        change_.order.erase(it);
        return true;
    }
    bool Free(const std::wstring& name, const std::wstring& except = {}) const {
        if (!local_group::NameAllowed(name)) return false;
        for (const Card& pin : view_.pins)
            if (pin.folder && !pins::Same(pin.id, except) && pins::Same(Title(pin), name)) return false;
        return true;
    }
    bool Write(const Group& group, const std::wstring& replacing, size_t slot = SIZE_MAX) {
        if (!Free(group.name, replacing) || group.links.empty()) return false;
        const auto saved = local_group::Create(options_.data, group);
        if (!saved) return false;
        App app = LocalFolder(options_.data, saved->id, options_.pixels, options_.dark);
        if (!app.folder || !pins::Same(app.path, saved->path)) return false;
        if (!replacing.empty()) {
            auto it = At(replacing);
            if (it == change_.order.end()) return false;
            if (local_group::IsLocal(replacing)) change_.replaced.push_back(replacing);
            *it = {saved->id, {}};
        } else {
            auto offset = std::min(slot, change_.order.size());
            change_.order.insert(change_.order.begin() + offset, pins::Entry{saved->id, {}});
        }
        change_.details.push_back(std::move(app));
        return true;
    }
    bool Put(pins::Entry pin, size_t slot) {
        if (!pins::ValidId(pin.id) || At(pin.id) != change_.order.end()) return false;
        const auto offset = std::min(slot, change_.order.size());
        change_.order.insert(change_.order.begin() + offset, std::move(pin));
        return true;
    }
    bool Outside(const Link& link, size_t slot);
    bool Take(const Card& card,
              const Folder& folder,
              size_t index,
              bool moving,
              const std::wstring& target = {},
              bool after = false);
    bool Dissolve(const Folder& folder);
    bool Pick(Group& group, const std::wstring& address, size_t& slot);
};

bool Draft::Outside(const Link& link, size_t slot) {
    if (!Shortcut(link.path) || !Put({link.path, link.path}, slot)) return false;
    App app{.id = link.path, .name = Label(link.name), .path = link.path, .launch = link.path};
    for (const auto& key : identity::ItemKeys(link.path, link.id)) app.members += key + L'\n';
    change_.details.push_back(std::move(app));
    return true;
}

bool Draft::Dissolve(const Folder& folder) {
    auto it = At(folder.id);
    if (it == change_.order.end()) return false;
    size_t at = size_t(it - change_.order.begin());
    change_.order.erase(it);
    for (size_t i = 0; i < folder.view.links.size(); ++i)
        if (!Outside({Path(folder, i), folder.view.links[i], folder.keys[i]}, at++)) return false;
    return true;
}

bool Draft::Take(const Card& card,
                 const Folder& folder,
                 size_t index,
                 bool moving,
                 const std::wstring& target,
                 bool after) {
    auto group = Open(card, folder);
    auto pos = At(card.id);
    if (index >= group.links.size() || pos == change_.order.end() || pins::Same(target, card.id)) return false;
    const auto selected = group.links[index];
    group.links.erase(group.links.begin() + index);
    size_t slot = size_t(pos - change_.order.begin());
    if (group.links.size() < 2) {
        change_.order.erase(pos);
        if (!group.links.empty() && !Outside(group.links.front(), slot++)) return false;
    } else {
        if (!Write(group, card.id)) return false;
        ++slot;
    }
    if (moving) {
        const auto* dest = Find(view_.pins, target);
        const auto* old = Find(book_, target);
        if (!dest || !old || !old->view.complete) return false;
        auto into = Open(*dest, *old);
        return Append(into, selected) && Write(into, dest->id);
    }
    if (!target.empty()) {
        const auto ref = At(target);
        if (ref == change_.order.end()) return false;
        slot = size_t(ref - change_.order.begin()) + after;
    }
    return Outside(selected, slot);
}

bool Draft::Pick(Group& group, const std::wstring& address, size_t& slot) {
    if (address.empty()) return false;
    const Card* selected = nullptr;
    for (const auto& card : view_.pins) {
        if (card.folder || !pins::Same(Address(card), address)) continue;
        if (selected) return false;
        selected = &card;
    }
    if (!selected) return StartLink(address) && Append(group, {address, Label(address)});
    auto it = At(selected->id);
    if (it == change_.order.end() || !Append(group, FromCard(*selected))) return false;
    slot = std::min(slot, size_t(it - change_.order.begin()));
    change_.order.erase(it);
    return true;
}

bool Draft::Apply(const folder_mail::Command& cmd) {
    size_t slot = SIZE_MAX;
    if (cmd.verb == L"create") {
        Group group{cmd.name};
        if (!Free(group.name)) return false;
        for (const auto& path : cmd.apps)
            if (!Pick(group, path, slot)) return false;
        return Write(group, {}, slot);
    }
    const Card* card = nullptr;
    for (const auto& pin : view_.pins) {
        if (!pin.folder || !pins::Same(Title(pin), cmd.folder)) continue;
        if (card) return false;
        card = &pin;
    }
    if (!card) return false;
    const auto* folder = Find(book_, card->id);
    if (!folder || !folder->view.complete) return false;
    if (cmd.verb == L"delete") return Remove(card->id);
    if (cmd.verb == L"dissolve") return Dissolve(*folder);

    auto group = Open(*card, *folder);
    if (cmd.verb == L"takeOut") {
        auto it = std::find(folder->view.links.begin(), folder->view.links.end(), cmd.item);
        return it != folder->view.links.end() && Take(*card, *folder, size_t(it - folder->view.links.begin()), false);
    } else if (cmd.verb == L"add") {
        if (!Pick(group, cmd.app, slot)) return false;
    } else if (cmd.verb == L"order") {
        if (cmd.names.size() != group.links.size()) return false;
        for (size_t i = 0; i < cmd.names.size(); ++i) {
            auto first = group.links.begin() + i;
            auto item =
                std::find_if(first, group.links.end(), [&](const Link& link) { return link.name == cmd.names[i]; });
            if (item == group.links.end()) return false;
            std::iter_swap(first, item);
        }
    } else if (cmd.verb == L"rename") {
        group.name = cmd.name;
    } else if (cmd.verb == L"icon") {
        group.icon = {cmd.kind, cmd.path, cmd.dark, cmd.light, cmd.index};
    } else {
        return false;
    }
    return Write(group, card->id);
}

bool Draft::Apply(const Gesture& gesture) {
    const auto* target = Find(view_.pins, gesture.to);
    const auto* source = Find(view_.pins, gesture.from);
    // Reject both ends before writing even an unpublished version of the source.
    for (const auto* card : {source, target}) {
        if (!card || !card->folder) continue;
        const auto* folder = Find(book_, card->id);
        if (!folder || !folder->view.complete) return false;
    }
    const bool loose = gesture.arrival != 0;
    if (gesture.action == Action::kUnpin)
        return !loose && source && source->folder && gesture.to.empty() && Remove(source->id);
    if (gesture.action == Action::kMove) {
        if (loose || !source || !target || source == target || !(source->folder || target->folder)) return false;
        const auto begin = change_.order.begin();
        pins::Move{size_t(At(source->id) - begin), size_t(At(target->id) - begin)}.Apply(begin);
        return true;
    }
    if (loose) {
        if (source || (gesture.action != Action::kKeep && gesture.action != Action::kCombine) ||
            !pins::ValidId(gesture.from) || folder_windows::HasPrefix(gesture.from, folder_windows::kFolderId))
            return false;
        for (const auto& card : view_.loose) {
            if (!pins::Same(card.id, gesture.from)) continue;
            if (source || card.folder || Address(card).empty()) return false;
            source = &card;
        }
        if (!source) return false;
    }
    if (gesture.action == Action::kCombine) {
        if (!source || source->folder || !target || source == target) return false;
        if (!loose && !Remove(source->id)) return false;
        if (target->folder) {
            const auto* existing = Find(book_, target->id);
            if (!existing || !existing->view.complete) return false;
            auto group = Open(*target, *existing);
            return Append(group, FromCard(*source)) && Write(group, target->id);
        }
        if (loose) return false;
        Group group;
        for (size_t n = 1; n <= kMaxPins + 1; ++n) {
            group.name = options_.newName + L" " + std::to_wstring(n);
            if (Free(group.name)) break;
        }
        return Append(group, FromCard(*target)) && Append(group, FromCard(*source)) && Write(group, target->id);
    }
    if (gesture.action == Action::kKeep) {
        if (!loose) return false;
        auto it = At(gesture.to);
        if (!gesture.to.empty() && it == change_.order.end()) return false;
        return Put({source->id, pins::Program(source->path) ? source->path : L""},
                   size_t(it - change_.order.begin()) + gesture.after);
    }
    if (!source || !source->folder) return false;
    const auto* folder = Find(book_, source->id);
    if (!folder || !folder->view.complete || folder->view != gesture.view) return false;
    if (gesture.action == Action::kDissolve) return Dissolve(*folder);
    if (gesture.action == Action::kSort) {
        auto group = Open(*source, *folder);
        if (gesture.member >= group.links.size() || gesture.dest >= group.links.size() ||
            gesture.member == gesture.dest)
            return false;
        pins::Move{gesture.member, gesture.dest}.Apply(group.links.begin());
        return Write(group, source->id);
    }
    return Take(*source, *folder, gesture.member, gesture.action == Action::kTransfer, gesture.to, gesture.after);
}

}  // namespace

Book Read(const View& view, const Options* scope) {
    Book book;
    if (!view.ready || view.pins.size() > kMaxPins) return book;
    PinnedKeys pinned;
    book.generation = view.generation;
    book.pins = view.pins;
    Names names, ids;
    if (scope && !Owned(*scope, view.pins)) return {};
    for (const auto& pin : view.pins) {
        if (!pins::ValidId(pin.id) || !ids.insert(pin.id).second) return {};
        if (!pin.folder) {
            if (folder_windows::HasPrefix(pin.id, folder_windows::kFolderId)) return {};
            RememberPin(pinned, {.id = pin.id, .members = pin.members});
        }
    }
    for (const auto& pin : view.pins) {
        if (!pin.folder) continue;
        if (pin.name.empty() || pin.name.contains(L'\0') || !names.insert(pin.name).second ||
            !folder_windows::HasPrefix(pin.id, folder_windows::kFolderId) ||
            folder_windows::HasPrefix(pin.id, folder_windows::kRunningPrefix) ||
            (folder_windows::HasPrefix(pin.id, L"TaskbarFolders.Local.") && !local_group::IsLocal(pin.id)) ||
            !pins::Same(pin.name, PathFindFileNameW(pin.path.c_str())))
            return {};
        Folder folder{pin.id};
        folder.view = FolderSnapshot(pin.path, pinned, &folder.extras);
        if (!folder.view.complete && folder.extras.empty()) return {};
        auto notes = identity::ReadNotes(pin.path);
        for (const auto& file : folder.view.links) {
            auto stamp = Stamp(pin.path + L"\\" + file);
            if (!stamp) return {};
            folder.keys.push_back(notes[file]);
            folder.stamps.push_back(stamp);
        }
        for (const wchar_t* name :
             {L"\\.order", L"\\.appids", L"\\.icon", L"\\.icon.png", L"\\.icon.ico", L"\\.dark.ico", L"\\.light.ico"})
            folder.stamps.push_back(Stamp(pin.path + name));
        if (!local_group::IsLocal(pin.id)) {
            const auto parent = pin.path.substr(0, pin.path.rfind(L'\\'));
            const auto pins = parent + L"\\.pins";
            const auto file = pins + L"\\" + pin.name + L".lnk";
            if (GetFileAttributesW(pins.c_str()) != INVALID_FILE_ATTRIBUTES && !local_group::SafeDirectory(pins))
                return {};
            const auto attributes = GetFileAttributesW(file.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES &&
                (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)))
                return {};
            folder.stamps.push_back(Stamp(file));
        }
        book.folders.push_back(std::move(folder));
    }
    book.valid = true;
    return book;
}

folder_mail::State State(const Options& options, const View& view, const Book& book) {
    folder_mail::State state;
    state.enabled = book.valid && view.ready && book.generation == view.generation && book.pins == view.pins &&
                    Owned(options, book.pins);
    state.root = options.root;
    state.running = options.running;
    state.runningName = options.runningName;
    for (const auto& pin : view.pins) {
        state.pinned.push_back({pin.folder ? L"folder" : L"app", Title(pin), Address(pin), pin.id});
        if (const auto* folder = Find(book, pin.id)) {
            auto icon = local_group::ReadIcon(pin.path);
            if (icon.kind == L"themed") icon.path = options.dark ? icon.dark : icon.light;
            folder_mail::Folder record{Title(pin), icon.kind, icon.path, icon.dark, icon.light, icon.index};
            record.readOnly = !folder->view.complete;
            for (size_t i = 0; i < folder->view.links.size(); ++i) {
                const auto& name = folder->view.links[i];
                record.apps.push_back({Label(name), Path(*folder, i), folder->keys[i], name});
            }
            state.folders.push_back(std::move(record));
        }
    }
    if (options.running) {
        for (const auto& item : view.loose)
            state.loose.push_back({Title(item), Address(item), item.id, {}, item.program});
        if (!state.loose.empty())
            state.pinned.push_back({L"running", options.runningName, {}, folder_windows::kRunningId});
    }
    return state;
}

template <class Request>
std::optional<Change> PrepareChange(const Options& options,
                                    const View& view,
                                    const Book& book,
                                    const Request& request) {
    if (!book.valid || options.data.empty() || !view.ready || Read(view, &options) != book) return {};
    Draft draft(options, view, book);
    if (!draft.Apply(request) || Read(view, &options) != book) return {};
    return draft.Finish();
}

std::optional<Change> Prepare(const Options& options,
                              const View& view,
                              const Book& book,
                              const folder_mail::Command& command) {
    return PrepareChange(options, view, book, command);
}

std::optional<Change> Prepare(const Options& options, const View& view, const Book& book, const Gesture& gesture) {
    return PrepareChange(options, view, book, gesture);
}

}  // namespace own::folder_book
