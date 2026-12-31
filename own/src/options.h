// SPDX-License-Identifier: GPL-3.0-only
// How the taskbar is to be: what the add-on's settings say (settings.cpp) and what the command line changes of it.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "bar_defaults.h"
#include "bloom_accent.h"
#include "bloom_look.h"
#include "edge.h"
#include "taskbar_environment.h"

namespace own {

enum class Align { kCenter, kStart, kEnd };
enum class StartButton { kWindows, kHidden, kBloom };
enum class Clock { kTimeDate, kTime, kHidden };
// The islands of one edge: one with a place of its own, and those in the corner where the edge begins and where it
// ends.
enum class Slot { kMiddle, kStart, kEnd };

// Where on a monitor's edge its island is, in thousandths: along the top or the bottom, and along a side.
struct IslandPlace {
    int x = 500, y = 500;
    bool operator==(const IslandPlace&) const = default;
};

constexpr Align AlignNamed(std::wstring_view name) {
    return name == L"left" ? Align::kStart : name == L"right" ? Align::kEnd : Align::kCenter;
}

constexpr Clock ClockNamed(std::wstring_view name) {
    return name == L"hidden" ? Clock::kHidden : name == L"timeDate" ? Clock::kTimeDate : Clock::kTime;
}

constexpr Slot SlotNamed(std::wstring_view name) {
    return name == L"left" ? Slot::kStart : name == L"right" ? Slot::kEnd : Slot::kMiddle;
}

constexpr StartButton StartNamed(std::wstring_view name) {
    return name == L"windows" ? StartButton::kWindows : name == L"hidden" ? StartButton::kHidden : StartButton::kBloom;
}

// Lengths are DIPs, times milliseconds, and -1 stands for Windows' own.
inline constexpr int kNeutralTint = 50;

struct Options {
    Edge edge = EdgeNamed(defaults::pill_edge.value);
    bool windowsEdge = std::wstring_view(defaults::pill_edge.value) ==
                       L"windows";  // follow each Windows taskbar unless its monitor has an override
    bool thisMonitor =
        defaults::taskbar_thisMonitor.value;  // keep pins everywhere, limit window groups to their own display
    Align align = AlignNamed(defaults::pill_align.value);
    bloom::Style style = bloom::StyleOf(std::wstring_view(defaults::pill_uiStyle.value));
    bool dark = true;
    bool glass = defaults::pill_glass.value;
    int tint = defaults::pill_tintOpacity.value;
    int blur = defaults::pill_blur.value;
    int see = bloom::kOwnSee, cards = bloom::kOwnCards;
    bool roaming = false;  // the installed bar reads Bloom's own settings, separate from this add-on's
    int corner = defaults::pill_cornerRadius.value;
    bloom::AccentPair accent = bloom::kDefaultAccent;
    int height = defaults::size_taskbarHeight.value;
    int icon = defaults::size_iconSize.value;
    int spacing = defaults::size_iconSpacing.value;
    StartButton start = StartNamed(defaults::start_mode.value);
    bool hideSearch = defaults::search_hidden.value;
    Clock clock = ClockNamed(defaults::tray_clock.value);
    bool clock12 = std::wstring_view(defaults::tray_clockFormat.value) == L"h12";
    bool volume = !defaults::tray_hideVolume.value;
    bool network = !defaults::tray_hideNetwork.value;
    bool battery = !defaults::tray_hideBattery.value;
    bool language = !defaults::tray_hideLanguageBar.value;  // shown in the tray
    bool microphone = !defaults::tray_hideMicrophone.value;
    bool location = !defaults::tray_hideLocation.value;
    bool bell = std::wstring_view(defaults::tray_bell.value) != L"hidden";
    bool bellWhenNew = std::wstring_view(defaults::tray_bell.value) == L"whenNew";
    bool languageExtras = !defaults::tray_hideLanguageExtras.value;
    bool studio = !defaults::tray_hideStudioEffects.value;
    bool recall = !defaults::tray_hideRecall.value;
    bool copilot = !defaults::tray_hideCopilot.value;
    bool hides = false;  // at its edge
    bool followWindowsHide =
        defaults::autohide_enabled.value;                  // unless this bar's own auto-hide was explicitly disabled
    int revealZone = defaults::autohide_revealZone.value;  // percent of the edge
    int showDelay = defaults::autohide_showDelay.value;
    int hideDelay = defaults::autohide_hideDelay.value;
    int slideMs = defaults::autohide_animation.value;  // 0: the look's own spring
    bool slides = defaults::autohide_slide.value;
    bool staysOnFlash = defaults::autohide_keepHiddenOnFlash.value;
    bool islandMorph = defaults::island_morph.value;
    bool keepHiddenForBloom = defaults::autohide_keepHiddenForBloom.value;
    bool usage = defaults::usage_enabled.value;
    bool usageBrand = std::wstring_view(defaults::usage_logoColor.value) != L"mono";
    bool usageLeft = false;
    bloom::UsageShape usageShape = bloom::UsageShape::kLine;
    int usageBefore = defaults::usage_gapBefore.value;
    int usageAfter = defaults::usage_gapAfter.value;
    bool media = defaults::media_enabled.value;  // the song that plays
    bool discord = defaults::calls_discord.value;
    int mediaWidth = defaults::media_maxWidth.value;     // of its title at most
    bloom::UsageShape gauge = bloom::UsageShape::kLine;  // of a level that has no shape of its own
    std::vector<std::wstring> usageHidden;               // the IDs of accounts taken off the pill
    bool folders = defaults::folders_enabled.value;
    bool autoRunning = defaults::folders_autoRunning.value;
    int mergeDelay = defaults::folders_mergeDelay.value;
    bool placeWindows = defaults::taskbar_placeWindows.value;  // of running apps that are let go over a screen
    std::wstring runningName;
    std::wstring foldersPath = defaults::folders_foldersPath.value;
    bool island = false;
    bool islandWhite = std::wstring_view(defaults::island_color.value) == L"white";
    bool islandClock = defaults::island_showClock.value;
    bool islandUsage = defaults::island_showUsage.value;
    bool islandClick = std::wstring_view(defaults::island_reveal.value) == L"click";
    bool islandMedia = defaults::island_showMedia.value;
    bool islandMemory = defaults::island_showMemory.value;
    bool islandCpu = defaults::island_showCpu.value;
    Slot islandClockAt = SlotNamed(defaults::island_clockAt.value);
    Slot islandMediaAt = SlotNamed(defaults::island_mediaAt.value);
    Slot islandUsageAt = SlotNamed(defaults::island_usageAt.value);
    Slot islandMemoryAt = SlotNamed(defaults::island_memoryAt.value);
    Slot islandCpuAt = SlotNamed(defaults::island_cpuAt.value);
    std::wstring islandFont = defaults::island_font.value;  // empty or unavailable: the island's own faces
    bool islandWritable = false;                       // only on the live desktop or with an explicit data directory
    bool valuesUnread = false;                         // ignore an incomplete settings snapshot
    bool prefsUnread = false;                          // keep the last positions while Bloom holds the file
    int islandWidth = defaults::island_width.value;    // of the middle one, 0: as wide as what is on it
    std::map<std::wstring, IslandPlace> islandPlaces;  // by settings::MonitorKey
    std::map<std::wstring, Edge> monitorEdges;
    int islandHeight = defaults::island_height.value;
    int islandSee = defaults::island_transparency.value;
    int islandHoverSee = defaults::island_hoverTransparency.value;
    int islandText = defaults::island_textSize.value;  // See: percent of what is behind it

    std::wstring data;       // the add-on's data folder, where its settings are
    std::wstring usageFile;  // what Bloom writes about the AI accounts
    bool launches = true;    // drills: an app would open on the desktop the user works on, and its song be read
    std::wstring picture;    // drills only: a file that gets every drawing

    void Capture(const auto& canvas, PCWSTR suffix = nullptr) const {
        bloom::taskbar_environment::Capture(picture, canvas, suffix);
    }
    bool operator==(const Options&) const = default;
};

// Bloom sets the glass and card opacity. The bar's tint adjusts that result, with 50 as neutral.
inline bloom::Look LookOf(const Options& o) {
    const auto& look = bloom::LookFor(o.style, o.dark);
    if (!o.glass) return look;
    auto glass = bloom::GlassAt(look, o.see, o.cards);
    return o.tint == kNeutralTint ? glass : bloom::TintAt(glass, o.tint / 100.0);
}

}  // namespace own
