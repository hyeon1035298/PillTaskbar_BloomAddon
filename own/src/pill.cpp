// SPDX-License-Identifier: GPL-3.0-only
#include "pill.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "access.h"
#include "bloom_motion.h"
#include "guard.h"
#include "launcher.h"
#include "names.h"
#include "pages.h"
#include "preview.h"
#include "windows_bar.h"

namespace own {

namespace {

// DIPs, those of the add-on's pill.
constexpr float kMargin = 2, kPadding = 11, kStart = 47, kTrayCell = 32, kTrayIcon = 16, kClockRoom = 20, kBadge = 16,
                kProgress = 3, kProgressInset = 7, kStack = 3, kFlower = 30, kFlowerSquare = 72;
constexpr float kMark = 14, kFigure = 12.5f, kFigureAlone = 14, kRuler = 52, kRulerUpright = 30, kLine = 40,
                kMeterGap = 4, kLevelGap = 3, kMetersApart = 14, kRulerHigh = 8, kRulerLow = 5, kLineHigh = 3,
                kCapsule = 28, kCapsulePad = 9;
constexpr float kOldShown = 0.45f;  // of a number that is too old
constexpr UINT_PTR kLeaveTimer = 1, kHoverTimer = 2, kShowTimer = 3, kMissedTimer = 4;
constexpr UINT kLeaveMs = 400, kHoverMs = 400;
constexpr UINT kMissedMs = 1200;  // the pointer that brought the pill out has reached it by then, or went elsewhere
constexpr DWORD kFrameMs = 10;    // where Windows does not tell its frames
constexpr int kStrip = 2;         // pixels at the edge
constexpr float kClockSize = 13, kClockTwo = 12;
constexpr int kClockWeight = 600, kFigureWeight = 600;
constexpr float kPanelCorner = 28;  // Corners::panel for which the corner setting is the pill's corner as it is
constexpr double kTold = 1.25;      // the least contrast between the flower and its middle

// Bloom's mark, in a square of 72.
constexpr std::string_view kPetals =
    "M36,36.56C40.22,34.87 45.56,26.39 45.56,19.77"
    "C45.56,14.26 42.7,10.4 40.22,10.68L36,14.11L31.78,10.68"
    "C29.3,10.4 26.44,14.26 26.44,19.77C26.44,26.39 31.78,34.87 36,36.56Z"
    "M37.34,37.53C40.25,41.02 49.97,43.48 56.26,41.44"
    "C61.5,39.73 64.28,35.82 63.26,33.55L58.69,30.59L60.65,25.52"
    "C60.14,23.08 55.59,21.55 50.35,23.25C44.06,25.29 37.64,33 37.34,37.53Z"
    "M36.83,39.1C34.41,42.95 35.07,52.95 38.96,58.31"
    "C42.2,62.76 46.78,64.2 48.63,62.52L50.02,57.26L55.45,57.56"
    "C57.62,56.33 57.67,51.52 54.43,47.07C50.54,41.71 41.23,37.99 36.83,39.1Z"
    "M35.17,39.1C30.77,37.99 21.46,41.71 17.57,47.07"
    "C14.33,51.52 14.38,56.33 16.55,57.56L21.98,57.26L23.37,62.52"
    "C25.22,64.2 29.8,62.76 33.04,58.31C36.93,52.95 37.59,42.95 35.17,39.1Z"
    "M34.66,37.53C34.36,33 27.94,25.29 21.65,23.25"
    "C16.41,21.55 11.86,23.08 11.35,25.52L13.31,30.59L8.74,33.55"
    "C7.72,35.82 10.5,39.73 15.74,41.44C22.03,43.48 31.75,41.02 34.66,37.53Z";
constexpr float kMiddleX = 36, kMiddleY = 37.97f, kMiddle = 4.22f;  // the flower's middle and its radius

// Windows' four squares, in a square of 24.
constexpr std::string_view kWindowsMark =
    "M3,3L11.4,3L11.4,11.4L3,11.4ZM12.6,3L21,3L21,11.4L12.6,11.4ZM3,12.6L11.4,12.6L11.4,21L3,21ZM12.6,12.6L21,12.6L21,"
    "21L12.6,21Z";
constexpr float kWindowsSquare = 24, kWindowsMarkSize = 26;

// Asks a pill for its next step at every frame Windows composes, and ends with the slide: a pill at rest has no thread
// and no timer.
DWORD WINAPI Frames(void* window) {
    constexpr UINT kAnswerMs = 200;
    for (DWORD_PTR on = TRUE; on;) {
        if (FAILED(DwmFlush())) Sleep(kFrameMs);
        if (!SendMessageTimeoutW(HWND(window), kMsgFrame, 0, 0, SMTO_ABORTIFHUNG, kAnswerMs, &on)) break;
    }
    return 0;
}

std::wstring NameOf(const Button& b) {
    std::wstring name = b.app.name;
    if (name.empty()) name = b.windows.empty() ? b.app.id : b.windows.front().title;
    if (b.windows.size() > 1) name += L", " + std::to_wstring(b.windows.size()) + L" windows";
    for (size_t i = 0; i < b.windows.size(); i++) {
        if (b.windows[i].flashing) name += L", needs attention";
        const Badge& badge = b.badges[i];
        if (badge.overlay && !badge.overlayText.empty()) name += L", " + badge.overlayText;
        if (badge.progressState & (TBPF_NORMAL | TBPF_ERROR | TBPF_PAUSED))
            name += L", " + std::to_wstring(badge.progress) + L" %";
        if (badge.progressState & TBPF_ERROR) name += L", stopped by an error";
    }
    return name;
}

UINT AppBarEdge(Edge edge) {
    switch (edge) {
        case Edge::kTop:
            return ABE_TOP;
        case Edge::kLeft:
            return ABE_LEFT;
        case Edge::kRight:
            return ABE_RIGHT;
        default:
            return ABE_BOTTOM;
    }
}

RECT StripAt(const RECT& monitor, Edge edge, int thick) {
    RECT r = monitor;
    switch (edge) {
        case Edge::kTop:
            r.bottom = r.top + thick;
            break;
        case Edge::kLeft:
            r.right = r.left + thick;
            break;
        case Edge::kRight:
            r.left = r.right - thick;
            break;
        default:
            r.top = r.bottom - thick;
            break;
    }
    return r;
}

RECT Whole(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    return info.rcMonitor;
}

uint32_t Dimmed(uint32_t colour, bool old) {
    return old ? bloom::Faded(colour, kOldShown) : colour;
}

}  // namespace

Pill::Pill(int number, HMONITOR monitor, Edge edge, const Options& options)
    : number_(number),
      monitor_(monitor),
      edge_(edge),
      options_(options),
      look_(LookOf(options)),
      tones_(bloom::TonesFor(look_, options.accent)) {
    sheet_ = std::make_unique<Sheet>(kPillClass, Proc, this, look_, options_.glass);
    if (options_.hides) {
        out_ = false;
        hidden_ = 1;
        if (options_.island && !Side()) island_ = std::make_unique<Island>(Window(), edge_, options_);
    }
    Follow();
}

Pill::~Pill() {
    access::Gone(Window());
    room_.reset();
    Drop();
    island_.reset();
    // Its messages have to find a pill that is still whole.
    SetWindowLongPtrW(Window(), GWLP_USERDATA, 0);
}

float Pill::Radius() const {
    const float half = float(std::min(place_.right - place_.left, place_.bottom - place_.top)) / 2;
    return std::min(Scale(float(options_.corner)) * look_.corner.panel / kPanelCorner, half);
}

void Pill::Follow() {
    UINT x = 96, y = 96;
    GetDpiForMonitor(monitor_, MDT_EFFECTIVE_DPI, &x, &y);
    dpi_ = x;
    Strips();
    // Windows' own hidden taskbar keeps nothing free, and it may be at another edge.
    if (room_) room_->Take(AppBarEdge(edge_), Whole(monitor_), int(std::lround(Scale(float(options_.height)))));
    Layout();
    Place();
    Draw();
}

// Nothing is drawn on them, yet they get the pointer. One lies over the line where Windows' own hidden taskbar waits
// for it, so that one stays in while this program runs and comes out when it is gone.
void Pill::Strips() {
    const RECT monitor = Whole(monitor_);
    std::vector<Edge> edges;
    if (options_.hides) edges.push_back(edge_);
    const Edge windows = windows_bar::EdgeOn(monitor_);
    if (std::find(edges.begin(), edges.end(), windows) == edges.end()) edges.push_back(windows);
    if (strips_.size() != edges.size()) {
        Drop();
        static const ATOM registered = [] {
            WNDCLASSW c{};
            c.lpfnWndProc = StripProc;
            c.hInstance = GetModuleHandleW(nullptr);
            c.lpszClassName = kEdgeClass;
            return RegisterClassW(&c);
        }();
        (void)registered;
        for (size_t i = 0; i < edges.size(); i++)
            strips_.push_back(CreateWindowExW(
                WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kEdgeClass, L"",
                WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), this));
    }
    for (size_t i = 0; i < edges.size(); i++) {
        const RECT r = StripAt(monitor, edges[i], kStrip);
        SetWindowPos(strips_[i], HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE | (there_ ? SWP_SHOWWINDOW : 0));
    }
}

