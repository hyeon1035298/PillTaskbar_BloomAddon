// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "pill.h"

#include <algorithm>
#include <cmath>

namespace own::pill_detail {

// DIPs, those of the add-on's pill.
inline constexpr float kMargin = 2, kPadding = 11, kStart = 47, kTrayCell = 32, kTrayIcon = 16, kBadge = 16,
                       kProgress = 3, kProgressInset = 7, kStack = 3, kFlower = 30, kFlowerSquare = 72;
inline constexpr float kBeforeClock = 8;  // between the tray and the clock
inline constexpr float kDesktopCell = 14, kShellIcon = 20;
inline constexpr float kWidgetIcon = 25;
inline constexpr float kChevronInk = 12;  // width of the 14 DIP chevron

inline constexpr UINT_PTR kLeaveTimer = 1, kShowTimer = 3, kMissedTimer = 4;
inline constexpr UINT_PTR kSongTimer = 20;
inline constexpr UINT_PTR kTurnTimer = 73;
inline constexpr UINT_PTR kAppLightTimer = 74;
inline constexpr UINT_PTR kPopupTimer = 75;
inline constexpr UINT_PTR kProgressTimer = 76;
inline constexpr UINT_PTR kButtonsTimer = 77;
inline constexpr UINT_PTR kReceiveTimer = 78;
inline constexpr UINT kButtonsRetryMs = 1500;
inline constexpr UINT kProgressFrameMs = 33;  // a short way at a slow pace, on a bar of three DIPs
inline constexpr UINT kPopupCheckMs = 100;
inline constexpr UINT kAppFrameMs = 16;
inline constexpr float kPageButton = 34;
inline constexpr UINT kTurnMs = 400;
inline constexpr UINT kMissedMs =
    1200;  // the pointer that brought the pill out has reached it by then, or went elsewhere
inline constexpr DWORD kFrameMs = 10;   // where Windows does not tell its frames
inline constexpr int kStrip = 2;        // pixels at the edge
inline constexpr float kSongApart = 4;  // DIPs, from what is beside it
inline constexpr float kCallIcon = 26, kCallText = 13.5f, kCallSideText = 11.5f, kCallGap = 8, kMicSide = 32;
inline constexpr UINT kCallTickMs = 1000;
inline constexpr int kClockWeight = 600;
inline constexpr float kPanelCorner = 28;  // Corners::panel for which the corner setting is the pill's corner as it is
inline constexpr double kTold = 1.25;      // the least contrast between the flower and its middle

inline constexpr float kWindowsSquare = 24, kWindowsMarkSize = 26;

inline int WidgetSide(float room, float scale) {
    return int(std::lround(std::min(std::max(1.f, room - 2 * scale), kWidgetIcon * scale)));
}

// Reserve a one-DIP rim and three DIPs of air on each side. A short bar keeps its configured
// spacing around the icon that actually fits, not around its uncut size.
inline int AppSide(const Options& options) {
    constexpr int kInset = int(kMargin) + 1 + 3;
    return std::min(options.icon, std::max(8, options.height - 2 * kInset));
}

inline int PlateSide(const Options& options) {
    return AppSide(options) + std::max(options.spacing - 4, 0);
}

inline RECT Whole(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    return info.rcMonitor;
}

// Match before replacing Shown. A tray update can remove one owner and give its old slot to another.
inline int Match(const Item& item, const Shown& old, const Shown& next) {
    const int index = item.index;
    auto find = [](const auto& list, auto same) {
        auto it = std::find_if(list.begin(), list.end(), same);
        return it == list.end() ? -1 : int(it - list.begin());
    };
    switch (item.part) {
        case Part::kApp:
            return find(next.buttons, [&](const Button& b) { return old.buttons[index].app.id == b.app.id; });
        case Part::kTray: {
            const auto& icon = old.tray[index];
            return find(next.tray, [&](const TrayIcon& i) { return i.registration == icon.registration; });
        }
        case Part::kSign:
            return find(next.signs, [&](const auto& sign) { return sign.kind == old.signs[index].kind; });
        case Part::kUsage: {
            const auto& m = old.meters[index];
            const auto same = [&](const auto& meter) {
                return !m.id.empty() ? m.id == meter.id : m.title == meter.title && m.icon == meter.icon;
            };
            if (index < int(next.meters.size()) && same(next.meters[index])) return index;
            return find(next.meters, same);
        }
        default:
            return index;
    }
}

}  // namespace own::pill_detail
