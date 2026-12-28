// SPDX-License-Identifier: GPL-3.0-only
#include "preview.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "canvas.h"
#include "names.h"
#include "sheet.h"

namespace own::preview {

namespace {

// DIPs
constexpr float kCard = 200, kPicture = 116, kTitle = 30, kButtons = 32, kPad = 8, kGap = 8, kClose = 24;
constexpr UINT_PTR kLeaveTimer = 1;
constexpr UINT kLeaveMs = 300;
constexpr float kTitleSize = 12;

struct Spot {
    Box box;
    HWND window;
    int button;  // of the app's own, kActivate or kClosing
};
constexpr int kActivate = -1, kClosing = -2;

struct State {
    Options options;
    std::vector<Shown> windows;
    std::vector<Spot> spots;
    std::vector<HTHUMBNAIL> pictures;
    std::unique_ptr<Sheet> sheet;
    std::unique_ptr<Canvas> canvas;
    float scale = 1;
    int over = -1;
};
std::unique_ptr<State> g_open;

float S(float dips) {
    return dips * g_open->scale;
}

int SpotAt(POINT at) {
    // The small ones lie on the large ones and come after them.
    for (size_t i = g_open->spots.size(); i-- > 0;) {
        const Box& b = g_open->spots[i].box;
        if (float(at.x) >= b.x && float(at.x) < b.Right() && float(at.y) >= b.y && float(at.y) < b.Bottom())
            return int(i);
    }
    return -1;
}

void Draw() {
    State& o = *g_open;
    const bloom::Look look = LookOf(o.options);
    Canvas& c = *o.canvas;
    c.Clear();
    const Box all{0, 0, float(c.Width()), float(c.Height())};
    const float corner = S(look.corner.card);
    c.Fill(all, corner, o.sheet->HasGlass() ? look.panel : look.solid);
    c.Ring(all, corner, S(1), look.rim[0].colour);
    for (size_t i = 0; i < o.spots.size(); i++) {
        const Spot& s = o.spots[i];
        const bool over = int(i) == o.over;
        const auto shown = std::find_if(o.windows.begin(), o.windows.end(),
                                        [&](const Shown& w) { return w.window.handle == s.window; });
        if (s.button == kActivate) {
            const uint32_t plane = shown->window.active ? look.picked.fill.top : over ? look.plane1 : 0;
            if (plane) c.Fill(s.box, S(8), bloom::Flat(plane));
            c.Text(shown->window.title, {s.box.x + S(8), s.box.y, s.box.w - S(16 + kClose), S(kTitle)}, S(kTitleSize),
                   600, look.text);
        } else if (s.button == kClosing) {
            if (over) c.Fill(s.box, S(6), bloom::Flat(look.dangerFill));
            c.Glyph(L"\xE8BB", s.box, S(9), over ? look.dangerInk : look.dim);
        } else {
            const ThumbButton& b = shown->buttons[size_t(s.button)];
            const bool off = b.flags & THBF_DISABLED;
            if (over && !off) c.Fill(s.box, S(6), bloom::Flat(look.plane2));
            const int side = int(std::lround(S(16)));
            if (b.icon)
                c.Icon(b.icon, side, int(s.box.x + s.box.w / 2) - side / 2, int(s.box.y + s.box.h / 2) - side / 2);
        }
    }
    o.sheet->Paint(c.Dc(), c.Width(), c.Height());
    if (!o.options.picture.empty()) c.Save(o.options.picture + L".preview.bmp");
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (!g_open) return DefWindowProcW(window, message, w, l);
    switch (message) {
        case WM_MOUSEMOVE: {
            KillTimer(window, kLeaveTimer);
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
            TrackMouseEvent(&track);
            if (const int now = SpotAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); now != g_open->over) {
                g_open->over = now;
                Draw();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            Leave();
            return 0;
        case WM_TIMER:
            Close();
            return 0;
        case WM_LBUTTONUP: {
            const int at = SpotAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            if (at < 0) return 0;
            const Spot spot = g_open->spots[size_t(at)];
            if (spot.button >= 0) {
                for (const Shown& s : g_open->windows)
                    if (s.window.handle == spot.window) front::Press(spot.window, s.buttons[size_t(spot.button)].id);
                return 0;  // stays open: play and next are pressed more than once
            }
            Close();
            if (spot.button == kClosing)
                windows_list::CloseIt(spot.window);
            else
                windows_list::Show(spot.window);
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(window, message, w, l);
}

}  // namespace

void Open(const Options& options, HMONITOR monitor, Edge edge, RECT button, std::vector<Shown> windows) {
    Close();
    if (windows.empty()) return;
    g_open = std::make_unique<State>();
    State& o = *g_open;
    o.options = options;
    UINT dpi = 96, unused = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &unused);
    o.scale = float(dpi) / 96;
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    const RECT& m = info.rcMonitor;
    const bool side = edge == Edge::kLeft || edge == Edge::kRight;
    // As many as fit beside each other; a list of titles for more would be the menu's work.
    const size_t most =
        size_t(std::max(1.0f, (float(side ? m.bottom - m.top : m.right - m.left) * 0.9f) / S(kCard + kGap)));
    if (windows.size() > most) windows.resize(most);
    o.windows = std::move(windows);
    const bool buttons =
        std::any_of(o.windows.begin(), o.windows.end(), [](const Shown& s) { return !s.buttons.empty(); });
    const float high = kTitle + kPicture + kPad + (buttons ? kButtons : 0);
    const auto count = float(o.windows.size());
    const int width = int(S(side ? kCard + 2 * kPad : count * kCard + (count - 1) * kGap + 2 * kPad));
    const int height = int(S(side ? count * high + (count - 1) * kGap + 2 * kPad : high + 2 * kPad));

    const bloom::Look look = LookOf(options);
    o.sheet = std::make_unique<Sheet>(kPreviewClass, Proc, nullptr, look, options.glass);
    HWND window = o.sheet->Window();
    for (size_t i = 0; i < o.windows.size(); i++) {
        const Shown& s = o.windows[i];
        const float x = S(side ? kPad : kPad + float(i) * (kCard + kGap)),
                    y = S(side ? kPad + float(i) * (high + kGap) : kPad);
        o.spots.push_back({{x, y, S(kCard), S(high)}, s.window.handle, kActivate});
        o.spots.push_back({{x + S(kCard - kClose - 3), y + S(3), S(kClose), S(kClose)}, s.window.handle, kClosing});
        float at = x + (S(kCard) - float(s.buttons.size()) * S(28)) / 2;
        for (size_t b = 0; b < s.buttons.size(); b++) {
            if (s.buttons[b].flags & THBF_HIDDEN) continue;
            o.spots.push_back({{at, y + S(kTitle + kPicture + 4), S(28), S(26)}, s.window.handle, int(b)});
            at += S(28);
        }
        HTHUMBNAIL picture = nullptr;
        SIZE source{};
        if (FAILED(DwmRegisterThumbnail(window, s.window.handle, &picture))) continue;
        o.pictures.push_back(picture);
        DwmQueryThumbnailSourceSize(picture, &source);
        const float roomW = S(kCard - 2 * kPad), roomH = S(kPicture);
        const float fit =
            source.cx > 0 && source.cy > 0 ? std::min({roomW / float(source.cx), roomH / float(source.cy), 1.0f}) : 1;
        const float w = float(source.cx) * fit, h = float(source.cy) * fit, px = x + S(kPad) + (roomW - w) / 2,
                    py = y + S(kTitle) + (roomH - h) / 2;
        DWM_THUMBNAIL_PROPERTIES p{DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY,
                                   {LONG(px), LONG(py), LONG(px + w), LONG(py + h)},
                                   {},
                                   255,
                                   TRUE,
                                   FALSE};
        DwmUpdateThumbnailProperties(picture, &p);
    }
    const int gap = int(S(kGap));
    int left = (button.left + button.right - width) / 2, top = (button.top + button.bottom - height) / 2;
    if (edge == Edge::kBottom) top = button.top - gap - height;
    if (edge == Edge::kTop) top = button.bottom + gap;
    if (edge == Edge::kLeft) left = button.right + gap;
    if (edge == Edge::kRight) left = button.left - gap - width;
    left = std::clamp(left, int(m.left) + gap, std::max(int(m.left) + gap, int(m.right) - gap - width));
    top = std::clamp(top, int(m.top) + gap, std::max(int(m.top) + gap, int(m.bottom) - gap - height));
    o.canvas = std::make_unique<Canvas>(width, height);
    SetWindowPos(window, HWND_TOPMOST, left, top, width, height, SWP_NOACTIVATE);
    o.sheet->Shape(width, height, S(look.corner.card));
    Draw();
    ShowWindow(window, SW_SHOWNOACTIVATE);
}

void Leave() {
    if (g_open) SetTimer(g_open->sheet->Window(), kLeaveTimer, kLeaveMs, nullptr);
}

void Close() {
    if (!g_open) return;
    // Taken out first: destroying the window sends it messages.
    std::unique_ptr<State> closing = std::move(g_open);
    for (HTHUMBNAIL t : closing->pictures) DwmUnregisterThumbnail(t);
}

HWND Window() {
    return g_open ? g_open->sheet->Window() : nullptr;
}

}  // namespace own::preview
