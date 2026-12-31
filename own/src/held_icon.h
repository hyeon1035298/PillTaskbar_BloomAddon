// SPDX-License-Identifier: GPL-3.0-only
// The icon of a button that is held off the bar. It lies under the pointer, on any screen.
#pragma once

#include <windows.h>

#include "canvas.h"
#include "sheet.h"

namespace own {

class HeldIcon {
public:
    HeldIcon(const bloom::Look& look, int side);
    Canvas& Paper() { return paper_; }  // draw the icon on it once, before it follows
    void Follow(POINT pointer);

private:
    Canvas paper_;
    Sheet sheet_;
};

}  // namespace own
