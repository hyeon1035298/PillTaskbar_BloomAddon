// SPDX-License-Identifier: GPL-3.0-only
#include "sheet.h"

namespace own {

namespace {

constexpr DWORD kFloat = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;

LRESULT CALLBACK Backdrop(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, w, l);
}

}  // namespace

HWND MakeBackdrop() {
    WNDCLASSW c{};
    c.lpfnWndProc = Backdrop;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"PillTaskbar.Own.Backdrop";
    RegisterClassW(&c);
    // HTTRANSPARENT alone cannot forward a press to another UI thread during a preview fade.
    // The backing is a separate window; never set these attributes on the UpdateLayeredWindow surface.
    HWND made = CreateWindowExW(kFloat | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_LAYERED, c.lpszClassName,
                                L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, c.hInstance, nullptr);
    if (made && !SetLayeredWindowAttributes(made, 0, 255, LWA_ALPHA)) {
        DestroyWindow(made);
        return nullptr;
    }
    return made;
}

Sheet::Sheet(const wchar_t* windowClass, WNDPROC proc, void* self, const bloom::Look& look, bool glass, int blur) {
    WNDCLASSW c{};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = windowClass;
    RegisterClassW(&c);
    // Do not depend on a layered child being composited in front of a no-redirection parent.
    window_ = CreateWindowExW(kFloat | WS_EX_LAYERED, windowClass, L"Taskbar", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                              c.hInstance, self);
    SetGlass(look, glass, blur);
}

void Sheet::SetGlass(const bloom::Look& look, bool glass, int blur) {
    // Rebuilding a backdrop brush is only necessary when its inputs change.
    if (glass && glass_ && frost_ == look.frost && haze_ == look.haze && blur_ == blur) return;
    frost_ = look.frost;
    haze_ = look.haze;
    blur_ = blur;
    if (glass_) {
        if (glass && glass_->Apply(look, blur, opacity_ / 255.f)) return;
        glass_.reset();
    } else if (glass && window_ && (under_ = MakeBackdrop())) {
        glass_ = Glass::Behind(under_, look, blur);
        if (glass_) {
            // The next paint must clip and position this backing even if the pill did not move.
            size_ = {};
            glass_->Opacity(opacity_ / 255.f);
            return;
        }
    }
    if (under_) DestroyWindow(under_);
    under_ = nullptr;
}

Sheet::~Sheet() {
    glass_.reset();
    if (under_) DestroyWindow(under_);
    if (window_) DestroyWindow(window_);
}

void Sheet::Follow() {
    if (!under_) return;
    if (!ready_ || !IsWindowVisible(window_)) {
        if (IsWindowVisible(under_)) ShowWindow(under_, SW_HIDE);
        return;
    }
    // The backing never activates and never covers the input surface.
    SetWindowPos(under_, window_, frame_.left, frame_.top, frame_.right - frame_.left, frame_.bottom - frame_.top,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
}

bool Sheet::Paint(HDC picture, const RECT& paper, const RECT& monitor, float radius, BYTE opacity) {
    RECT frame{};
    if (!picture || !IntersectRect(&frame, &paper, &monitor)) {
        ready_ = false;
        Seen(false);
        return false;
    }
    POINT at{frame.left, frame.top}, from{frame.left - paper.left, frame.top - paper.top};
    SIZE size{frame.right - frame.left, frame.bottom - frame.top};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    // Submit position and pixels together: a separate move could expose the preceding, larger frame.
    if (!UpdateLayeredWindow(window_, nullptr, &at, &size, picture, &from, 0, &blend, ULW_ALPHA)) {
        // Keep a valid preceding frame after a transient failure, but never on another monitor.
        RECT safe{};
        if (!ready_ || !IntersectRect(&safe, &frame_, &monitor) || !EqualRect(&safe, &frame_)) {
            ready_ = false;
            Seen(false);
        }
        return false;
    }
    const SIZE full{paper.right - paper.left, paper.bottom - paper.top};
    const bool shape = !ready_ || full.cx != size_.cx || full.cy != size_.cy || radius_ != radius ||
                       source_.x != from.x || source_.y != from.y;
    const bool moved = !ready_ || !EqualRect(&frame, &frame_);
    ready_ = true;
    frame_ = frame;
    source_ = from;
    size_ = full;
    radius_ = radius;
    if (glass_ && opacity_ != opacity) glass_->Opacity(opacity / 255.f);
    opacity_ = opacity;
    if (glass_ && shape) {
        glass_->Shape(full.cx, full.cy, radius, from);
        // HTTRANSPARENT alone does not pass a corner click to a window owned by another thread.
        const int round = int(2 * radius);
        if (HRGN rim = CreateRoundRectRgn(-from.x - 1, -from.y - 1, full.cx - from.x + 2, full.cy - from.y + 2, round,
                                          round)) {
            if (!SetWindowRgn(under_, rim, TRUE)) DeleteObject(rim);
        }
    }
    if (under_ && (moved || (IsWindowVisible(window_) &&
                             (!IsWindowVisible(under_) || GetWindow(window_, GW_HWNDNEXT) != under_))))
        Follow();
    return true;
}

void Sheet::Seen(bool show, bool raise) {
    show = show && ready_;
    if (show == bool(IsWindowVisible(window_))) return;
    if (!show) {
        if (under_) ShowWindow(under_, SW_HIDE);
        ShowWindow(window_, SW_HIDE);
        return;
    }
    SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | (raise ? 0 : SWP_NOZORDER));
    Follow();
}

}  // namespace own
