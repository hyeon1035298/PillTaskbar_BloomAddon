// SPDX-License-Identifier: GPL-3.0-only
// Synthetic links and windows only. Run on an isolated desktop with --no-launch.
#include "isolation.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../host/json.h"
#include "../../host/util.h"
#include "../src/folder_book.h"
#include "../src/local_group.h"
#include "../src/running_folder.h"
#include "../src/shortcut_identity.h"

namespace {
using namespace own;
using namespace own::folder_book;
using folder_mail::Command;
using host::JoinPath;
using Microsoft::WRL::ComPtr;
using Names = std::vector<std::wstring>;
int checks = 0, saves = 0;

void Check(bool ok, int line, const char* condition) {
    if (!ok) {
        std::printf("folder book after %d saves: line %d: %s (error %lu)\n", saves, line, condition, GetLastError());
        std::exit(1);
    }
    ++checks;
}
#define CHECK(test) Check(bool(test), __LINE__, #test)

std::wstring Dir(const std::wstring& base, const std::wstring& name) {
    auto path = JoinPath(base, name);
    CHECK(CreateDirectoryW(path.c_str(), nullptr));
    return path;
}

// Profiles share a host, not a window identity. Only their folder notes record the latter.
Card Profile(const std::wstring& exe, const std::wstring& name) {
    auto path = JoinPath(host::DirName(exe), name + L".lnk");
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
          SUCCEEDED(link->SetPath(exe.c_str())) && SUCCEEDED(link->SetArguments(name.c_str())) &&
          SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(path.c_str(), TRUE)));
    return {L"Drill." + name, name, path, exe};
}

std::wstring Icon(const std::wstring& base, const std::wstring& file, DWORD color) {
    const auto path = JoinPath(base, file);
    // One opaque 1x1 DIB and its padded mask.
    const BITMAPINFOHEADER info{sizeof(info), 1, 2, 1, 32, BI_RGB};
    std::string bytes(22 + sizeof(info) + 8, '\0');
    bytes[2] = bytes[4] = bytes[6] = bytes[7] = bytes[10] = 1;
    bytes[12] = 32;
    bytes[14] = sizeof(info) + 8;
    bytes[18] = 22;
    std::memcpy(bytes.data() + 22, &info, sizeof(info));
    std::memcpy(bytes.data() + 22 + sizeof(info), &color, sizeof(color));
    CHECK(host::WriteFileAtomic(path, bytes));
    return path;
}

Card AsCard(const App& app) {
    return {app.id, app.name, app.path, app.launch, app.members, app.folder};
}

struct Desk {
    Options options;
    View view;
    Book book;
    pins::Store store;

    void Commit(const Change& change, const Names& expected) {
        const auto& order = change.order;
        CHECK(store.Save(options.data, {order, order.size(), true}));
        ++saves;
        store = {};
        const auto saved = store.Read(options.data);
        CHECK(store.Status() == pins::Source::kCustom && saved.custom && saved.pinned == order.size() &&
              saved.items == order);

        // Reload from disk instead of trusting the first layout's prepared details.
        View next{{}, view.loose, view.generation + 1, true};
        Names names;
        for (const auto& entry : saved.items) {
            Card card;
            auto detail = std::find_if(change.details.begin(), change.details.end(),
                                       [&](const App& app) { return app.id == entry.id; });
            const bool newPin =
                std::none_of(view.pins.begin(), view.pins.end(), [&](const Card& pin) { return pin.id == entry.id; });
            if (local_group::IsLocal(entry.id)) {
                card = AsCard(LocalFolder(options.data, entry.id, options.pixels, options.dark));
                CHECK(card.folder && entry.path.empty());
                if (newPin) CHECK(detail != change.details.end() && AsCard(*detail) == card);
            } else if (entry.id == entry.path && entry.path.ends_with(L".lnk")) {
                auto file = host::FileName(entry.path);
                CHECK(local_group::OwnsFile(options.data, entry.path));
                auto id = identity::ReadNotes(host::DirName(entry.path))[file];
                card = {entry.id, file.substr(0, file.size() - 4), entry.path, entry.path};
                for (const auto& key : identity::ItemKeys(entry.path, id)) card.members += key + L'\n';
                CHECK(card.members == L"Drill." + card.name + L"\n");
                if (newPin) CHECK(detail != change.details.end() && AsCard(*detail) == card);
            } else {
                for (const auto* list : {&view.pins, &view.loose})
                    for (const auto& old : *list)
                        if (old.id == entry.id) card = old;
                CHECK(card.id == entry.id && (card.folder ? entry.path.empty() : card.path == entry.path));
            }
            names.push_back(card.name);
            next.pins.push_back(std::move(card));
        }
        CHECK(names == expected);
        view = std::move(next);
        book = Read(view);
        CHECK(book.valid);
    }