void Pill::KeepRoom() {
    if (options_.hides || room_) return;
    room_ = std::make_unique<Room>(Window());
    Follow();
}

void Pill::ExplorerIsNew() {
    if (room_) room_->Again();
    Follow();
}

void Pill::Tell() {
    if (picture_) guard::Tell(number_, turn_);
}

void Pill::Show(const Shown& shown) {
    shown_ = shown;
    Layout();
    Place();
    Draw();
    if (island_) {
        island_->Draw(shown_, Whole(monitor_), dpi_);
        island_->Seen(there_ && hidden_ == 1);
    }
    // The window is shown with its picture on it, never before.
    if (there_ && hidden_ < 1 && !IsWindowVisible(Window())) Seen(true);
    if (options_.hides && !options_.staysOnFlash)
        for (const Button& b : shown_.buttons)
            for (const AppWindow& w : b.windows)
                if (w.flashing) Reveal(true);
    access::Changed(Window());
}

void Pill::Seen(bool shown) {
    ShowWindow(Window(), shown ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (picture_) picture_->Head().shown = shown;
}

void Pill::Stand(bool there) {
    if (there == there_) return;
    there_ = there;
    Seen(there && hidden_ < 1);
    if (island_) island_->Seen(there && hidden_ == 1);
    if (!there) preview::Close();
    for (HWND strip : strips_) ShowWindow(strip, there ? SW_SHOWNOACTIVATE : SW_HIDE);
}

void Pill::Reveal(bool out) {
    if (!options_.hides) return;
    KillTimer(Window(), kLeaveTimer);
    if (out == out_) return;
    out_ = out;
    from_ = hidden_;
    began_ = GetTickCount64();
    if (!options_.slides) return (void)Slide();
    if (sliding_) return;
    sliding_ = true;
    if (HANDLE frames = CreateThread(nullptr, 0, Frames, Window(), 0, nullptr)) CloseHandle(frames);
}

bool Pill::Slide() {
    using namespace bloom;
    float left = 0;
    if (const double ms = double(GetTickCount64() - began_); options_.slides && Moves()) {
        if (options_.slideMs)
            left = float(std::pow(std::max(0.0, 1 - ms / options_.slideMs), 3));
        else
            left = float(motion::Left(motion::kPlace * ms / 1000));
    }
    const float goal = out_ ? 0.0f : 1.0f;
    hidden_ = goal + (from_ - goal) * left;
    sliding_ = left != 0;
    Place();
    if (there_) Seen(hidden_ < 1);
    if (island_) island_->Seen(there_ && hidden_ == 1);
    if (hidden_ == 1) preview::Close();
    return sliding_;
}

POINT Pill::Away() const {
    const LONG width = place_.right - place_.left, height = place_.bottom - place_.top, margin = LONG(Scale(kMargin));
    const LONG gone = LONG(std::lround(hidden_ * float((Side() ? width : height) + margin)));
    switch (edge_) {
        case Edge::kTop:
            return {0, -gone};
        case Edge::kLeft:
            return {-gone, 0};
        case Edge::kRight:
            return {gone, 0};
        default:
            return {0, gone};
    }
}

LRESULT CALLBACK Pill::StripProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    if (message == WM_MOUSEMOVE) {
        auto* self = reinterpret_cast<Pill*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        RECT r;
        GetClientRect(window, &r);
        const int length = std::max(r.right, r.bottom), at = r.right > r.bottom ? GET_X_LPARAM(l) : GET_Y_LPARAM(l);
        const bool zone = std::abs(at * 2 - length) * 100 <= length * self->options_.revealZone;
        if (window == self->strips_.front() && zone && !(self->island_ && self->options_.islandClick))
            self->PointerAtEdge();
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
    }
    if (message == WM_MOUSELEAVE)
        KillTimer(reinterpret_cast<Pill*>(GetWindowLongPtrW(window, GWLP_USERDATA))->Window(), kShowTimer);
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, w, l);
}

