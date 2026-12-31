// SPDX-License-Identifier: GPL-3.0-only
#include "window_place.h"

#include <dwmapi.h>

#include <algorithm>
#include <memory>

namespace own::window_place {

namespace {

constexpr UINT kStill = SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;

struct Job {
    HWND window;
    Target target;
};

// Windows adds a border to most windows that nobody sees. A place is for what is seen.
struct Frame {
    RECT all{}, seen{};

    explicit Frame(HWND window) {
        GetWindowRect(window, &all);
        if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &seen, sizeof(seen)))) seen = all;
    }

    void Move(HWND window, const RECT& to) const {
        const LONG left = to.left + all.left - seen.left, top = to.top + all.top - seen.top;
        SetWindowPos(window, nullptr, left, top, to.right + all.right - seen.right - left,
                     to.bottom + all.bottom - seen.bottom - top, kStill);
    }
};

// A window of another size than the place lies in the middle of it, but not past the edge of the screen.
RECT Middle(const RECT& place, const RECT& work, const RECT& window) {
    const auto start = [](LONG from, LONG to, LONG length, LONG first, LONG last) {
        return std::max(first, std::min(from + (to - from - length) / 2, last - length));
    };
    const LONG width = window.right - window.left, height = window.bottom - window.top;
    const LONG x = start(place.left, place.right, width, work.left, work.right);
    const LONG y = start(place.top, place.bottom, height, work.top, work.bottom);
    return {x, y, x + width, y + height};
}

// A window can take another size than it was given, and changes its own on a screen of another scale. So what is seen
// is measured after each move.
void Fit(HWND window, const RECT& place, const RECT& work, bool sizes) {
    constexpr int kSized = 2, kMoves = 4;
    for (int move = 0; move < kMoves; ++move) {
        const Frame now(window);
        const RECT to = sizes && move < kSized ? place : Middle(place, work, now.seen);
        if (EqualRect(&now.seen, &to)) return;
        now.Move(window, to);
    }
}

// Out of the minimised or maximised state, straight to the new place.
void Open(HWND window, WINDOWPLACEMENT now, const RECT& to, const MONITORINFO& info) {
    // Windows counts this rectangle from the work area, not from the screen.
    now.rcNormalPosition = to;
    OffsetRect(&now.rcNormalPosition, info.rcMonitor.left - info.rcWork.left, info.rcMonitor.top - info.rcWork.top);
    now.flags = 0;
    now.showCmd = SW_SHOWNORMAL;
    SetWindowPlacement(window, &now);
}

void Move(const Job& job) {
    MONITORINFO info{sizeof(info)};
    WINDOWPLACEMENT now{sizeof(now)};
    if (!GetMonitorInfoW(job.target.monitor, &info) || !GetWindowPlacement(job.window, &now)) return;
    const auto style = GetWindowLongPtrW(job.window, GWL_STYLE);
    const RECT& work = info.rcWork;
    const bool normal = !IsIconic(job.window) && !IsZoomed(job.window);
    if (job.target.zone == Zone::kFull && (style & WS_MAXIMIZEBOX)) {
        const bool there = MonitorFromWindow(job.window, MONITOR_DEFAULTTONEAREST) == job.target.monitor;
        if (there && IsZoomed(job.window)) return;
        // It maximises on the screen where it lies, and goes back to the size it has now.
        if (!normal) {
            Open(job.window, now, Middle(work, work, now.rcNormalPosition), info);
        } else if (!there) {
            const Frame frame(job.window);
            frame.Move(job.window, Middle(work, work, frame.seen));
        }
        ShowWindow(job.window, SW_MAXIMIZE);
        return;
    }
    const RECT place = PlaceIn(work, job.target.zone);
    const bool sizes = style & WS_THICKFRAME;
    if (!normal) Open(job.window, now, sizes ? place : Middle(place, work, now.rcNormalPosition), info);
    Fit(job.window, place, work, sizes);
}

DWORD WINAPI Work(void* context) {
    const std::unique_ptr<Job> job(static_cast<Job*>(context));
    Move(*job);
    return 0;
}

}  // namespace

bool Movable(HWND window) {
    if (!IsWindow(window) || IsHungAppWindow(window)) return false;
    // It changes nothing, and Windows refuses it as it would refuse a move.
    return SetWindowPos(window, nullptr, 0, 0, 0, 0,
                        kStill | SWP_NOMOVE | SWP_NOSIZE | SWP_NOREDRAW | SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
}

void Put(HWND window, Target target) {
    auto* job = new Job{window, target};
    if (!QueueUserWorkItem(Work, job, WT_EXECUTELONGFUNCTION)) delete job;
}

}  // namespace own::window_place
