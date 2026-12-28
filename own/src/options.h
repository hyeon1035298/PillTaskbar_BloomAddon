// SPDX-License-Identifier: GPL-3.0-only
// How the taskbar is to be: what the add-on's settings say (settings.cpp) and what the command line changes of it.
#pragma once

#include <string>
#include <vector>

#include "bloom_accent.h"
#include "bloom_look.h"
#include "edge.h"

namespace own {

enum class Align { kCenter, kStart, kEnd };
enum class StartButton { kWindows, kHidden, kBloom };
enum class Clock { kTimeDate, kTime, kHidden };

// The starting values are the add-on's defaults. Lengths are DIPs, times milliseconds, and -1 stands for Windows' own.
struct Options {
    Edge edge = Edge::kBottom;
    Align align = Align::kCenter;
    bloom::Style style = bloom::Style::kDefault;
    bool dark = true, glass = true;
    int tint = 50;  // percent, 50 is the look's own
    int corner = 25;
    bloom::AccentPair accent = bloom::kDefaultAccent;
    int height = 56, icon = 32, spacing = 14;
    StartButton start = StartButton::kBloom;
    Clock clock = Clock::kTime;
    bool clock12 = false;
    bool volume = false, network = false, battery = false, language = false;  // shown in the tray
    bool hides = false;                                                       // at its edge
    int revealZone = 100;                                                     // percent of the edge
    int showDelay = -1, hideDelay = -1, slideMs = 0;                          // 0: the look's own spring
    bool slides = true, staysOnFlash = true;
    bool usage = true, usageBrand = true, usageLeft = false;
    bloom::UsageShape usageShape = bloom::UsageShape::kRuler;
    int usageBefore = 14, usageAfter = 14;
    std::vector<std::wstring> usageHidden;  // the IDs of accounts taken off the pill
    bool folders = true;
    std::wstring foldersPath = L"%USERPROFILE%\\TaskbarFolders";
    bool island = false, islandWhite = false, islandClock = true, islandUsage = true, islandClick = false;
    int islandHeight = 35, islandSee = 0, islandHoverSee = 100, islandText = 100;  // See: percent of what is behind it

    std::wstring data;       // the add-on's data folder, where its settings are
    std::wstring usageFile;  // what Bloom writes about the AI accounts
    bool launches = true;    // drills: an app would open on the desktop the user works on
    std::wstring picture;    // drills only: a file that gets every drawing

    bool operator==(const Options&) const = default;
};

// The look with the pill's own tint over its glass.
inline bloom::Look LookOf(const Options& o) {
    return bloom::TintAt(bloom::LookFor(o.style, o.dark), o.tint / 100.0);
}

}  // namespace own