void Pill::PointerAtEdge() {
    if (!options_.hides || out_) return;
    if (options_.showDelay > 0)
        SetTimer(Window(), kShowTimer, UINT(options_.showDelay), nullptr);
    else
        ComeOut();
}

void Pill::ComeOut() {
    Reveal(true);
    SetTimer(Window(), kMissedTimer, kMissedMs, nullptr);
}

float Pill::MeterLength(const usage::Meter& m) const {
    using bloom::UsageShape;
    if (Side()) return options_.usageShape == UsageShape::kNumber ? 34 : 40;
    const float figure =
        TextWidth(m.figure, Scale(options_.usageShape == UsageShape::kNumber ? kFigureAlone : kFigure), kFigureWeight) *
        96 / dpi_;
    const float words = kMark + kMeterGap + figure;
    switch (options_.usageShape) {
        case UsageShape::kNumber:
            return words;
        case UsageShape::kEdge:
            return words + 2 * kCapsulePad;
        default:
            return options_.style == bloom::Style::kGlass ? kMark + kMeterGap + kLine : std::max(kRuler, words);
    }
}

// Along the bar first, as if it were at the bottom; a side bar is the same with x and y exchanged.
void Pill::Layout() {
    items_.clear();
    const float high = Scale(float(options_.height) - 2 * kMargin);
    const float cell = Scale(float(options_.icon + options_.spacing));
    float at = Scale(kPadding);
    auto add = [&](Part part, int index, float length, std::wstring name) {
        Box box = Side() ? Box{0, at, high, length} : Box{at, 0, length, high};
        items_.push_back({part, index, box, std::move(name)});
        at += length;
    };
    if (options_.start != StartButton::kHidden)
        add(Part::kStart, 0, Scale(kStart), options_.start == StartButton::kBloom ? L"Bloom" : L"Start");
    for (size_t i = 0; i < shown_.buttons.size(); i++) add(Part::kApp, int(i), cell, NameOf(shown_.buttons[i]));
    if (!shown_.meters.empty()) {
        at += Scale(float(options_.usageBefore));
        for (size_t i = 0; i < shown_.meters.size(); i++) {
            const usage::Meter& m = shown_.meters[i];
            if (i) at += Scale(kMetersApart);
            add(Part::kUsage, int(i), Scale(MeterLength(m)),
                m.title + L", " + m.figure + (m.number ? L" %" : L"") + (m.old ? L", old" : L""));
        }
        at += Scale(float(options_.usageAfter));
    }
    for (size_t i = 0; i < shown_.tray.size(); i++)
        if (!shown_.tray[i].hidden) add(Part::kTray, int(i), Scale(kTrayCell), shown_.tray[i].tip);
    for (size_t i = 0; i < shown_.signs.size(); i++) add(Part::kSign, int(i), Scale(kTrayCell), shown_.signs[i].name);
    if (!shown_.clock.empty()) {
        const float two = shown_.day.empty() ? 0 : TextWidth(shown_.day, Scale(kClockTwo), kClockWeight);
        add(Part::kClock, 0,
            Side() ? Scale(kTrayCell + (shown_.day.empty() ? 0 : 14))
                   : std::max(TextWidth(shown_.clock, Scale(kClockSize), kClockWeight), two) + Scale(kClockRoom),
            shown_.clock + L", " + shown_.date);
    }
    at += Scale(kPadding);
    const int length = int(std::lround(at)), thick = int(std::lround(high));
    const RECT m = Whole(monitor_);
    const int margin = int(std::lround(Scale(kMargin)));
    const int from = Side() ? m.top : m.left, to = Side() ? m.bottom : m.right;
    const int first = options_.align == Align::kStart ? from + margin
                      : options_.align == Align::kEnd ? to - margin - length
                                                      : (from + to - length) / 2;
    switch (edge_) {
        case Edge::kBottom:
            place_ = {first, m.bottom - margin - thick, first + length, m.bottom - margin};
            break;
        case Edge::kTop:
            place_ = {first, m.top + margin, first + length, m.top + margin + thick};
            break;
        case Edge::kLeft:
            place_ = {m.left + margin, first, m.left + margin + thick, first + length};
            break;
        case Edge::kRight:
            place_ = {m.right - margin - thick, first, m.right - margin, first + length};
            break;
    }
    for (const Item& item : items_)
        if (item.part == Part::kTray)
            front::SetPlace(shown_.tray[item.index].owner, shown_.tray[item.index].id, OnScreen(item));
}

