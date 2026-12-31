// SPDX-License-Identifier: GPL-3.0-only
// No window or running taskbar required. Link edit_layout.cpp and edit_parts.cpp with host/json.cpp and host/util.cpp.
#include <cassert>
#include <cstdio>

#include "../own/src/edit_layout.h"
#include "../own/src/pill.h"
#include "../host/json.h"

namespace {

using namespace own;
using host::json::Value;

Value Read(const edit::Layout& layout) {
    Value parsed;
    const auto text = layout.Text();
    assert(text.size() <= edit::kMapBytes - edit::kHeaderBytes);
    assert(host::json::Parse(text, parsed));
    return parsed;
}

void Rect(const Value& v, LONG l, LONG t, LONG r, LONG b) {
    assert(v.items.size() == 4);
    assert(v.items[0].i == l && v.items[1].i == t && v.items[2].i == r && v.items[3].i == b);
}

void Bar() {
    const RECT screen{-1920, -40, 0, 1040}, strip{-1920, -40, 0, 44};
    edit::Layout frame(edit::View::kBar, Edge::kTop, 144, screen, strip);
    Shown shown;
    const std::wstring folder = L"\u2605 \"A\"";
    shown.buttons.resize(2);
    shown.buttons[0].app = {.id = L"sample.app", .name = L"Sample"};
    shown.buttons[1].app = {.id = L"sample.folder", .name = folder, .folder = true};
    shown.signs.push_back({system_signs::Kind::kVolume});
    shown.tray.push_back({.tip = L"Tray\nitem"});
    frame.Bar({-400, -37, 50, 41},
              {{Part::kStart, 0, {0, 0, 60.25f, 78}},
               {Part::kApp, 0, {60.25f, 0, 60, 78}, L"Window title"},
               {Part::kApp, 1, {120.25f, 0, 60, 78}},
               {Part::kUsage, 0, {190, 0, 35, 78}},
               {Part::kUsage, 1, {235, 0, 35, 78}},
               {Part::kTray, 0, {270, 0, 24, 78}},
               {Part::kSign, 0, {294, 0, 24, 78}},
               {Part::kSong, 0, {318, 0, 60, 78}},
               {Part::kSongKey, 0, {378, 0, 24, 78}},
               {Part::kClock, 0, {402, 0, 48, 78}}},
              shown);
    const auto out = Read(frame);
    assert(out.Get(L"mode").i == 1 && out.Get(L"edge").i == 1 && out.Get(L"dpi").i == 144 && out.Get(L"there").b);
    Rect(out.Get(L"taskbar"), -1920, -40, 0, 44);
    const auto& p = out.Get(L"parts").items;
    assert(p.size() == 8 && p[0].Get(L"id").s == L"bar");
    Rect(p[0].Get(L"rect"), -400, -37, 0, 41);
    assert(p[1].Get(L"id").s == L"start" && p[2].Get(L"name").s == L"sample.app");
    Rect(p[2].Get(L"rect"), -339, -37, -279, 41);
    assert(p[3].Get(L"id").s == L"folder" && p[3].Get(L"name").s == folder);
    assert(p[4].Get(L"id").s == L"usage");
    Rect(p[4].Get(L"rect"), -210, -37, -130, 41);
    assert(p[5].Get(L"id").s == L"tray.app" && p[5].Get(L"name").s == L"Tray\nitem");
    assert(p[6].Get(L"id").s == L"tray.volume" && p[7].Get(L"id").s == L"media");
    Rect(p[7].Get(L"rect"), -82, -37, 0, 41);
}

void Islands() {
    const RECT screen{0, -1440, 2560, 0};
    edit::Layout frame(edit::View::kIsland, Edge::kRight, 192, screen, {2448, -1440, 2560, 0});
    frame.Island(L"island", {2490, -900, 2560, -600}, {{L"clock", 20.5f, 70.5f}, {L"media", 90, 145}});
    frame.Island(L"island.start", {2490, -1440, 2560, -1320}, {{L"usage", -10, 60}});
    frame.Island(L"island.end", {2490, -150, 2560, 0}, {{L"memory", 4, 50}, {L"cpu", 64, 160}});
    const auto out = Read(frame);
    assert(out.Get(L"mode").i == 2 && out.Get(L"edge").i == 4 && out.Get(L"dpi").i == 192);
    const auto& p = out.Get(L"parts").items;
    assert(p.size() == 8 && p[3].Get(L"id").s == L"island.start" && p[5].Get(L"id").s == L"island.end");
    Rect(p[1].Get(L"rect"), 2490, -880, 2560, -829);
    Rect(p[4].Get(L"rect"), 2490, -1440, 2560, -1380);
    Rect(p[7].Get(L"rect"), 2490, -86, 2560, 0);
    edit::Layout bottom(edit::View::kIsland, Edge::kBottom, 120, screen, {0, -70, 2560, 0});
    bottom.Island(L"island", {100, -44, 300, 0}, {{L"clock", 10, 65}});
    const auto horizontal = Read(bottom);
    assert(horizontal.Get(L"edge").i == 2);
    Rect(horizontal.Get(L"parts").items[1].Get(L"rect"), 110, -44, 165, 0);
}

void VisiblePage() {
    const RECT strip{0, -1200, 56, 0};
    edit::Layout frame(edit::View::kBar, Edge::kLeft, 144, strip, strip);
    Shown shown;
    shown.buttons.resize(4);
    auto& app = shown.buttons[3];
    app.app.id = L"Sample";
    app.windows = {{.app = L"Other", .arrival = 1}, {.app = L"Sample", .arrival = 2}, {.app = L"Sample", .arrival = 3}};
    frame.Bar(strip,
              {{Part::kSign, -1, {0, 0, 56, 24}, kPrevious},
               {Part::kApp, 3, {0, 24, 56, 62}},
               {Part::kSign, -2, {0, 1176, 56, 24}, kNext, false}},
              shown, 1, [](const AppWindow& w) { return w.arrival != 2; });
    const auto out = Read(frame);
    const auto& p = out.Get(L"parts").items;
    assert(out.Get(L"page").i == 1 && p.size() == 4 && p[1].Get(L"id").s == L"page.previous");
    Rect(p[1].Get(L"rect"), 0, -1200, 56, -1176);
    assert(p[2].Get(L"name").s == app.app.id && p[2].Get(L"arrival").i == 3);
    Rect(p[2].Get(L"rect"), 0, -1176, 56, -1114);
    assert(p[3].Get(L"id").s == L"page.disabled");
}

void NoTargets() {
    const RECT screen{0, 0, 1920, 1080}, strip{0, 0, 56, 1080};
    edit::Layout frame(edit::View::kIsland, Edge::kLeft, 96, screen, strip);
    const auto empty = Read(frame);
    assert(empty.Get(L"edge").i == 3 && !empty.Get(L"there").b && empty.Get(L"parts").items.empty());
    edit::Layout bar(edit::View::kBar, Edge::kLeft, 96, screen, strip);
    bar.Body(L"bar", strip);
    bar.Part(L"app", strip, std::wstring(edit::kMapBytes / 2, L'\u2605'));
    const auto overflow = Read(bar);
    assert(!overflow.Get(L"there").b && overflow.Get(L"parts").items.empty());
    Rect(overflow.Get(L"taskbar"), 0, 0, 56, 1080);
}

}  // namespace

int main() {
    Bar();
    VisiblePage();
    Islands();
    NoTargets();
    std::puts("edit layout: bar, islands and empty/oversized frames passed");
}