    template <class Edit>
    void Apply(const Edit& edit, const Names& expected) {
        auto file = JoinPath(options.data, L"standalone-pins.json");
        auto before = ReadFileText(file);
        auto next = Prepare(options, view, book, edit);
        CHECK(next && Read(view) == book && !before.empty() && ReadFileText(file) == before);
        Commit(*next, expected);
    }

    void Members(size_t index, std::wstring_view letters) const {
        auto state = State(options, view, book);
        CHECK(state.enabled && index < state.folders.size() && state.folders[index].apps.size() == letters.size());
        const auto& folder = book.folders[index];
        auto app = LocalFolder(options.data, folder.id, options.pixels, options.dark);
        std::wstring members;
        for (size_t i = 0; i < letters.size(); ++i) {
            const auto& item = state.folders[index].apps[i];
            const std::wstring name(1, letters[i]);
            members += L"Drill." + name + L"\n";
            CHECK(item.name == name && item.file == name + L".lnk" && item.appId == L"Drill." + name &&
                  item.path == JoinPath(app.path, item.file));
            CHECK(ReadFileText(item.path) == ReadFileText(JoinPath(options.root, item.file)));
            CHECK(running::Belongs(app, {.app = host::Lower(item.appId), .path = JoinPath(options.root, L"Host.exe")}));
        }
        CHECK(app.members == members &&
              !running::Belongs(app, {.app = L"Drill.Other", .path = JoinPath(options.root, L"Host.exe")}));
    }
};

// Touch and restore only a synthetic file. No sleep or dependence on the clock resolution.
void Stale(const Desk& desk, const std::wstring& path, const Command& cmd) {
    FILETIME old{};
    auto stamp = [&](FILETIME* value) {
        host::Handle file(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                                      nullptr));
        CHECK(file);
        if (!value) {
            CHECK(GetFileTime(file.get(), nullptr, nullptr, &old));
            FILETIME changed = old;
            changed.dwHighDateTime ^= 1;
            CHECK(SetFileTime(file.get(), nullptr, nullptr, &changed));
        } else {
            CHECK(SetFileTime(file.get(), nullptr, nullptr, value));
        }
    };
    stamp(nullptr);
    CHECK(Read(desk.view) != desk.book && !Prepare(desk.options, desk.view, desk.book, cmd));
    stamp(&old);
}

void Reject(const Desk& desk) {
    const auto& [options, view, book, store] = desk;
    const auto& folder = book.folders.front();
    const Command rename{.verb = L"rename", .folder = L"Group 2", .name = L"Work"};
    auto changed = view;
    ++changed.generation;
    CHECK(!Prepare(options, changed, book, rename));
    changed = view;
    std::swap(changed.pins.front(), changed.pins.back());
    CHECK(!Prepare(options, changed, book, rename));
    changed = view;
    changed.pins.back().name = L"Changed";
    CHECK(!Prepare(options, changed, book, rename));
    changed = view;
    changed.pins[2].name = L"group 1";
    CHECK(!Read(changed).valid);
    CHECK(!Prepare(options, view, book, Command{.verb = L"rename", .folder = L"Group 2", .name = L"GROUP 1"}));
    CHECK(!Prepare(options, view, book, Command{.verb = L"rename", .folder = L"Group 2", .name = L".pins"}));
    CHECK(!Prepare(options, view, book, Command{.verb = L"takeOut", .folder = L"Group 2", .item = L"Missing.lnk"}));
    CHECK(!Prepare(options, view, book,
                   Command{.verb = L"order", .folder = L"Group 2", .names = {L"B.lnk", L"B.lnk", L"C.lnk"}}));
    auto sort = Gesture{Action::kSort, folder.id, {}, folder.view, 0, 2};
    std::swap(sort.view.links.front(), sort.view.links.back());
    CHECK(!Prepare(options, view, book, sort));
    sort.view = folder.view;
    sort.dest = sort.view.links.size();
    CHECK(!Prepare(options, view, book, sort));
    CHECK(!Prepare(options, view, book, Gesture{Action::kTransfer, folder.id, folder.id, folder.view}));
    CHECK(!Prepare(options, view, book, Gesture{Action::kExtract, folder.id, L"Missing", folder.view}));
    auto loose = view;
    loose.loose.front().id = L"dRiLL.b";
    CHECK(!Prepare(options, loose, Read(loose),
                   Gesture{.action = Action::kCombine, .from = L"DRILL.B", .to = folder.id, .arrival = 9}));
    auto denyDrag = [&](const View& bad) {
        const auto from = host::Lower(bad.loose.front().id);
        const auto snapshot = Read(bad);
        Gesture drag{.action = Action::kKeep, .from = from, .window = HWND(31), .process = 42, .arrival = 7};
        CHECK(!Prepare(options, bad, snapshot, drag));
        drag.action = Action::kCombine;
        drag.to = folder.id;
        CHECK(!Prepare(options, bad, snapshot, drag));
    };
    loose.loose.front().id = L"taskbarfolders.Loose.Running";
    denyDrag(loose);
    loose.loose.front().id = L"LEFT";
    denyDrag(loose);
    loose = view;
    loose.loose.front().folder = true;
    denyDrag(loose);
    loose = view;
    loose.loose.back().id = L"dRiLL.f";
    denyDrag(loose);
    for (auto name : {L"B.lnk", L".order", L".appids", L".icon", L".icon.ico"})
        Stale(desk, JoinPath(folder.view.path, name), rename);
    CHECK(Read(view) == book);
}