RECT Pill::OnScreen(const Item& item) const {
    const Box& b = item.box;
    return {place_.left + LONG(b.x), place_.top + LONG(b.y), place_.left + LONG(b.Right()),
            place_.top + LONG(b.Bottom())};
}

void Pill::Place() {
    const int width = place_.right - place_.left, height = place_.bottom - place_.top;
    RECT now, to = place_;
    const POINT away = Away();
    OffsetRect(&to, away.x, away.y);
    GetWindowRect(Window(), &now);
    if (picture_) picture_->Head().place = to;
    if (EqualRect(&now, &to)) return;
    SetWindowPos(Window(), HWND_TOPMOST, to.left, to.top, width, height, SWP_NOACTIVATE);
    if (now.right - now.left == width && now.bottom - now.top == height) return;
    sheet_->Shape(width, height, Radius());
}

void Pill::DrawApp(Canvas& c, const Item& item, bool over) {
    const Button& button = shown_.buttons[item.index];
    const Box& b = item.box;
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    const float plate = Scale(float(options_.icon + std::max(options_.spacing - 4, 0))), corner = look_.app * plate;
    const Box square{std::round(cx - plate / 2), std::round(cy - plate / 2), plate, plate};
    bool active = false, flashing = false;
    const Badge* badge = nullptr;
    for (size_t i = 0; i < button.windows.size(); i++) {
        active |= button.windows[i].active;
        flashing |= button.windows[i].flashing;
        if (button.badges[i].progressState || button.badges[i].overlay) badge = &button.badges[i];
    }
    if (!button.windows.empty()) {
        const bloom::Fill fill = flashing ? bloom::Flat(bloom::Faded(look_.warn.mark, 0.45))
                                 : active ? look_.picked.fill
                                          : look_.piece.fill;
        if (button.windows.size() > 1)
            c.Fill({square.x + Scale(kStack), square.y, square.w, square.h}, corner, look_.piece.fill);
        c.Fill(square, corner, fill);
    }
    if (over) c.Fill(square, corner, bloom::Flat(look_.plane1));
    const int icon = int(std::lround(Scale(float(options_.icon))));
    const int x = int(cx) - icon / 2, y = int(cy) - icon / 2;
    if (button.app.size == icon)
        c.Picture(button.app.pixels, icon, x, y);
    else if (button.icon)
        c.Icon(button.icon, icon, x, y);
    else
        c.Text(item.name.substr(0, 1), {float(x), float(y), float(icon), float(icon)}, Scale(18), 600, look_.text);
    if (badge && badge->progressState) {
        const float inset = Scale(kProgressInset), high = Scale(kProgress);
        const Box line{cx - plate / 2 + inset, cy + plate / 2 - high - Scale(2), plate - 2 * inset, high};
        c.Fill(line, high / 2, bloom::Flat(look_.track));
        const float share = badge->progressState & TBPF_INDETERMINATE ? 1 : float(badge->progress) / 100;
        const uint32_t colour = badge->progressState & TBPF_ERROR    ? look_.danger.mark
                                : badge->progressState & TBPF_PAUSED ? look_.warn.mark
                                                                     : look_.ok.mark;
        if (share > 0) c.Fill({line.x, line.y, line.w * share, line.h}, high / 2, bloom::Flat(colour));
    }
    if (badge && badge->overlay) {
        const int side = int(std::lround(Scale(kBadge)));
        c.Icon(badge->overlay, side, x + icon - side + int(Scale(3)), y + icon - side + int(Scale(3)));
    }
}

