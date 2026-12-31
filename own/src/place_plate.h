// SPDX-License-Identifier: GPL-3.0-only
// The pale plate over the place where a window would go. The compositor draws it and moves it from one place to the
// next, so that even one of a whole screen needs no bitmap.
#pragma once

#include <windows.h>

#include <memory>

namespace own {

class PlacePlate {
public:
    PlacePlate();
    ~PlacePlate();
    PlacePlate(const PlacePlate&) = delete;

    // `place` is on the screen, in that monitor.
    void Show(HMONITOR monitor, const RECT& place);

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;  // null where Windows cannot draw it: the window goes there all the same
};

}  // namespace own
