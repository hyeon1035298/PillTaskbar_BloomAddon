// SPDX-License-Identifier: GPL-3.0-only
#include "island.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "island_body.h"
#include "island_line.h"
#include "island_motion.h"
#include "island_position.h"
#include "bloom_motion.h"
#include <windowsx.h>
#include "names.h"
#include "pill.h"
#include "settings.h"

namespace own {

namespace {

constexpr float kApart = 4;  // DIPs
constexpr UINT_PTR kLoadTimer = 1;
constexpr UINT_PTR kHoverTimer = 2;
constexpr UINT_PTR kDragTimer = 3, kSaveTimer = 4;
constexpr UINT kDragCheckMs = 40, kRetrySaveMs = 100;
constexpr UINT kCrossingMs = 120;

bool Submit(HWND window, POINT at, Canvas& canvas, float opacity) {
    BLENDFUNCTION blend{AC_SRC_OVER, 0, morph::Alpha(opacity), AC_SRC_ALPHA};
    POINT from{};
    SIZE size{canvas.Width(), canvas.Height()};
    return UpdateLayeredWindow(window, nullptr, &at, &size, canvas.Dc(), &from, 0, &blend, ULW_ALPHA);
}

bool ShowOnTop(HWND window, bool raise) {
    return SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
                        SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW | (raise ? 0 : SWP_NOZORDER));
}

// Exchange the two painted surfaces in one update so their opacities never stack.
bool ShowInstead(HWND next, HWND previous, bool raise) {
    constexpr UINT keep = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE;
    if (IsWindowVisible(previous)) {
        HDWP pair = BeginDeferWindowPos(2);
        if (pair)
            pair = DeferWindowPos(pair, next, HWND_TOPMOST, 0, 0, 0, 0,
                                  keep | SWP_SHOWWINDOW | (raise ? 0 : SWP_NOZORDER));
        if (pair) pair = DeferWindowPos(pair, previous, nullptr, 0, 0, 0, 0, keep | SWP_HIDEWINDOW | SWP_NOZORDER);
        if (pair && EndDeferWindowPos(pair)) return true;
    }
    if (!ShowOnTop(next, raise)) return false;
    if (IsWindowVisible(previous)) ShowWindow(previous, SW_HIDE);
    return true;
}

constexpr const wchar_t* kPictures[] = {L".island.bmp", L".island-start.bmp", L".island-end.bmp"};  // as in Slot

}  // namespace

Island::Island(HWND pill, Edge edge, const Options& options, HMONITOR monitor) : pill_(pill), edge_(edge) {
    id_ = settings::MonitorKey(monitor, &name_);
    static const ATOM registered = [] {
        WNDCLASSW c{};
        c.lpfnWndProc = Proc;
        c.hInstance = GetModuleHandleW(nullptr);
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.lpszClassName = kIslandClass;
        return RegisterClassW(&c);
    }();
    (void)registered;
    Configure(edge, options);
}

void Island::Configure(Edge edge, const Options& options) {
    if (edge_ != edge) FinishDrag(false);
    if (!hoverWindow_ || edge_ != edge || options.islandPlaces != options_.islandPlaces) {
        const auto found = options.islandPlaces.find(id_);
        const IslandPlace at = found == options.islandPlaces.end() ? IslandPlace{} : found->second;
        const bool side = edge == Edge::kLeft || edge == Edge::kRight;
        place_ = island_position::Place(id_, side, at.x, at.y);
    }
    edge_ = edge;
    options_ = options;
    for (int i = 0; i < kSlots; i++) {
        if (bodies_[i].window || !IslandLine::Has(options_, Slot(i))) continue;
        bodies_[i].window =
            CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kIslandClass, L"",
                            WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (!hoverWindow_) hoverWindow_ = bodies_[i].window;
    }
    if (clock_ && !IslandLine::HasLoad(options_)) {
        KillTimer(clock_, kLoadTimer);
        clock_ = nullptr;
    } else if (!clock_ && IslandLine::HasLoad(options_)) {
        clock_ = hoverWindow_;
        if (clock_ && seen_) SetTimer(clock_, kLoadTimer, load::kFirstMs, nullptr);
    }
}

