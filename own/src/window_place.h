// SPDX-License-Identifier: GPL-3.0-only
// Where the window of an app goes that is dragged off the bar and let go over a screen, and its way there.
#pragma once

#include <windows.h>

namespace own::window_place {

enum class Zone { kFull, kLeft, kTop, kRight, kBottom };

// The middle half of a screen each way is for all of it. Past that the nearest side takes its half.
constexpr Zone ZoneAt(POINT at, const RECT& screen) {
    const float x = float(at.x - screen.left) / float(screen.right - screen.left) - .5f;
    const float y = float(at.y - screen.top) / float(screen.bottom - screen.top) - .5f;
    const float across = x < 0 ? -x : x, down = y < 0 ? -y : y;
    constexpr float kMiddle = .25f;
    if (across <= kMiddle && down <= kMiddle) return Zone::kFull;
    if (across > down) return x < 0 ? Zone::kLeft : Zone::kRight;
    return y < 0 ? Zone::kTop : Zone::kBottom;
}

// Two halves meet at the same pixel.
constexpr RECT PlaceIn(const RECT& work, Zone zone) {
    const LONG x = work.left + (work.right - work.left) / 2, y = work.top + (work.bottom - work.top) / 2;
    switch (zone) {
        case Zone::kLeft:
            return {work.left, work.top, x, work.bottom};
        case Zone::kTop:
            return {work.left, work.top, work.right, y};
        case Zone::kRight:
            return {x, work.top, work.right, work.bottom};
        case Zone::kBottom:
            return {work.left, y, work.right, work.bottom};
        default:
            return work;
    }
}

struct Target {
    HMONITOR monitor = nullptr;
    Zone zone = Zone::kFull;
    bool operator==(const Target&) const = default;
};

// Not a window of a program that runs with more rights, nor one that no longer answers.
bool Movable(HWND window);

// Moves the window there. A minimised one opens in its new place. Another program answers when it can, so this goes on
// after the call.
void Put(HWND window, Target target);

}  // namespace own::window_place
