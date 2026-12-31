// SPDX-License-Identifier: GPL-3.0-only
// Link with pins.cpp, host/json.cpp and host/util.cpp. Only in-memory orders; no shell or filesystem access.
#include "../src/app_identity.h"
#include "../src/folder_pins.h"
#include "../src/folder_drag.h"

#include <cassert>
#include <cstdio>
#include <filesystem>

#ifdef NDEBUG
#error This check needs assertions.
#endif

int main() {
    using namespace own;
    using namespace app_menu;
    using app_menu::Folder;
    using folder_pins::Extract;
    using folder_pins::Resolve;
    using identity::Keys;
    const auto drive = std::filesystem::current_path().root_name().wstring();
    const std::wstring program = drive + L"\\Apps\\Client.exe";
    const auto notes = identity::ParseNotes(L"\xfeffTool.lnk\tExample.App\r\nBad.lnk\tOne\nBAD.lnk\tTwo\nFile.lnk\t" +
                                            drive + L"/Apps/Client.exe\n");
    assert(notes.at(L"tool.LNK") == L"Example.App" && notes.at(L"Bad.lnk").empty());
    assert(notes.at(L"file.lnk") == program);
    assert(Keys({.target = program, .recorded = drive + L"\\Other\\Client.exe"}) == std::vector<std::wstring>{program});
    assert(Keys({.target = program, .recorded = program, .arguments = true}).empty());
    assert(Keys({.target = program, .explicitId = L"Web.Me", .recorded = L"Web.Other", .arguments = true}) ==
           std::vector<std::wstring>{L"Web.Me"});
    assert(Keys({.appsItem = L"Package_1!App", .recorded = L"Old.ID"}) == std::vector<std::wstring>{L"Package_1!App"});
    assert(Keys({.target = drive + L"\\Project\\Plan.txt", .recorded = L"Example.App"}).empty());
    assert(Keys({.target = program, .resolved = L"Shell.Id"}) == std::vector<std::wstring>({L"Shell.Id", program}));
    assert(identity::WindowKey(L"shell:AppsFolder\\Package_1!App", program) == L"Package_1!App");
    assert(identity::WindowKey(L"Chrome.Profile", program) != program);
    assert(identity::WindowKey(drive + L"/Apps/./Client.exe", L"") == program);
    assert(identity::WindowKey(L"Other\nApp", program).empty());

    const std::wstring folder = L"TaskbarFolders.example";
    Folder view{drive + L"\\Groups\\Work", {L"B.lnk", L"A.lnk", L"C.lnk"}, {L"Outside.lnk"}, true};
    const auto a = view.path + L"\\A.lnk", b = view.path + L"\\B.lnk", c = view.path + L"\\C.lnk";
    const auto take = Command(TakeOut(1));
    const unsigned popup = kPinned | kFolder, menu = kPinned | kFolderMenu | kUngroupAllowed;
    Folder page;
    assert(page.Read(view.Encode()) && page.path == view.path && page.links == view.links &&
           page.outside == view.outside);
    assert(!page.Read(view.path + L"|bad"));
    assert(Resolve(view, kFolder, take).links.empty());
    assert(Resolve(view, popup, Command::kUngroup).links.empty());
    assert(Resolve(view, menu, take).links.empty());
    assert(Resolve(view, popup, Command(TakeOut(3))).links.empty());
    assert(Resolve(view, popup, Command::kUnpin).links.empty());

    pins::Order source;
    source.Seed({L"First", folder, L"Last"});
    source.items.push_back({L"Running", {}});
    auto order = source;
    auto edit = Resolve(view, popup, take);
    assert(!edit.replace && edit.links.size() == 1 && edit.links.front() == a);
    assert(Extract(order, folder, edit.links, edit.replace));
    assert(order.custom && order.pinned == 4 && order.Find(folder) == 1 && order.Find(a) == 2);
    assert(order.items[2].path == a && order.Find(L"Running") == order.pinned);
    edit = Resolve(view, menu, Command::kUngroup);
    assert(edit.replace && edit.links == std::vector<std::wstring>({b, a, c}));
    assert(Extract(order, folder, edit.links, edit.replace));
    assert(order.pinned == 5 && order.Find(b) == 1 && order.Find(c) == 2 && order.Find(a) == 3);
    assert(order.Find(folder) >= order.pinned && order.Find(L"Running") >= order.pinned);
    assert(!Extract(order, folder, {a}, false));

    view.links.pop_back();
    edit = Resolve(view, popup, Command(TakeOut(0)));
    assert(edit.replace && edit.links == std::vector<std::wstring>({a, b}));
    view.complete = false;
    assert(Resolve(view, menu, Command::kUngroup).links.empty());
    assert(!Resolve(view, popup, take).replace);
    auto invalid = source;
    assert(!Extract(invalid, folder, {a, program}, true));
    assert(!source.custom && source.pinned == 3 && source.Find(folder) == 1);
    auto full = source;
    while (full.pinned < 512) {
        const auto id = L"Entry" + std::to_wstring(full.pinned);
        full.items.push_back({id, {}});
        assert(full.Change(pins::Action::kPin, id));
    }
    auto trial = full;
    assert(!Extract(trial, folder, {a, b}, true));
    assert(full.pinned == 512 && full.Find(folder) == 1 && full.Find(a) == full.items.size());
    // Both orientations use the same distance measured from the near edge. A target's
    // identity must survive moving past it and returning over its displaced position.
    for (int direction : {-1, 1}) {
        for (int delay : {100, 250, 3000}) {
            folder_drag::Preview feedback;
            const int origin = 4, next = origin + direction;
            auto move = [&](float share, int ms, bool eligible = true) {
                return feedback.Move(origin, next, direction > 0 ? share : 1 - share, eligible, ms, delay);
            };
            move(.24f, 1);
            assert(feedback.slot == origin && feedback.target == -1);
            assert(move(.25f, 10) && feedback.target == next);
            assert(!feedback.Advance(delay + 9, delay));
            assert(feedback.Advance(delay + 10, delay) && feedback.armed);
            assert(!move(.75f, delay + 11) && feedback.armed);
            assert(move(.76f, delay + 12) && !feedback.armed && feedback.slot == next);
            assert(feedback.Original(origin, next) == origin);
            feedback.Move(origin, origin, .5f, true, delay + 90, delay);
            assert(feedback.target == next && !feedback.armed);
            feedback.Move(origin, origin, .5f, false, delay * 3, delay);
            assert(!feedback.armed && feedback.target == -1);
            move(.5f, 4 * delay);
            move(.10f, 5 * delay - 1);
            move(.5f, 5 * delay);
            assert(!feedback.Advance(6 * delay - 1, delay));
            assert(feedback.Advance(6 * delay, delay));
            feedback.Move(origin, -1, 0, false, 7 * delay, delay);
            assert(feedback.target == -1 && feedback.slot == -1 && !feedback.armed);
        }
    }
    puts("folder pins: passed");
}