Island::~Island() {
    FinishDrag(false);
    if (overlay_) DestroyWindow(overlay_);
    for (const Body& b : bodies_) {
        if (!b.window) continue;
        SetWindowLongPtrW(b.window, GWLP_USERDATA, 0);
        DestroyWindow(b.window);
    }
}

void Island::Draw(const Shown& shown, const RECT& monitor, UINT dpi) {
    if (dragging_ && (dpi_ != dpi || !EqualRect(&monitor_, &monitor))) FinishDrag(false);
    shown_ = &shown;
    clockDirty_ = false;
    monitor_ = monitor;
    dpi_ = dpi;
    if (clock_) load_ = load::Read();
    const int edge = Side() ? monitor.bottom - monitor.top : monitor.right - monitor.left;
    int length[kSlots]{};
    for (int i = 0; i < kSlots; i++) {
        Body& b = bodies_[i];
        if (!b.window) continue;
        length[i] = DrawIsland(b.canvas, options_, shown, Slot(i), edge_, edge, dpi, b.sections,
                               Slot(i) == Slot::kMiddle && options_.islandMorph ? &content_ : nullptr, &load_);
        if (length[i]) options_.Capture(*b.canvas, kPictures[i]);
    }
    const int middle = length[int(Slot::kMiddle)], start = length[int(Slot::kStart)], end = length[int(Slot::kEnd)];

    // The middle one where it is placed, but clear of the corners' where there is room for that.
    const int apart = int(std::lround(kApart * float(dpi) / 96));
    if (!middle) FinishDrag(false);
    room_ = std::max(edge - middle, 0);
    first_ = start ? start + apart : 0;
    last_ = room_ - (end ? end + apart : 0);
    if (first_ > last_) first_ = 0, last_ = room_;
    const int along[kSlots] = {Offset(), 0, edge - end};
    for (int i = 0; i < kSlots; i++) {
        Body& b = bodies_[i];
        if (!b.canvas) continue;
        const int width = b.canvas->Width(), height = b.canvas->Height();
        b.at = Side() ? POINT{edge_ == Edge::kLeft ? monitor.left : monitor.right - width, monitor.top + along[i]}
                      : POINT{monitor.left + along[i], edge_ == Edge::kTop ? monitor.top : monitor.bottom - height};
        if (morphing_) continue;
        Paint(b);
        if (seen_ && !IsWindowVisible(b.window)) ShowOnTop(b.window, !editing_);
    }
    // Paint the destination before hiding an emptied slot. Its window can still own a save retry.
    for (auto& b : bodies_) {
        if (b.canvas || !b.window) continue;
        if (IsWindowVisible(b.window)) ShowWindow(b.window, SW_HIDE);
        b.over = false;
    }
}

void Island::TickClock() {
    clockDirty_ = true;
    if (seen_ || morphing_) UpdateClock();
}

void Island::UpdateClock() {
    if (!clockDirty_ || !shown_) return;
    clockDirty_ = false;
    const auto slot = options_.islandClockAt;
    Body& b = bodies_[int(slot)];
    if (!b.canvas) return;
    const int edge = Side() ? monitor_.bottom - monitor_.top : monitor_.right - monitor_.left;
    const int old = Side() ? b.canvas->Height() : b.canvas->Width();
    // A clock tick only repaints its own slot. Keep both readings on the same sample until the next load tick.
    const int length = DrawIsland(b.canvas, options_, *shown_, slot, edge_, edge, dpi_, b.sections,
                                  slot == Slot::kMiddle && options_.islandMorph ? &content_ : nullptr, &load_);
    if (length != old) return Draw(*shown_, monitor_, dpi_);
    options_.Capture(*b.canvas, kPictures[int(slot)]);
    if (seen_ && !morphing_) Paint(b);
}

float Island::Fade() const {
    const float target = hovered_ ? 1.f : 0.f;
    if (target == hoverFrom_ || !bloom::Moves()) return target;
    const double elapsed = morph::Now() - hoverAt_;
    return std::lerp(hoverFrom_, target,
                     float(morph::Ease(elapsed / (hovered_ ? morph::kHoverIn : morph::kHoverOut), true)));
}

