// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <algorithm>

#include "autohide_rules.h"
#include "edge.h"

namespace own::reveal {

// A hidden tray at the top or a side uses TrayUI's strip timer. The bottom XAML
// bar waits the system hover time. Reaching the island itself bypasses both.
inline UINT Delay(Edge edge, bool show, int setting, bool island = false) {
    if (setting >= 0) return UINT(setting);
    if (show && island) return 0;
    if (edge != Edge::kBottom) return show ? 50 : autohide_rules::kTrayHideMs;
    UINT hover = 400;
    SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &hover, 0);
    return hover;
}

// The recording strip and the island editor opt out of pointer reveals. The
// pointer can be on a child, or the strip can arrive during a pending hover.
inline bool HeldAt(POINT point) {
    const HWND root = GetAncestor(WindowFromPoint(point), GA_ROOT);
    return root && GetPropW(root, L"PillTaskbar.HoldReveal");
}

inline bool PointerHeld() {
    POINT point{};
    return GetCursorPos(&point) && HeldAt(point);
}

inline RECT ToEdge(RECT area, const RECT& monitor, Edge edge) {
    switch (edge) {
        case Edge::kTop:
            area.top = monitor.top;
            break;
        case Edge::kBottom:
            area.bottom = monitor.bottom;
            break;
        case Edge::kLeft:
            area.left = monitor.left;
            break;
        case Edge::kRight:
            area.right = monitor.right;
            break;
    }
    return area;
}

}  // namespace own::reveal
