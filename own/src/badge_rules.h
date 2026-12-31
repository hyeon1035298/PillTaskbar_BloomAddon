// SPDX-License-Identifier: GPL-3.0-only
// ITaskbarList3's rules for a button's progress bar and overlay icon: what a message changes for its window, which of
// several windows the button shows, and which part of the bar is lit. No windows and no drawing.
#pragma once

#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "front.h"

namespace own::badge {

inline constexpr LPARAM kFull = 0xFFFE;  // 100 % as SetProgressValue sends it

// A state that comes first hides the others of its button. Flags that are not one of the four count as none.
inline constexpr UINT kByRank[] = {TBPF_ERROR, TBPF_PAUSED, TBPF_NORMAL, TBPF_INDETERMINATE};

inline bool Stopped(const Badge& b) {
    return b.progressState & (TBPF_ERROR | TBPF_PAUSED);
}

// Both tell whether anything changed: an app may repeat the same value many times a second.
inline bool TakeState(Badge& b, UINT flags) {
    const auto known = std::find_if(std::begin(kByRank), std::end(kByRank), [&](UINT state) { return flags & state; });
    const UINT state = known == std::end(kByRank) ? UINT(TBPF_NOPROGRESS) : *known;
    const Badge before{.progressState = b.progressState, .progress = b.progress, .measured = b.measured};
    b.progressState = state;
    // What has ended, or has no measure, leaves no number behind for the next bar.
    if (state == TBPF_NOPROGRESS || state == TBPF_INDETERMINATE) {
        b.progress = 0;
        b.measured = false;
    }
    return before.progressState != b.progressState || before.progress != b.progress || before.measured != b.measured;
}

inline bool TakeValue(Badge& b, LPARAM value) {
    const int percent = int((std::clamp<LPARAM>(value, 0, kFull) * 100 + kFull / 2) / kFull);
    const UINT state = Stopped(b) ? b.progressState : UINT(TBPF_NORMAL);
    if (b.measured && b.progress == percent && b.progressState == state) return false;
    b.progress = percent;
    b.measured = true;
    b.progressState = state;
    return true;
}

// The window's button is gone. Windows gives it a new and empty one when it is back.
inline void Clear(Badge& b) {
    b.overlay.reset();
    b.overlayText.clear();
    TakeState(b, TBPF_NOPROGRESS);
}

// The windows whose bar and whose icon the button shows, or null.
struct Choice {
    const Badge* progress = nullptr;
    const Badge* overlay = nullptr;
};

inline Choice Choose(const std::vector<Badge>& badges) {
    // Less is shown first: by state, and then the least progress. One without a number gives way to one that has it.
    const auto order = [](const Badge& b) {
        return std::pair{std::find(std::begin(kByRank), std::end(kByRank), b.progressState),
                         b.measured ? b.progress : 101};
    };
    Choice c;
    for (const Badge& b : badges) {
        if (b.progressState != TBPF_NOPROGRESS && (!c.progress || order(b) < order(*c.progress))) c.progress = &b;
        // The last one that came. Once it is taken back, the one before it that is still there.
        if (b.overlay && (!c.overlay || b.overlayTurn > c.overlay->overlayTurn)) c.overlay = &b;
    }
    return c;
}

struct Span {
    float from, to;
};

// The lit part of a bar, 0 to 1 along it. `least` is a round dot's share of the bar, the smallest part that can be
// seen. `ms` runs on while the bar may move, and is negative while it may not.
inline Span Lit(const Badge& b, float least, double ms) {
    constexpr float kPiece = 0.4f, kUnknown = 0.5f;
    constexpr double kCycleMs = 1600;
    least = std::min(least, kPiece);
    if (b.progressState == TBPF_INDETERMINATE) {
        // At rest it lies in the middle, where no bar with a number begins.
        if (ms < 0) return {0.5f - kPiece / 2, 0.5f + kPiece / 2};
        const float from = std::lerp(least - kPiece, 1 - least, float(std::fmod(ms, kCycleMs) / kCycleMs));
        return {std::max(from, 0.0f), std::min(from + kPiece, 1.0f)};
    }
    // An operation that stopped before it had a number shows its colour on half a bar, and at 0 % on a dot.
    const float share = b.measured ? float(b.progress) / 100 : Stopped(b) ? kUnknown : 0;
    return {0, share > 0 || Stopped(b) ? std::max(share, least) : 0};
}

// Where a bar lies next to the overlay icon that starts at `icon`: its right end gives way, `gap` before the icon. To
// stay `least` long it takes the gap too, and then begins further left, down to `edge`.
inline Span Beside(Span bar, float icon, float gap, float least, float edge) {
    bar.to = std::min(bar.to, std::max(icon - gap, std::min(icon, bar.from + least)));
    bar.from = std::max(std::min(bar.from, bar.to - least), edge);
    return bar;
}

}  // namespace own::badge