void Island::Hover(bool over) {
    if (!hoverWindow_ || hovered_ == over) return;
    hoverFrom_ = Fade();
    hoverAt_ = morph::Now();
    hovered_ = over;
    if (!morphing_) {
        SetTimer(hoverWindow_, kHoverTimer, 10, nullptr);
        Tick();
    }
}

void Island::Tick() {
    const float goal = hovered_ ? 1.f : 0.f;
    if (morphing_ || !seen_ || Fade() == goal) {
        KillTimer(hoverWindow_, kHoverTimer);
        if (morphing_ || !seen_) return;
        hoverFrom_ = goal;
    }
    for (const Body& b : bodies_) Paint(b);
}

void Island::Paint(const Body& b, float opacity) {
    if (!b.canvas) return;
    const float solid = morph::Solid(options_.islandSee, options_.islandHoverSee, Fade());
    // At zero opacity a press on an idle island would go to the window behind it.
    Submit(b.window, b.at, *b.canvas, std::max(1.f / 255, solid) * opacity);
}

void Island::Morph(const RECT& pill, float radius, uint32_t tint, float progress) {
    UpdateClock();
    if (!morphing_) {
        FinishDrag(false);
        morphing_ = true;
        Hover(false);
        if (hoverWindow_) KillTimer(hoverWindow_, kHoverTimer);
        if (clock_) KillTimer(clock_, kLoadTimer);
        seen_ = false;
        for (Body& b : bodies_) b.over = false;
    }
    Body& center = bodies_[int(Slot::kMiddle)];
    if (center.canvas) {
        // This top layer must never eat a click meant for a taskbar button underneath.
        if (!overlay_)
            overlay_ = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kIslandClass,
                L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const RECT island{center.at.x, center.at.y, center.at.x + center.canvas->Width(),
                          center.at.y + center.canvas->Height()};
        RECT span{}, clip{};
        UnionRect(&span, &island, &pill);
        if (overlay_ && IntersectRect(&clip, &span, &monitor_)) {
            const int w = clip.right - clip.left, h = clip.bottom - clip.top;
            if (!frame_ || frame_->Width() != w || frame_->Height() != h) frame_ = std::make_unique<Canvas>(w, h);
            auto box = [&](RECT r) {
                return Box{float(r.left - clip.left), float(r.top - clip.top), float(r.right - r.left),
                           float(r.bottom - r.top)};
            };
            DrawMorph(*frame_, edge_, box(island), box(pill), radius, dpi_, IslandLine::Fill(options_), tint, progress,
                      content_.get());
            const float solid = morph::Solid(options_.islandSee, options_.islandHoverSee, Fade());
            if (Submit(overlay_, {clip.left, clip.top}, *frame_, solid * (1 - morph::Bar(progress)))) {
                if (!IsWindowVisible(overlay_) || (IsWindowVisible(pill_) && GetWindow(pill_, GW_HWNDPREV) != overlay_))
                    ShowInstead(overlay_, center.window, true);
            }
        }
    } else if (overlay_)
        ShowWindow(overlay_, SW_HIDE);
    for (Body& b : bodies_) {
        if (&b == &center || !b.canvas) continue;
        const float opacity = morph::Content(progress);
        if (opacity > 0) Paint(b, opacity);
        if (opacity > 0 && !IsWindowVisible(b.window)) ShowOnTop(b.window, !editing_);
        if (opacity <= 0 && IsWindowVisible(b.window)) ShowWindow(b.window, SW_HIDE);
    }
}

void Island::Seen(bool seen) {
    if (seen && !seen_ && clock_ && shown_ && load::Read() != load_) Draw(*shown_, monitor_, dpi_);
    if (seen) UpdateClock();
    if (!seen) FinishDrag(false);
    const bool repaint = std::exchange(morphing_, false) || (seen != seen_);
    if (!seen || repaint) {
        if (hoverWindow_) KillTimer(hoverWindow_, kHoverTimer);
        hoverFrom_ = 0;
        hovered_ = false;
    }
    const bool before = std::exchange(seen_, seen);
    bool hideOverlay = true;
    for (Body& b : bodies_) {
        if (!b.canvas) continue;
        if (!seen) b.over = false;
        if (seen && repaint) Paint(b);
        if (seen && &b == &bodies_[int(Slot::kMiddle)] && overlay_ && IsWindowVisible(overlay_))
            hideOverlay = ShowInstead(b.window, overlay_, !editing_);
        else if (seen && !IsWindowVisible(b.window))
            ShowOnTop(b.window, !editing_);
        else if (!seen && IsWindowVisible(b.window))
            ShowWindow(b.window, SW_HIDE);
    }
    if (hideOverlay && overlay_ && IsWindowVisible(overlay_)) ShowWindow(overlay_, SW_HIDE);
    if (!clock_ || seen == before) return;
    // What was drawn may be from long ago.
    if (seen)
        SetTimer(clock_, kLoadTimer, load::kFirstMs, nullptr);
    else
        KillTimer(clock_, kLoadTimer);
}