void Pill::DrawMeter(Canvas& c, const Item& item) {
    using bloom::UsageShape;
    const usage::Meter& m = shown_.meters[item.index];
    const UsageShape shape = options_.usageShape;
    const bool glass = options_.style == bloom::Style::kGlass, upright = Side();
    const float mark = Scale(kMark), gap = Scale(kMeterGap),
                size = Scale(shape == UsageShape::kNumber ? kFigureAlone : kFigure), tall = size * 1.33f;
    const float figure = TextWidth(m.figure, size, kFigureWeight);
    const bloom::Hue& hue = m.danger ? look_.danger : look_.warn;
    const bool alert = m.danger || m.warn;
    const uint32_t ink = Dimmed(!m.number ? look_.quiet : alert ? bloom::Readable(hue.word, look_) : look_.text, m.old);
    const uint32_t level =
        Dimmed(alert ? bloom::Readable(hue.mark, look_, {}, bloom::kMarkContrast) : tones_.accent, m.old);
    const Box& b = item.box;
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    const bool beside = !upright && glass && shape != UsageShape::kNumber && shape != UsageShape::kEdge;
    const bool lined = shape == UsageShape::kRuler || shape == UsageShape::kLine;
    const float barHigh = Scale(shape == UsageShape::kRuler ? kRulerHigh : kLineHigh);

    float markX, markY, textX, textY, barX = 0, barY = 0, barW = 0;
    if (beside) {
        markX = b.x;
        markY = cy - mark / 2;
        barX = b.x + mark + gap;
        barW = Scale(kLine);
        const float all = tall + Scale(kLevelGap) + barHigh;
        textX = barX;
        textY = cy - all / 2;
        barY = textY + tall + Scale(kLevelGap);
    } else if (upright) {
        const float all = mark + Scale(1) + tall + (lined ? Scale(kLevelGap) + barHigh : 0);
        markX = cx - mark / 2;
        markY = cy - all / 2;
        textX = cx - figure / 2;
        textY = markY + mark + Scale(1);
        barW = Scale(kRulerUpright);
        barX = cx - barW / 2;
        barY = textY + tall + Scale(kLevelGap);
    } else {
        const float words = mark + gap + figure, all = tall + (lined ? Scale(kLevelGap) + barHigh : 0);
        markX = cx - words / 2;
        textX = markX + mark + gap;
        textY = cy - all / 2;
        markY = textY + (tall - mark) / 2;
        barW = b.w;
        barX = b.x;
        barY = textY + tall + Scale(kLevelGap);
    }
    if (shape == UsageShape::kEdge && !upright) {
        const Box capsule{b.x, cy - Scale(kCapsule) / 2, b.w, Scale(kCapsule)};
        c.Ring(capsule, capsule.h / 2, Scale(2), look_.track);
        c.RingShare(capsule, Scale(2), level, float(m.share));
    }
    auto drawn = shown_.marks.find(m.icon);
    if (drawn != shown_.marks.end() && drawn->second.size) {
        const App& picture = drawn->second;
        if (options_.usageBrand)
            c.Picture(picture.pixels, picture.size, int(std::lround(markX)), int(std::lround(markY)),
                      m.old ? kOldShown : 1);
        else
            c.Shade(picture.pixels, picture.size, int(std::lround(markX)), int(std::lround(markY)), ink);
    } else {
        c.Text(m.letter, {markX, markY, mark, mark}, Scale(11), 700, ink);
    }
    c.Text(m.figure, {textX - Scale(2), textY, figure + Scale(4), tall}, size, kFigureWeight, ink);
    if (!lined) return;
    if (shape == UsageShape::kLine) {
        c.Fill({barX, barY, barW, barHigh}, barHigh / 2, bloom::Flat(look_.track));
        if (m.share > 0)
            c.Fill({barX, barY, std::max(barHigh, barW * float(m.share)), barHigh}, barHigh / 2, bloom::Flat(level));
        return;
    }
    const float stroke = std::round(Scale(2));
    const int last = std::max(4, bloom::RulerStrokes(double(barW * 96 / dpi_)) - 1), quarter = last / 4;
    for (int i = 0; i <= last; i++) {
        const float high = i % quarter ? Scale(kRulerLow) : barHigh,
                    x = std::round(barX + (barW - stroke) * float(i) / float(last));
        const bool lit = m.number && m.share > 0 && float(i) <= float(m.share) * float(last);
        c.Fill({x, barY + (barHigh - high) / 2, stroke, high}, stroke / 2, bloom::Flat(lit ? level : look_.track));
    }
}

