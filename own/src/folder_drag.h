// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "pins.h"

namespace own::folder_drag {

// The centre half of a neighbour is a merge target. Let the pointer traverse the near
// quarter first without displacing the very neighbour the user is trying to reach.
constexpr float kEdge = .25f;  // also the edges of a drop into an existing folder
constexpr bool Middle(float share) {
    return share >= kEdge && share <= 1 - kEdge;
}

struct Destination {
    std::wstring id;
    bool into = false, after = false;
    RECT box{};  // of that button, on the screen
};

// What the page of a folder asks the bar about: the point where it holds an app, and a window of that app where one is
// open. A window's handle fits into 32 bits.
struct Held {
    POINT at{};
    HWND window = nullptr;

    WPARAM Pack() const { return WPARAM(HandleToULong(window)) << 32 | DWORD(MAKELONG(at.x, at.y)); }
    static Held Read(WPARAM asked) {
        return {{short(LOWORD(asked)), short(HIWORD(asked))}, HWND(LongToHandle(LONG(asked >> 32)))};
    }
};

// What letting go of it there would do, and where on the screen the app goes then. The bar answers the page with it in
// one number. Zero is no answer.
enum class Landing : unsigned { kUnknown, kBack, kInto, kBetween, kBeside, kScreen };
struct Spot {
    Landing landing = Landing::kUnknown;
    POINT at{};

    UINT_PTR Pack() const { return UINT_PTR(landing) << 32 | DWORD(MAKELONG(at.x, at.y)); }
    static Spot Read(UINT_PTR answer) {
        return {Landing(answer >> 32), {short(LOWORD(answer)), short(HIWORD(answer))}};
    }
};

struct Preview {
    int slot = -1;    // current placeholder, before the pointer crosses the far quarter
    int target = -1;  // original button index, not its displaced slot
    ULONGLONG since = 0;
    bool armed = false;

    int Original(int from, int number) const {
        return slot < 0 ? number : int(pins::Move{size_t(from), size_t(slot)}.Source(size_t(number)));
    }

    bool Advance(ULONGLONG now, int delay) {
        if (target < 0 || armed || now - since < ULONGLONG(delay)) return false;
        armed = true;
        return true;
    }

    bool Move(int from, int to, float share, bool mayMerge, ULONGLONG now, int delay) {
        const int old = slot < 0 ? from : slot;
        int next = -1;
        const float along = to < old ? 1 - share : share;
        if (mayMerge && to >= 0 && old != to && along >= 0 && along <= 1 - kEdge) {
            if (Middle(along)) next = Original(from, to);
            slot = old;
        } else {
            slot = to;
        }
        const bool changed = target != next;
        if (changed) {
            target = next;
            since = now;
            armed = false;
        }
        return Advance(now, delay) || changed || slot != old;
    }
};

}  // namespace own::folder_drag
