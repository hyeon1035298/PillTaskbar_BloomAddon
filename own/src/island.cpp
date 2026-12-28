// SPDX-License-Identifier: GPL-3.0-only
#include "island.h"

#include <algorithm>
#include <cmath>

#include "names.h"
#include "pill.h"

namespace own {

namespace {

// Times the island's height.
constexpr float kPadding = 0.4f, kText = 0.43f;
// DIPs
constexpr float kFlare = 8, kGap = 10, kUsageLead = 8, kMeterGap = 4, kLeast = 64;
constexpr int kClockWeight = 400, kFigureWeight = 400, kLetterWeight = 600;
constexpr float kOldShown = 0.45f;  // of a number that is too old
constexpr uint32_t kBlack = 0xFF000000, kWhite = 0xFFFFFFFF, kInk = 0xFF11181C;

// The fillets from the edge into the body, in a square of 8.
constexpr float kSquare = 8;
constexpr std::string_view kBottomLeft = "M0,8C4.42,8 8,4.42 8,0L8,8Z", kBottomRight = "M8,8C3.58,8 0,4.42 0,0L0,8Z",
                           kTopLeft = "M0,0C4.42,0 8,3.58 8,8L8,0Z", kTopRight = "M8,0C3.58,0 0,3.58 0,8L0,0Z";

}  // namespace

Island::Island(HWND pill, Edge edge, const Options& options) : pill_(pill), edge_(edge), options_(options) {
    static const ATOM registered = [] {
        WNDCLASSW c{};
        c.lpfnWndProc = Proc;
        c.hInstance = GetModuleHandleW(nullptr);
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.lpszClassName = kIslandClass;
        return RegisterClassW(&c);
    }();
    (void)registered;
    window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kIslandClass, L"",
                              WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), this);
}

Island::~Island() {
    SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
    DestroyWindow(window_);
}

void Island::Draw(const Shown& shown, const RECT& monitor, UINT dpi) {
    const auto scale = [&](float dips) { return std::round(dips * float(dpi) / 96); };
    const float high = scale(float(options_.islandHeight)), flare = std::min(scale(kFlare), high / 2);
    const float size = high * kText * float(options_.islandText) / 100, gap = scale(kGap), meterGap = scale(kMeterGap);
    const std::wstring clock = options_.islandClock ? shown.clock : std::wstring();
    const float clockWide = clock.empty() ? 0 : TextWidth(clock, size, kClockWeight);
    struct Part {
        const usage::Meter& meter;
        const App* mark;
        float logo, figure;
    };
    std::vector<Part> parts;
    float all = clockWide;
    if (options_.islandUsage)
        for (const usage::Meter& m : shown.meters) {
            const auto found = shown.marks.find(m.icon);
            const App* mark = found != shown.marks.end() && found->second.size ? &found->second : nullptr;
            const Part part{m, mark, mark ? float(mark->size) : std::round(size),
                            TextWidth(m.figure, size, kFigureWeight)};
            all += (all > 0 ? gap : 0) + (parts.empty() && all > 0 ? scale(kUsageLead) : 0) + part.logo + meterGap +
                   part.figure;
            parts.push_back(part);
        }
    if (all <= 0) {
        canvas_.reset();
        ShowWindow(window_, SW_HIDE);
        return;
    }
    const float body = std::ceil(std::max({all + 2 * std::round(high * kPadding), high, scale(kLeast)}));
    const int width = int(body + 2 * flare), height = int(high);
    if (!canvas_ || canvas_->Width() != width || canvas_->Height() != height)
        canvas_ = std::make_unique<Canvas>(width, height);
    Canvas& c = *canvas_;
    c.Clear();
    const bool top = edge_ == Edge::kTop;
    const uint32_t fill = options_.islandWhite ? kWhite : kBlack, ink = options_.islandWhite ? kInk : kWhite;
    const float radius = high / 2;
    // The round corners at the edge lie beyond it.
    c.Fill({flare, top ? -high : 0, body, 2 * high}, radius, bloom::Flat(fill));
    const float filletY = top ? 0 : high - flare;
    c.Path(top ? kTopLeft : kBottomLeft, kSquare, {0, filletY, flare, flare}, fill);
    c.Path(top ? kTopRight : kBottomRight, kSquare, {flare + body, filletY, flare, flare}, fill);

    const bloom::Look look = bloom::LookFor(options_.style, !options_.islandWhite);
    float x = std::round(flare + (body - all) / 2);
    // A little room beside each text: the width that is measured ends at the last figure's edge.
    const auto write = [&](const std::wstring& text, float wide, int weight, uint32_t colour) {
        c.Text(text, {x - 2, 0, wide + 4, high}, size, weight, colour);
    };
    if (clockWide) {
        write(clock, clockWide, kClockWeight, ink);
        x += clockWide + gap;
    }
    if (clockWide && !parts.empty()) x += scale(kUsageLead);
    for (const Part& p : parts) {
        const usage::Meter& m = p.meter;
        const uint32_t level =
            m.number && (m.danger || m.warn) ? bloom::Readable((m.danger ? look.danger : look.warn).word, look) : ink;
        const uint32_t colour = m.old ? bloom::Faded(level, kOldShown) : level;
        const int y = int(std::round((high - p.logo) / 2));
        if (!p.mark)
            write(m.letter, p.logo, kLetterWeight, colour);
        else if (options_.usageBrand)
            c.Picture(p.mark->pixels, p.mark->size, int(x), y, m.old ? kOldShown : 1);
        else
            c.Shade(p.mark->pixels, p.mark->size, int(x), y, colour);
        x += p.logo + meterGap;
        write(m.figure, p.figure, kFigureWeight, colour);
        x += p.figure + gap;
    }
    GdiFlush();
    if (!options_.picture.empty()) c.Save(options_.picture + L".island.bmp");
    at_ = {(monitor.left + monitor.right - width) / 2, top ? monitor.top : monitor.bottom - height};
    Paint();
    if (seen_) ShowWindow(window_, SW_SHOWNOACTIVATE);
}

BYTE Island::Opacity() const {
    const int through = over_ ? std::max(options_.islandSee, options_.islandHoverSee) : options_.islandSee;
    // At nothing at all Windows would give a press to what is behind.
    return BYTE(std::max(1, 255 * (100 - through) / 100));
}

void Island::Paint() {
    if (!canvas_) return;
    POINT from{0, 0};
    SIZE size{canvas_->Width(), canvas_->Height()};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, Opacity(), AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, &at_, &size, canvas_->Dc(), &from, 0, &blend, ULW_ALPHA);
}

void Island::Seen(bool seen) {
    seen_ = seen;
    if (!canvas_) return;
    if (!seen && over_) {
        over_ = false;
        Paint();
    }
    ShowWindow(window_, seen ? SW_SHOWNOACTIVATE : SW_HIDE);
}

LRESULT CALLBACK Island::Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<Island*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, w, l);
    switch (message) {
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            if (const bool over = message == WM_MOUSEMOVE; over != self->over_) {
                self->over_ = over;
                self->Paint();
                if (over) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                    TrackMouseEvent(&track);
                }
                PostMessageW(self->pill_, kMsgIsland, over ? kIslandOver : kIslandLeft, 0);
            }
            return 0;
        case WM_LBUTTONUP:
            PostMessageW(self->pill_, kMsgIsland, kIslandPressed, 0);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(window, message, w, l);
}

}  // namespace own