// Kept: working out its outline takes longer than all the rest of a drawing.
void Pill::DrawMark(int side) {
    Canvas c(side, side);
    c.Clear();
    const Box square{0, 0, float(side), float(side)};
    if (options_.start == StartButton::kWindows) {
        c.Path(kWindowsMark, kWindowsSquare, square, tones_.accent);
    } else {
        const float unit = square.w / kFlowerSquare, r = kMiddle * unit;
        c.Path(kPetals, kFlowerSquare, square, look_.text);
        // An accent too close to the petals to be told from them leaves a hole there.
        const uint32_t middle = bloom::Contrast(tones_.accent, look_.text) < kTold ? look_.solid.top : tones_.accent;
        c.Fill({kMiddleX * unit - r, kMiddleY * unit - r, 2 * r, 2 * r}, r, bloom::Flat(middle));
    }
    GdiFlush();
    mark_.assign(c.Pixels(), c.Pixels() + size_t(side) * side);
}

void Pill::Draw() {
    const int width = place_.right - place_.left, height = place_.bottom - place_.top;
    if (!picture_ || picture_->Head().width != width || picture_->Head().height != height)
        if (auto made = Picture::Make(number_, turn_ + 1, width, height)) {
            picture_ = std::move(made);
            turn_++;
        }
    if (!picture_ || picture_->Head().width != width || picture_->Head().height != height)
        return;  // no memory: the last drawing stays
    Canvas& c = picture_->Paper();
    c.Clear();
    const Box all{0, 0, float(width), float(height)};
    const float radius = Radius();
    c.Fill(all, radius, sheet_->HasGlass() ? look_.panel : look_.solid);
    c.Ring(all, radius, Scale(1), look_.rim[0].colour);

    for (const Item& item : items_) {
        const Box& b = item.box;
        const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        auto square = [&](float side) { return Box{std::round(cx - side / 2), std::round(cy - side / 2), side, side}; };
        const int number = int(&item - items_.data());
        const bool over = number == over_;
        switch (item.part) {
            case Part::kStart: {
                if (over) c.Fill(square(Scale(kStart - 7)), Scale(12), bloom::Flat(look_.plane1));
                const int side =
                    int(std::lround(Scale(options_.start == StartButton::kWindows ? kWindowsMarkSize : kFlower)));
                if (mark_.size() != size_t(side) * side) DrawMark(side);
                c.Picture(mark_, side, int(std::lround(cx)) - side / 2, int(std::lround(cy)) - side / 2);
                break;
            }
            case Part::kApp:
                DrawApp(c, item, over);
                break;
            case Part::kUsage:
                DrawMeter(c, item);
                break;
            case Part::kSign: {
                const system_signs::Sign& sign = shown_.signs[item.index];
                if (over) c.Fill(square(Scale(kTrayCell - 4)), Scale(8), bloom::Flat(look_.plane1));
                if (sign.glyph.empty())
                    c.Text(sign.text, b, Scale(12), kClockWeight, look_.text);
                else
                    c.Glyph(sign.glyph, b, Scale(kTrayIcon), look_.text);
                break;
            }
            case Part::kTray: {
                const TrayIcon& icon = shown_.tray[item.index];
                if (over) c.Fill(square(Scale(kTrayCell - 4)), Scale(8), bloom::Flat(look_.plane1));
                const int side = int(std::lround(Scale(kTrayIcon)));
                if (icon.icon) c.Icon(icon.icon, side, int(cx) - side / 2, int(cy) - side / 2);
                break;
            }
            case Part::kClock: {
                if (over)
                    c.Fill({b.x + Scale(2), cy - Scale(18), b.w - Scale(4), Scale(36)}, Scale(8),
                           bloom::Flat(look_.plane1));
                const float size = Scale(Side() ? 11 : shown_.day.empty() ? kClockSize : kClockTwo);
                if (shown_.day.empty()) {
                    c.Text(shown_.clock, b, size, kClockWeight, look_.text);
                } else {
                    const float line = size * 1.33f;
                    c.Text(shown_.clock, {b.x, cy - line, b.w, line}, size, kClockWeight, look_.text);
                    c.Text(shown_.day, {b.x, cy, b.w, line}, Side() ? Scale(9.5f) : size, kClockWeight, look_.dim);
                }
                break;
            }
        }
        if (number == focused_) c.Ring({b.x + 2, b.y + 4, b.w - 4, b.h - 8}, Scale(10), Scale(2), look_.text);
    }

    GdiFlush();
    sheet_->Paint(c.Dc(), width, height);
    PictureHead& head = picture_->Head();
    GetWindowRect(Window(), &head.place);
    head.radius = radius;
    head.style = int(options_.style);
    head.dark = options_.dark;
    head.glass = options_.glass;
    head.shown = IsWindowVisible(Window());
    Tell();
    if (!options_.picture.empty()) c.Save(options_.picture);
}