// Bring a compatibility folder into a bar with two other groups. Editing makes a private
// version; the old folder, its pin and its order must survive even after extraction.
void Legacy(Desk& desk, const folder_book::Folder& source) {
    auto& [options, view, book, store] = desk;
    const auto legacy = Dir(options.root, L"Legacy");
    const auto pin = JoinPath(Dir(options.root, L".pins"), L"Legacy.lnk");
    for (auto file : {L"A.lnk", L"D.lnk", L".order", L".appids"})
        CHECK(CopyFileW(JoinPath(source.view.path, file).c_str(), JoinPath(legacy, file).c_str(), TRUE));
    const auto original = ReadFileText(JoinPath(legacy, L"A.lnk"));
    CHECK(host::WriteFileAtomic(pin, original) && !local_group::OwnsFile(options.data, pin));
    view.pins.push_back({.id = L"TaskbarFolders.Legacy", .name = L"Legacy", .path = legacy, .folder = true});
    Change seed;
    for (const auto& item : view.pins) seed.order.push_back({item.id, item.folder ? L"" : item.path});
    desk.Commit(seed, {L"Left", L"C", L"Middle", L"B", L"F", L"E", L"Right", L"G", L"Legacy"});
    desk.Apply(Gesture{Action::kCombine, view.pins[3].id, view.pins[1].id},
               {L"Left", L"Group 1", L"Middle", L"F", L"E", L"Right", L"G", L"Legacy"});
    desk.Apply(Gesture{Action::kCombine, view.pins[4].id, view.pins[3].id},
               {L"Left", L"Group 1", L"Middle", L"Group 2", L"Right", L"G", L"Legacy"});
    auto& folders = book.folders;
    CHECK(folders.size() == 3 && folders.back().view.path == legacy);
    const Command rename{.verb = L"rename", .folder = L"Legacy", .name = L"Third"};
    Stale(desk, pin, rename);
    CHECK(Read(view) == book);
    const Names all{L"Left", L"Group 1", L"Middle", L"Group 2", L"Right", L"G", L"Third"};
    desk.Apply(rename, all);
    desk.Members(2, L"AD");
    desk.Apply(Gesture{Action::kCombine, view.pins[5].id, folders[0].id},
               {L"Left", L"Group 1", L"Middle", L"Group 2", L"Right", L"Third"});
    desk.Members(0, L"CBG");
    desk.Apply(Gesture{Action::kExtract, folders[0].id, {}, folders[0].view, 1},
               {L"Left", L"Group 1", L"B", L"Middle", L"Group 2", L"Right", L"Third"});
    desk.Members(0, L"CG");
    desk.Apply(Gesture{Action::kExtract, folders[2].id, L"Left", folders[2].view, 0, 0, true},
               {L"Left", L"A", L"Group 1", L"B", L"Middle", L"Group 2", L"Right", L"D"});
    desk.Members(1, L"FE");
    CHECK(ReadFileText(pin) == original && ReadFileText(JoinPath(legacy, L"A.lnk")) == original);
    for (auto file : {L"D.lnk", L".order", L".appids"})
        CHECK(ReadFileText(JoinPath(legacy, file)) == ReadFileText(JoinPath(source.view.path, file)));
}