bool Island::There() const {
    return std::ranges::any_of(bodies_, [](const Body& b) { return b.canvas != nullptr; });
}

void Island::Edit(bool held) {
    const bool wasEditing = std::exchange(editing_, held);
    if (!held) {
        if (wasEditing && seen_)
            for (const auto& b : bodies_)
                if (IsWindowVisible(b.window)) ShowOnTop(b.window, true);
        return;
    }
    FinishDrag(false);
    Hover(false);
    for (Body& b : bodies_)
        if (std::exchange(b.over, false)) Paint(b);
}

void Island::Parts(edit::Layout& layout) const {
    if (!seen_) return;
    constexpr const wchar_t* ids[] = {L"island", L"island.start", L"island.end"};  // as in Slot
    for (int i = 0; i < kSlots; i++) {
        const Body& b = bodies_[i];
        RECT r;
        if (b.canvas && IsWindowVisible(b.window) && GetWindowRect(b.window, &r)) layout.Island(ids[i], r, b.sections);
    }
}

bool Island::Body::Contains(POINT screen) const {
    if (!canvas) return false;
    const RECT box{at.x, at.y, at.x + canvas->Width(), at.y + canvas->Height()};
    return PtInRect(&box, screen);
}

bool Island::Contains(POINT at) const {
    return std::ranges::any_of(bodies_, [&](const Body& b) { return b.Contains(at); });
}

int Island::Offset() const {
    const int at = dragging_ ? offset_ : int(std::lround(double(room_) * place_ / island_position::kEnd));
    return std::clamp(at, first_, last_);
}

void Island::MoveMiddle() {
    Body& b = bodies_[int(Slot::kMiddle)];
    if (!b.canvas) return;
    LONG& at = Side() ? b.at.y : b.at.x;
    const int next = Origin() + Offset();
    if (at == next) return;
    at = next;
    if (seen_ && !morphing_) Paint(b);
}

void Island::Save(int at) {
    place_ = at;
    if (!options_.islandWritable || id_.empty()) return;
    island_position::Move(id_, name_, Side(), at);
    Flush(false);
}

void Island::Flush(bool retry) {
    const HWND window = bodies_[int(Slot::kMiddle)].window;
    KillTimer(window, kSaveTimer);
    retry_ = false;
    if (!island_position::Flush(options_.data) && !retry)
        retry_ = SetTimer(window, kSaveTimer, kRetrySaveMs, nullptr) != 0;
}

void Island::Drag(POINT point) {
    offset_ = Along(point) - Origin() - grab_;
    MoveMiddle();
}

void Island::FinishDrag(bool keep) {
    if (!dragging_) return;
    const int at = Offset();
    dragging_ = false;
    const HWND window = bodies_[int(Slot::kMiddle)].window;
    KillTimer(window, kDragTimer);
    if (GetCapture() == window) ReleaseCapture();
    if (keep && room_ && at != Offset()) {
        Save(int(std::lround(double(at) * island_position::kEnd / room_)));
    }
    MoveMiddle();
}