int Pill::ItemAt(POINT at) const {
    for (size_t i = 0; i < items_.size(); i++) {
        const Box& b = items_[i].box;
        if (float(at.x) >= b.x && float(at.x) < b.Right() && float(at.y) >= b.y && float(at.y) < b.Bottom())
            return int(i);
    }
    return -1;
}

void Pill::Invoke(int number) {
    if (number < 0 || number >= int(items_.size())) return;
    const Item item = items_[number];
    preview::Close();
    switch (item.part) {
        case Part::kStart:
            if (options_.start == StartButton::kBloom) {
                if (options_.launches) launcher::ShowBloom();
            } else {
                launcher::ShowStart();
            }
            break;
        case Part::kTray: {
            const RECT r = OnScreen(item);
            const POINT middle{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
            front::Click(shown_.tray[item.index], WM_LBUTTONDOWN, middle);
            front::Click(shown_.tray[item.index], WM_LBUTTONUP, middle);
            break;
        }
        case Part::kApp: {
            const Button& button = shown_.buttons[item.index];
            if (button.app.folder) {
                pages::Open(options_, pages::Page::kFolder, edge_, OnScreen(item), button.app.path, button.app.name);
            } else if (button.windows.empty()) {
                if (options_.launches) launcher::Run(button.app.id);
            } else {
                // Further presses go through the windows of one app.
                size_t next = 0;
                for (size_t i = 0; i < button.windows.size(); i++)
                    if (button.windows[i].active)
                        next = button.windows.size() > 1 ? (i + 1) % button.windows.size() : i;
                windows_list::Activate(button.windows[next].handle);
            }
            break;
        }
        case Part::kUsage:
            pages::Open(options_, pages::Page::kUsage, edge_, OnScreen(item), {}, {});
            break;
        case Part::kSign:
            if (options_.launches) launcher::Open(system_signs::Opens(shown_.signs[item.index].kind));
            break;
        case Part::kClock:
            if (options_.launches) launcher::Open(launcher::kNotifications);
            break;
    }
}

void Pill::Press(UINT message, POINT at) {
    const int number = ItemAt(at);
    if (number < 0) return;
    const Item& item = items_[number];
    if (item.part == Part::kTray) {
        ClientToScreen(Window(), &at);
        front::Click(shown_.tray[item.index], message, at);
        return;
    }
    if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN) pages::Pressed();
    if (message == WM_LBUTTONUP) return Invoke(number);
    if (item.part != Part::kApp) return;
    const Button& button = shown_.buttons[item.index];
    if (message == WM_MBUTTONUP && !button.windows.empty()) windows_list::CloseIt(button.windows.front().handle);
    if (message == WM_RBUTTONUP) {
        preview::Close();
        pages::Open(options_, button.app.folder ? pages::Page::kFolderMenu : pages::Page::kApp, edge_, OnScreen(item),
                    button.app.folder ? button.app.path : button.app.id, button.app.name);
    }
}