// An uninstalled program leaves a shortcut without its target, an update can take away the folder that one starts in,
// and File Explorer's leads to no file at all. None of them keeps the apps of its folder from moving.
void Worn(const std::wstring& root) {
    Desk desk{{Dir(root, L"worn data"), Dir(root, L"worn"), L"Group", L"Running"}};
    auto& [options, view, book, store] = desk;
    const auto exe = JoinPath(options.root, L"Host.exe"), gone = JoinPath(options.root, L"Gone.exe");
    for (const auto& program : {exe, gone}) CHECK(host::WriteFileAtomic(program, "not a program"));
    for (const wchar_t* name : {L"A", L"B", L"C"}) Profile(exe, name);
    Profile(gone, L"G");
    CHECK(DeleteFileW(gone.c_str()));
    const auto save = [&](const wchar_t* name, auto set) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        CHECK(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
              SUCCEEDED(set(link.Get())) && SUCCEEDED(link.As(&file)) &&
              SUCCEEDED(file->Save(JoinPath(options.root, name).c_str(), TRUE)));
    };
    save(L"W.lnk", [&](IShellLinkW* link) {
        CHECK(SUCCEEDED(link->SetPath(exe.c_str())) && SUCCEEDED(link->SetArguments(L"W")));
        return link->SetWorkingDirectory(JoinPath(options.root, L"app-1.0").c_str());
    });
    save(L"S.lnk", [](IShellLinkW* link) {
        PIDLIST_ABSOLUTE computer = nullptr;
        CHECK(SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_ComputerFolder, KF_FLAG_DONT_VERIFY, nullptr, &computer)));
        const HRESULT result = link->SetIDList(computer);
        CoTaskMemFree(computer);
        return result;
    });
    Change seed;
    for (const auto& [name, letters] : {std::pair{L"Worn", L"AGWS"}, std::pair{L"Other", L"BC"}}) {
        const auto folder = Dir(options.root, name);
        std::wstring order, ids;
        for (const wchar_t letter : std::wstring_view(letters)) {
            const auto file = std::wstring(1, letter) + L".lnk";
            CHECK(CopyFileW(JoinPath(options.root, file).c_str(), JoinPath(folder, file).c_str(), TRUE));
            order += file + L'\n';
            ids += file + L"\tDrill." + letter + L'\n';
        }
        for (const auto& [file, text] : {std::pair{L".order", order}, std::pair{L".appids", ids}})
            CHECK(host::WriteFileAtomic(JoinPath(folder, file),
                                        {reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t)}));
        view.pins.push_back(
            {.id = std::wstring(L"TaskbarFolders.") + name, .name = name, .path = folder, .folder = true});
        seed.order.push_back({view.pins.back().id, L""});
    }
    view.generation = 1;
    view.ready = true;
    store.Read(options.data);
    const Names both{L"Worn", L"Other"};
    desk.Commit(seed, both);
    auto& folders = book.folders;
    desk.Apply(Gesture{Action::kTransfer, folders[0].id, folders[1].id, folders[0].view, 0}, both);
    desk.Members(0, L"GWS");
    desk.Members(1, L"BCA");
    desk.Apply(Gesture{Action::kTransfer, folders[1].id, folders[0].id, folders[1].view, 0}, both);
    desk.Members(0, L"GWSB");
    for (std::wstring_view left : {L"WSB", L"SB"}) {
        desk.Apply(Gesture{Action::kTransfer, folders[0].id, folders[1].id, folders[0].view, 0}, both);
        desk.Members(0, left);
    }
    desk.Members(1, L"CAGW");

    // Windows offers to delete a shortcut whose program it cannot find. The others stay and can be moved.
    CHECK(DeleteFileW(JoinPath(folders[1].view.path, L"G.lnk").c_str()));
    book = Read(view, &options);
    CHECK(book.valid);
    desk.Members(1, L"CAW");
    desk.Apply(Gesture{Action::kTransfer, folders[1].id, folders[0].id, folders[1].view, 0}, both);
    desk.Members(0, L"SBC");
    desk.Members(1, L"AW");
}