void Island::Button(UINT message, WPARAM keys, POINT screen, HWND source) {
    if (!seen_ || editing_ || morphing_) return;
    Body& middle = bodies_[int(Slot::kMiddle)];
    if (message == WM_LBUTTONUP) {
        if (std::exchange(suppressUp_, false)) {
            FinishDrag(!(GetAsyncKeyState(VK_ESCAPE) & 0x8000));
        } else if (!dragging_ && !(keys & MK_CONTROL) && Contains(screen))
            PostMessageW(pill_, kMsgIsland, kIslandPressed, 0);
        return;
    }
    if (dragging_) return;
    const bool ctrl = (keys & MK_CONTROL) != 0;
    if (message == WM_LBUTTONDOWN) suppressUp_ = ctrl;
    if (!ctrl || !Contains(screen)) return;
    SendMessageW(pill_, kMsgIsland, kIslandLeft, 0);
    for (Body& b : bodies_) b.over = false;
    Hover(false);
    if ((source && source != middle.window) || !middle.Contains(screen)) return;
    if (message == WM_RBUTTONUP) {
        Save(island_position::kMiddle);
        MoveMiddle();
    } else if (message == WM_LBUTTONDOWN) {
        SetCapture(middle.window);
        if (GetCapture() != middle.window) return;
        grab_ = Along(screen) - Along(middle.at);
        offset_ = Along(middle.at) - Origin();
        dragging_ = true;
        const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        physical_ = (GetAsyncKeyState(button) & 0x8000) ? button : 0;
        if (!SetTimer(middle.window, kDragTimer, kDragCheckMs, nullptr)) FinishDrag(false);
    }
}

bool Island::Crossing(POINT at) const {
    const LONG half = std::lround(options_.islandHeight * dpi_ / 192.);
    auto shares = [&](POINT point) { return MonitorFromPoint(point, MONITOR_DEFAULTTONULL) != nullptr; };
    return ((edge_ != Edge::kRight && at.x - monitor_.left < half && shares({monitor_.left - 1, at.y})) ||
            (edge_ != Edge::kLeft && monitor_.right - 1 - at.x < half && shares({monitor_.right, at.y})) ||
            (edge_ != Edge::kBottom && at.y - monitor_.top < half && shares({at.x, monitor_.top - 1})) ||
            (edge_ != Edge::kTop && monitor_.bottom - 1 - at.y < half && shares({at.x, monitor_.bottom})));
}

void Island::Again() {
    if (shown_ && load::Read() != load_) Draw(*shown_, monitor_, dpi_);
    const bool soon = load_.widget || (options_.islandCpu && load_.cpu < 0);
    SetTimer(clock_, kLoadTimer, soon ? load::kFirstMs : load::kEveryMs, nullptr);
}

LRESULT CALLBACK Island::Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<Island*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, w, l);
    switch (message) {
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            if (!self->seen_ || self->editing_ || self->morphing_) return 0;
            if (self->dragging_) {
                if (message == WM_MOUSEMOVE && window == self->bodies_[int(Slot::kMiddle)].window) {
                    POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    if (ClientToScreen(window, &at)) self->Drag(at);
                }
                return 0;
            }
            for (Body& b : self->bodies_) {
                const bool over = message == WM_MOUSEMOVE && !(w & MK_CONTROL);
                if (b.window != window || over == b.over) continue;
                b.over = over;
                self->Hover(over);
                if (over) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                    TrackMouseEvent(&track);
                }
                const POINT at{b.at.x + GET_X_LPARAM(l), b.at.y + GET_Y_LPARAM(l)};
                PostMessageW(self->pill_, kMsgIsland, over ? kIslandOver : kIslandLeft,
                             over && self->Crossing(at) ? kCrossingMs : 0);
            }
            return 0;
        case WM_TIMER:
            if (w == kHoverTimer) self->Tick();
            if (w == kLoadTimer && self->seen_ && self->clock_ == window) self->Again();
            if (w == kSaveTimer && self->retry_) self->Flush(true);
            if (w == kDragTimer && self->dragging_) {
                // A no-activate window may not receive Escape or motion beyond its own bounds.
                POINT at;
                if (GetCapture() != window || (GetAsyncKeyState(VK_ESCAPE) & 0x8000) ||
                    (self->physical_ && !(GetAsyncKeyState(self->physical_) & 0x8000)))
                    self->FinishDrag(false);
                else if (self->physical_ && GetCursorPos(&at))
                    self->Drag(at);
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (ClientToScreen(window, &at)) self->Button(message, w, at, window);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (w != VK_ESCAPE || !self->dragging_) break;
            [[fallthrough]];
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            if (window == self->bodies_[int(Slot::kMiddle)].window) self->FinishDrag(false);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(window, message, w, l);
}

}  // namespace own
