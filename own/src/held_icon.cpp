// SPDX-License-Identifier: GPL-3.0-only
#include "held_icon.h"

namespace own {

namespace {
constexpr BYTE kOpacity = 217;  // .85, as an app that is dragged out of a folder

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, w, l);
}
}  // namespace

HeldIcon::HeldIcon(const bloom::Look& look, int side)
    : paper_(side, side), sheet_(L"PillTaskbar.Own.HeldIcon", Proc, nullptr, look, false) {
    paper_.Clear();
}

void HeldIcon::Follow(POINT pointer) {
    const LONG side = paper_.Width(), left = pointer.x - side / 2, top = pointer.y - side / 2;
    const RECT at{left, top, left + side, top + side};
    if (sheet_.Paint(paper_.Dc(), at, at, 0, kOpacity)) sheet_.Seen(true);
}

}  // namespace own
