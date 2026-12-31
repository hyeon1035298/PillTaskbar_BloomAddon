// SPDX-License-Identifier: GPL-3.0-only
// The glass behind a pill: what lies behind the window, blurred by Windows and brought into the look's range by the
// add-on's own effect (bloom_frost.h), clipped to the pill. Windows' compositor draws all of it, no graphics device is
// made here. Needs Windows 11 (build 22000), the first with a documented way to a window's backdrop.
#pragma once

#include <windows.h>

#include <memory>

#include "bloom_look.h"

namespace own {

class Glass {
public:
    // Null where Windows cannot do it or the user turned transparency off; the pill is then filled with Look::solid.
    static std::unique_ptr<Glass> Behind(HWND window, const bloom::Look& look, int blur);
    ~Glass();
    bool Apply(const bloom::Look& look, int blur, float opacity);
    void Shape(int width, int height, float radius, POINT source);
    void Opacity(float opacity);

private:
    Glass();
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

}  // namespace own
