// SPDX-License-Identifier: GPL-3.0-only
#include "sheet.h"

namespace own {

Sheet::Sheet(const wchar_t* windowClass, WNDPROC proc, void* self, const bloom::Look& look, bool glass) {
    WNDCLASSW c{};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = windowClass;
    RegisterClassW(&c);  // fails for all but the first
    window_ =
        CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, windowClass,
                        L"Taskbar", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1, 1, nullptr, nullptr, c.hInstance, self);
    face_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOPARENTNOTIFY, L"Static", L"",
                            WS_CHILD | WS_VISIBLE | WS_DISABLED, 0, 0, 1, 1, window_, nullptr, c.hInstance, nullptr);
    if (glass) glass_ = Glass::Behind(window_, look);
}

Sheet::~Sheet() {
    glass_.reset();
    DestroyWindow(window_);
}

void Sheet::Shape(int width, int height, float radius) {
    if (glass_) glass_->Shape(width, height, radius);
    // Clicks beside the round ends go to what is behind; a pixel wider than the drawn edge, which stays soft.
    const int round = int(2 * radius);
    SetWindowRgn(window_, CreateRoundRectRgn(-1, -1, width + 2, height + 2, round, round), TRUE);
}

void Sheet::Paint(HDC picture, int width, int height) {
    SetWindowPos(face_, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    POINT from{0, 0};
    SIZE size{width, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(face_, nullptr, nullptr, &size, picture, &from, 0, &blend, ULW_ALPHA);
}

}  // namespace own
