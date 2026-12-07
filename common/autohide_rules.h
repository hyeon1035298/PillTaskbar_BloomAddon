// SPDX-License-Identifier: GPL-3.0-only
//
// Auto-hide's rules that need no taskbar: where along an edge the pointer may
// bring a hidden taskbar out, how long the trays' own timers wait, and how long
// the slides and the island's morph take. The mod's autohide and island parts
// and the host's --self-test share them.
//
// A taskbar comes out one of two ways on Windows 11 24H2. The XAML taskbar's
// view coordinator plays its expand and collapse animations; the legacy trays
// (TrayUI for the primary taskbar, CSecondaryTray for the others) move the
// window itself, which is what a taskbar at the top or a side does. Each
// setting below is applied on both ways.

#pragma once

#include <windows.h>

#include <algorithm>

namespace autohide_rules {

// The end of the edge the reveal zone runs from: around its middle, or from the
// end the pill is set against (pill.align left and right read as the top and
// the bottom on a side taskbar).
enum class From { kMiddle, kStart, kEnd };

// True if `along` (the pointer's x on a top or bottom taskbar, its y on a side
// one) is beside the reveal zone: `zone` percent of the edge [start, end).
// 100 is the whole edge.
inline bool OutsideZone(int along, int start, int end, int zone, From from) {
    if (zone >= 100) {
        return false;
    }
    int length = end - start;
    switch (from) {
        case From::kStart:
            return along >= end - MulDiv(length, 100 - zone, 100);
        case From::kEnd:
            return along < start + MulDiv(length, 100 - zone, 100);
        default: {
            int margin = MulDiv(length, 100 - zone, 200);
            return along < start + margin || along >= end - margin;
        }
    }
}

// The legacy trays' timers on the taskbar window (taskbar.dll 10.0.26100):
// TrayUI::SetUnhideTimer arms kTrayUnhideTimer at 50 ms as the pointer rests on
// a hidden taskbar's edge strip, and its tick brings the taskbar out;
// TrayUI::_SetAutoHideTimer arms kTrayHideTimer at 500 ms while it is out, and
// each tick takes it in once the pointer has left. CSecondaryTray::_OnTimer
// handles the same two.
constexpr UINT_PTR kTrayHideTimer = 2;
constexpr UINT_PTR kTrayUnhideTimer = 3;
constexpr UINT kTrayHideMs = 500;
// The hide check runs all the while the taskbar is out: never more often.
constexpr UINT kMinHideCheckMs = 50;

// The wait a tray timer is armed with: the set delay, -1 keeping the tray's
// own (`stock`). On the trays the hide delay is how often the pointer is
// looked for, so the taskbar goes in within that time of the pointer leaving.
inline UINT TrayTimerElapse(UINT_PTR id, UINT stock, int showDelay, int hideDelay) {
    if (id == kTrayUnhideTimer && showDelay >= 0) {
        return std::max<UINT>((UINT)showDelay, USER_TIMER_MINIMUM);
    }
    if (id == kTrayHideTimer && hideDelay >= 0) {
        return std::max<UINT>((UINT)hideDelay, kMinHideCheckMs);
    }
    return stock;
}

// TrayUI::SlideWindow's own lengths, out and in. It times its steps by
// GetTickCount until that many milliseconds have passed.
constexpr int kStockSlideShowMs = 200;
constexpr int kStockSlideHideMs = 400;

// The length a tray's slide plays for (ms): 0 for none (it jumps), also while the
// island stands in for the taskbar (its morph is then the only motion, as on a PC
// whose taskbar animations are off), else the set animation length, or its own
// with none set.
inline int TraySlideMs(bool show, bool slide, int animation, bool underIsland) {
    if (!slide || underIsland) {
        return 0;
    }
    return animation > 0 ? animation : show ? kStockSlideShowMs : kStockSlideHideMs;
}

// What GetTickCount tells a slide that started at `start` and plays for
// `targetMs` instead of `stockMs`: its time runs faster or slower by as much,
// so its loop ends after `targetMs`.
inline DWORD SlideClock(DWORD start, DWORD now, int stockMs, int targetMs) {
    if (targetMs <= 0 || targetMs == stockMs) {
        return now;
    }
    return start + (DWORD)((ULONGLONG)(DWORD)(now - start) * (ULONGLONG)stockMs / (ULONGLONG)targetMs);
}

// The length the XAML taskbar's expand or collapse animation gets (ms), 0 for
// its own: the set length; with none set and the island morphing, the morph's
// (`morphMs`); 1 with the slide off, and for an expand the island stands in
// for (the taskbar is in place at once, for the island to fade onto).
inline int XamlSlideMs(bool expand, bool underIsland, int animation, bool island, bool morph, bool slide, int morphMs) {
    int ms = animation;
    if (ms == 0 && island && morph) {
        ms = morphMs;
    }
    if (!slide || (expand && underIsland)) {
        ms = 1;
    }
    return ms;
}

// The island's morph into the pill and back (ms): the set animation length, or
// its own (`morphMs`); 1 with the morph off, which shows the end at once.
inline int MorphMs(int animation, bool morph, int morphMs) {
    if (!morph) {
        return 1;
    }
    return animation > 0 ? animation : morphMs;
}

// The island's text size: `basis` (a share of its height) at `percent`.
inline double TextScale(double basis, int percent) {
    return percent == 100 ? basis : basis * percent / 100.0;
}

}  // namespace autohide_rules