void Run(const std::wstring& root) {
    Desk desk{{Dir(root, L"data"), Dir(root, L"source"), L"Group", L"Running"}};
    auto& [options, view, book, store] = desk;
    const auto exe = JoinPath(options.root, L"Host.exe");
    CHECK(host::WriteFileAtomic(exe, "not a program"));
    const auto a = Profile(exe, L"A"), b = Profile(exe, L"B"), c = Profile(exe, L"C"), d = Profile(exe, L"D"),
               e = Profile(exe, L"E"), f = Profile(exe, L"F"), g = Profile(exe, L"G");
    const auto original = ReadFileText(a.path);
    view = {{{L"Left", L"Left"}, a, {L"Middle", L"Middle"}, b, c, d, e, {L"Right", L"Right"}}, {f, g}, 1, true};
    Change seed;
    for (const auto& pin : view.pins) seed.order.push_back({pin.id, pin.path});
    store.Read(options.data);
    CHECK(store.Status() == pins::Source::kMissing);
    desk.Commit(seed, {L"Left", L"A", L"Middle", L"B", L"C", L"D", L"E", L"Right"});
    auto state = State(options, view, book);
    CHECK(state.pinned.size() == 9 && state.pinned[1].path == a.path && state.pinned.back().kind == L"running" &&
          state.loose.size() == 2 && state.loose[1].appId == g.id);
    auto off = options;
    off.running = false;
    state = State(off, view, book);
    CHECK(state.loose.empty() && state.pinned.size() == view.pins.size());
    auto invalid = view;
    invalid.ready = false;
    CHECK(!Read(invalid).valid);
    invalid = view;
    invalid.pins.back().id = L"drill.a";
    CHECK(!Read(invalid).valid);
    invalid.pins.back().id = L"taskbarfolders.Loose.Running";
    CHECK(!Read(invalid).valid);
    invalid = view;
    invalid.pins.back().path = host::Lower(a.path);
    Command create{.verb = L"create", .name = L"Group 1", .apps = {a.path, b.path}};
    CHECK(!Prepare(options, invalid, Read(invalid), create));
    create.apps = {a.path, host::Lower(a.path)};
    CHECK(!Prepare(options, view, book, create));
    create.apps = {a.path, L"shell:AppsFolder\\Forged.Test_123!App"};
    CHECK(!Prepare(options, view, book, create));
    create.apps = {e.path, host::Lower(d.path)};
    auto stale = store;
    desk.Apply(create, {L"Left", L"A", L"Middle", L"B", L"C", L"Group 1", L"Right"});
    CHECK(!stale.Save(options.data, {seed.order, seed.order.size(), true}));
    desk.Members(0, L"ED");
    desk.Apply(Gesture{Action::kCombine, L"drill.a", b.id},
               {L"Left", L"Middle", L"Group 2", L"C", L"Group 1", L"Right"});
    desk.Members(0, L"BA");
    const Names both{L"Left", L"Middle", L"Group 2", L"Group 1", L"Right"};
    desk.Apply(Command{.verb = L"add", .folder = L"group 2", .app = c.path}, both);
    desk.Members(0, L"BAC");
    const auto dark = Icon(options.root, L"black.ico", 0xff223344),
               light = Icon(options.root, L"light.ico", 0xffddeeff);
    desk.Apply(Command{.verb = L"icon", .folder = L"Group 2", .kind = L"file", .path = dark}, both);
    Reject(desk);
    const Names named{L"Left", L"Middle", L"Work", L"Group 1", L"Right"};
    const auto old = book.folders[0];
    desk.Apply(Command{.verb = L"rename", .folder = L"Group 2", .name = L"Work"}, named);
    auto icon = State(options, view, book).folders[0];
    CHECK(icon.name == L"Work" && icon.kind == L"file" && icon.path.starts_with(book.folders[0].view.path) &&
          ReadFileText(icon.path) == ReadFileText(dark));
    desk.Apply(Command{.verb = L"order", .folder = L"Work", .names = {L"C.lnk", L"B.lnk", L"A.lnk"}}, named);
    desk.Members(0, L"CBA");
    desk.Apply(Command{.verb = L"icon", .folder = L"Work", .kind = L"themed", .dark = dark, .light = light}, named);
    auto& folders = book.folders;
    desk.Apply(Gesture{Action::kSort, folders[0].id, {}, folders[0].view, 2, 0}, named);
    desk.Members(0, L"ACB");
    state = State(options, view, book);
    Stale(desk, state.folders[0].light, Command{.verb = L"delete", .folder = L"Work"});
    CHECK(state.folders[0].kind == L"themed" && ReadFileText(state.folders[0].path) == ReadFileText(dark));
    auto day = options;
    day.dark = false;
    CHECK(ReadFileText(State(day, view, book).folders[0].path) == ReadFileText(light));
    state.revision = folder_mail::Revision();
    CHECK(folder_mail::Exchange{}.Publish(options.data, state));
    host::json::Value published;
    CHECK(host::json::Parse(ReadFileText(JoinPath(options.data, L"standalone\\state.json")), published));
    const auto& work = published.Get(L"items").Get(L"Work");
    CHECK(work.Get(L"apps").items.size() == 3 && work.Get(L"apps").items[1].Get(L"appId").s == c.id &&
          work.Get(L"icon").Get(L"dark").s == state.folders[0].dark);
    desk.Apply(Gesture{Action::kTransfer, folders[0].id, folders[1].id, folders[0].view, 1}, named);
    desk.Members(0, L"AB");
    desk.Members(1, L"EDC");
    CHECK(!Prepare(options, view, book, Gesture{Action::kSort, folders[0].id, {}, old.view, 0, 1}));
    desk.Apply(Gesture{Action::kTransfer, folders[0].id, folders[1].id, folders[0].view, 1},
               {L"Left", L"Middle", L"A", L"Group 1", L"Right"});
    desk.Members(0, L"EDCB");
    desk.Apply(Gesture{Action::kExtract, folders[0].id, L"Middle", folders[0].view, 2},
               {L"Left", L"C", L"Middle", L"A", L"Group 1", L"Right"});
    desk.Members(0, L"EDB");
    const Names remainder{L"Left", L"C", L"Middle", L"A", L"Group 1", L"E", L"Right"};
    desk.Apply(Command{.verb = L"takeOut", .folder = L"Group 1", .item = L"E.lnk"}, remainder);
    desk.Members(0, L"DB");
    Gesture drag{.action = Action::kCombine, .from = f.id, .to = folders[0].id, .window = HWND(31), .process = 42};
    CHECK(!Prepare(options, view, book, drag));
    drag.arrival = 7;
    desk.Apply(drag, remainder);
    desk.Members(0, L"DBF");
    view.loose = {g};
    book = Read(view);
    drag = {.action = Action::kKeep, .from = g.id, .window = HWND(32), .process = 43, .arrival = 8};
    desk.Apply(drag, {L"Left", L"C", L"Middle", L"A", L"Group 1", L"E", L"Right", L"G"});
    view.loose.clear();
    book = Read(view);
    CHECK(Prepare(options, view, book, Gesture{Action::kDissolve, folders[0].id, {}, folders[0].view}));
    CHECK(!Prepare(options, view, book, Gesture{Action::kDissolve, folders[0].id, {}, {}}));
    desk.Apply(Command{.verb = L"dissolve", .folder = L"Group 1"},
               {L"Left", L"C", L"Middle", L"A", L"D", L"B", L"F", L"E", L"Right", L"G"});
    CHECK(folders.empty());
    desk.Apply(Gesture{Action::kCombine, view.pins[4].id, view.pins[3].id},
               {L"Left", L"C", L"Middle", L"Group 1", L"B", L"F", L"E", L"Right", L"G"});
    desk.Members(0, L"AD");
    const auto deleted = folders[0];
    desk.Apply(Command{.verb = L"delete", .folder = L"Group 1"},
               {L"Left", L"C", L"Middle", L"B", L"F", L"E", L"Right", L"G"});
    CHECK(folders.empty() && ReadFileText(a.path) == original && !original.empty());
    for (const auto& saved : {old, deleted})
        CHECK(local_group::Locate(options.data, saved.id) == saved.view.path &&
              ReadFileText(JoinPath(saved.view.path, L"A.lnk")) == original);
    Legacy(desk, deleted);
    Worn(root);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 || wcscmp(argv[1], L"--no-launch") || !drill::Hidden(drill::Here()) || drill::Folder().empty() ||
        FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    Run(Dir(drill::Folder(), L"book-" + std::to_wstring(GetTickCount64())));
    CoUninitialize();
    std::printf("folder book: %d checks passed, %d saves reloaded\n", checks, saves);
    return 0;
}
