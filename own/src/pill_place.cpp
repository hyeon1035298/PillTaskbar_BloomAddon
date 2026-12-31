// SPDX-License-Identifier: GPL-3.0-only
// A running app that is held over a screen: a button of this pill, or an app that the page of its open folder carries.
#include "pill_detail.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace own {

using namespace pill_detail;

namespace {

// The window that was in front last, of the app that has `member` or of the whole button.
const AppWindow* LastUsed(const Button& button, const AppWindow* member = nullptr) {
    const AppWindow* last = nullptr;
    LONGLONG most = 0, rank = 0;
    for (const auto& window : button.windows) {
        if (member && (!pins::Same(window.app, member->app) || !pins::Same(window.path, member->path))) continue;
        if (!windows_list::Current(window, &rank) || (last && rank <= most)) continue;
        last = &window;
        most = rank;
    }
    return last;
}

}  // namespace

bool Pill::OverBar(POINT screen) const {
    constexpr float kBeside = 24;  // DIPs round the pill that still count as the bar
    RECT box = place_;
    InflateRect(&box, int(Scale(kBeside)), int(Scale(kBeside)));
    return there_ && out_ && PtInRect(&box, screen);
}

const AppWindow* Pill::HeldOver(POINT screen, const Button& button, const AppWindow* member) const {
    const bool bar = shown_.overBar ? shown_.overBar(screen) : OverBar(screen);
    return bar || !options_.placeWindows ? nullptr : LastUsed(button, member);
}

// Shows where the window would go that is let go here. Without a window nothing is shown any more.
bool Pill::Aim(const AppWindow* window, POINT screen) {
    MONITORINFO info{sizeof(info)};
    const HMONITOR monitor = window ? MonitorFromPoint(screen, MONITOR_DEFAULTTONEAREST) : nullptr;
    const bool known = window && aim_ && aim_->window.handle == window->handle;
    if (!monitor || !GetMonitorInfoW(monitor, &info) || (!known && !window_place::Movable(window->handle))) {
        aim_.reset();
        plate_.reset();
        return false;
    }
    const window_place::Target target{monitor, window_place::ZoneAt(screen, info.rcMonitor)};
    const bool shown = known && aim_->target == target;
    aim_ = {*window, target};
    if (shown) return true;
    if (!plate_) plate_ = std::make_unique<PlacePlate>();
    plate_->Show(monitor, window_place::PlaceIn(info.rcWork, target.zone));
    return true;
}

// The pressed button's icon leaves the bar with the pointer. True when that changes the bar's own look.
bool Pill::HoldApp(const Button& source, POINT screen) {
    const bool held = heldIcon_ != nullptr;
    if (source.app.folder || !Aim(HeldOver(screen, source), screen)) {
        heldIcon_.reset();
        return held;
    }
    if (!held) {
        const int side = int(std::lround(Scale(float(AppSide(options_)))));
        heldIcon_ = std::make_unique<HeldIcon>(look_, side);
        DrawIcon(heldIcon_->Paper(), items_[press_.from], side, 0, 0);
    }
    heldIcon_->Follow(screen);
    return !held;
}

bool Pill::PlaceAimed() {
    const auto aimed = std::exchange(aim_, {});
    plate_.reset();
    heldIcon_.reset();
    if (!aimed) return false;
    if (windows_list::Current(aimed->window)) {
        // First, as the next move of the mouse can give another program the right to choose the window in front.
        windows_list::Front(aimed->window);
        window_place::Put(aimed->window.handle, aimed->target);
    }
    return true;
}

// A pill that is never active can lose the moves and the release outside its visible area, and does not own Escape.
void Pill::CheckDrag() {
    if (press_.from < 0) return;
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) return CancelApp();
    POINT at{};
    // Not while the screen is locked or asks for more rights. The button reads as let go then.
    const bool seen = GetCursorPos(&at);
    if (seen && press_.physical && press_.dragging && !PtInRect(&place_, at) && ScreenToClient(Window(), &at))
        TrackApp(at);
    if (press_.from < 0) return;
    if (press_.physical && !(GetAsyncKeyState(press_.physical) & 0x8000)) {
        // Over the bar the message of the release is still to come, and finishes the move.
        if (!aim_ && !std::exchange(press_.released, true)) return;
        if (seen) PlaceAimed();
        return CancelApp();
    }
    if (press_.dragging && press_.preview.Advance(GetTickCount64(), options_.mergeDelay)) Draw();
}

}  // namespace own