void Pill::Preview(int number) {
    if (number < 0 || items_[number].part != Part::kApp) return;
    const Button& button = shown_.buttons[items_[number].index];
    std::vector<preview::Shown> windows;
    for (size_t i = 0; i < button.windows.size(); i++) windows.push_back({button.windows[i], button.badges[i].buttons});
    preview::Open(options_, monitor_, edge_, OnScreen(items_[number]), std::move(windows));
}

void Pill::TakeKeyboard() {
    Reveal(true);
    SetWindowLongPtrW(Window(), GWL_EXSTYLE, GetWindowLongPtrW(Window(), GWL_EXSTYLE) & ~WS_EX_NOACTIVATE);
    SetForegroundWindow(Window());
    SetFocus(Window());
    focused_ = items_.size() > 1 ? 1 : 0;
    Draw();
    access::Focused(Window(), focused_);
}

LRESULT Pill::On(UINT message, WPARAM w, LPARAM l) {
    const HWND window = Window();
    switch (message) {
        case WM_MOUSEMOVE: {
            POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            KillTimer(window, kLeaveTimer);
            if (!tracking_) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                tracking_ = TrackMouseEvent(&track);
            }
            if (int now = ItemAt(at); now != over_) {
                over_ = now;
                Draw();
                const bool windows =
                    now >= 0 && items_[now].part == Part::kApp && !shown_.buttons[items_[now].index].windows.empty();
                if (!windows) preview::Leave();
                // The next app's come at once while another's are open.
                if (windows && preview::Window())
                    Preview(now);
                else
                    SetTimer(window, kHoverTimer, kHoverMs, nullptr);
            }
            if (over_ >= 0 && items_[over_].part == Part::kTray) Press(message, at);
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_ = false;
            over_ = -1;
            KillTimer(window, kHoverTimer);
            preview::Leave();
            Draw();
            if (options_.hides)
                SetTimer(window, kLeaveTimer, options_.hideDelay < 0 ? kLeaveMs : UINT(options_.hideDelay), nullptr);
            return 0;
        case WM_TIMER:
            if (w == kHoverTimer) {
                KillTimer(window, kHoverTimer);
                Preview(over_);
            } else if (w == kShowTimer) {
                KillTimer(window, kShowTimer);
                ComeOut();
            } else if (w == kMissedTimer) {
                KillTimer(window, kMissedTimer);
                // Over the pill it leaves with WM_MOUSELEAVE. Where the pointer is unknown (the lock screen) the pill
                // stays.
                POINT at;
                if (GetCursorPos(&at) && !PtInRect(&place_, at) && focused_ < 0)
                    SetTimer(window, kLeaveTimer, kLeaveMs, nullptr);
            } else if (!preview::Window()) {
                Reveal(false);  // else the timer comes again
            }
            return 0;
        case kMsgFrame:
            return Slide();
        case kMsgIsland:
            if (w == kIslandLeft)
                KillTimer(window, kShowTimer);
            else if (w == kIslandPressed)
                ComeOut();
            else if (!options_.islandClick)
                PointerAtEdge();
            return 0;
        case kMsgRoom:
            if (w == ABN_POSCHANGED && room_) room_->Settle();
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            Press(message, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_KEYDOWN: {
            const int count = int(items_.size());
            int step = 0;
            if (w == VK_RIGHT || w == VK_DOWN || (w == VK_TAB && GetKeyState(VK_SHIFT) >= 0)) step = 1;
            if (w == VK_LEFT || w == VK_UP || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0)) step = -1;
            if (step && count) {
                focused_ = (focused_ + step + count) % count;
                Draw();
                access::Focused(window, focused_);
            }
            if (w == VK_RETURN || w == VK_SPACE) Invoke(focused_);
            return 0;
        }
        case WM_KILLFOCUS:
            focused_ = -1;
            if (options_.hides) SetTimer(window, kLeaveTimer, kLeaveMs, nullptr);
            SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
            Draw();
            return 0;
        case WM_GETOBJECT:
            if (LRESULT given = access::Give(*this, w, l)) return given;
            break;
        case WM_CLOSE:
            return 0;  // Alt+F4 on the taskbar closes nothing
    }
    return DefWindowProcW(window, message, w, l);
}

LRESULT CALLBACK Pill::Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<Pill*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    // While the window is being made the pill has no sheet yet.
    return self && self->sheet_ ? self->On(message, w, l) : DefWindowProcW(window, message, w, l);
}

}  // namespace own
