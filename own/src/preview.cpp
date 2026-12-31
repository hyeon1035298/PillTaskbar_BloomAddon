// SPDX-License-Identifier: GPL-3.0-only
#include "preview.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "bloom_motion.h"
#include "canvas.h"
#include "island_motion.h"
#include "names.h"
#include "running_folder.h"
#include "sheet.h"
#include "tooltip.h"

namespace own::preview {

namespace {

// DIPs
constexpr float kCard = 200, kPicture = 116, kTitle = 30, kButtons = 32, kPad = 8, kGap = 8, kClose = 24;
constexpr float kTurn = 34, kButton = 28;
constexpr UINT_PTR kLeaveTimer = 1;
constexpr UINT kLeaveMs = 300;
constexpr float kTitleSize = 12;
constexpr int kFadeMs = 167;       // as long as Windows' own previews take to go
constexpr float kPressable = 0.5;  // from this opacity on they take the pointer

struct Spot {
    Box box;
    int index;   // in windows; -1 for the page controls
    int button;  // of the app's own or a negative action below
};
constexpr int kActivate = -1, kClosing = -2, kBack = -3, kForward = -4;

struct State {
    State() = default;
    State(const State&) = delete;
    ~State() {
        for (HTHUMBNAIL t : pictures) DwmUnregisterThumbnail(t);
    }

    Options options;
    bloom::Look look{};
    HMONITOR screen = nullptr;
    Edge edge = Edge::kBottom;
    RECT button{};
    std::wstring group;
    ULONGLONG leaveDue = 0;
    bool inside = false;
    std::vector<Shown> windows;
    std::vector<Spot> spots;
    std::vector<HTHUMBNAIL> pictures;
    std::unique_ptr<Sheet> sheet;
    Tooltip tip;
    RECT bounds{}, monitor{};  // where it rests
    std::unique_ptr<Canvas> canvas;
    float scale = 1, corner = 0;
    UINT dpi = 96;
    int over = -1, pressed = -1;
    int first = 0, capacity = 0, wheel = 0;
    bool Side() const { return edge == Edge::kLeft || edge == Edge::kRight; }
    int Last() const { return int(windows.size()) - capacity; }

    POINT way{};                  // from its rest to where it comes from
    float opacity = 0, away = 0;  // now; `away` is the share of `way`
    float from = 0, fromAway = 0;
    double began = 0, length = 0;  // steady clock, milliseconds
    bool leaving = false;
    bool waits = false;   // for its first frame, from which the time runs
    bool warm = false;    // it leaves because the pointer did
    bool framed = false;  // a thread asks for its frames
    bool takes = true;    // the pointer; as Sheet makes the window
};
// At most one fades. When the next has to go, what is left of it goes at once.
std::unique_ptr<State> g_open, g_leaving;

State* Of(HWND window) {
    for (const auto* one : {&g_open, &g_leaving})
        if (*one && (*one)->sheet && (*one)->sheet->Window() == window) return one->get();
    return nullptr;
}

// Taken out first: destroying the window sends it messages.
void Drop(std::unique_ptr<State>& one) {
    const std::unique_ptr<State> gone = std::move(one);
}

float S(float dips) {
    return dips * g_open->scale;
}

bool Live(const AppWindow& window) {
    DWORD process = 0;
    return GetWindowThreadProcessId(window.handle, &process) && (!window.process || window.process == process) &&
           GetAncestor(window.handle, GA_ROOT) == window.handle;
}

bool Same(const AppWindow& a, const AppWindow& b) {
    return a.handle == b.handle && a.process == b.process && a.arrival == b.arrival;
}

bool Visible(const ThumbButton& button) {
    return !(button.flags & THBF_HIDDEN);
}

bool Enabled(const ThumbButton& button) {
    return !(button.flags & (THBF_DISABLED | THBF_HIDDEN | THBF_NONINTERACTIVE));
}

int SpotAt(POINT at) {
    const POINT source = g_open->sheet->Source();
    at.x += source.x;
    at.y += source.y;
    // The small ones lie on the large ones and come after them.
    for (size_t i = g_open->spots.size(); i-- > 0;) {
        const Box& b = g_open->spots[i].box;
        if (float(at.x) >= b.x && float(at.x) < b.Right() && float(at.y) >= b.y && float(at.y) < b.Bottom())
            return int(i);
    }
    return -1;
}

// The picture as it is, where and as solid as it is now, and Windows' pictures on it with it.
void Put(State& o) {
    const BYTE alpha = morph::Alpha(o.opacity);
    if (const bool takes = !o.leaving && o.opacity >= kPressable; takes != o.takes) {
        // What can hardly be seen lets a press through to the window under it.
        o.takes = takes;
        const HWND window = o.sheet->Window();
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        SetWindowLongPtrW(window, GWL_EXSTYLE, takes ? style & ~WS_EX_TRANSPARENT : style | WS_EX_TRANSPARENT);
    }
    RECT at = o.bounds;
    OffsetRect(&at, int(std::lround(float(o.way.x) * o.away)), int(std::lround(float(o.way.y) * o.away)));
    o.sheet->Paint(o.canvas->Dc(), at, o.monitor, o.corner, alpha);
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags = DWM_TNP_OPACITY;
    p.opacity = alpha;
    for (HTHUMBNAIL t : o.pictures) DwmUpdateThumbnailProperties(t, &p);
}

// One frame; false once it is there.
bool Step(State& o) {
    const double part = o.length > 0 ? std::clamp((morph::Now() - o.began) / o.length, 0.0, 1.0) : 1;
    if (o.leaving) {
        o.opacity = std::lerp(o.from, 0.0f, float(part));  // where it is: only what comes moves
    } else {
        const float come = float(bloom::motion::Eased(bloom::motion::kEase, part));
        o.opacity = std::lerp(o.from, 1.0f, come);
        o.away = std::lerp(o.fromAway, 0.0f, come);
    }
    Put(o);
    return part < 1;
}

// Holds nothing but the window's handle, and ends with the window or with its motion.
DWORD WINAPI Frames(void* window) {
    constexpr DWORD kFrameMs = 10;  // where Windows does not tell its frames
    constexpr UINT kAnswerMs = 200;
    for (DWORD_PTR on = TRUE; on;) {
        if (FAILED(DwmFlush())) Sleep(kFrameMs);
        DWORD owner = 0;
        if (!GetWindowThreadProcessId(HWND(window), &owner) || owner != GetCurrentProcessId()) break;
        if (!SendMessageTimeoutW(HWND(window), kMsgFrame, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, kAnswerMs, &on))
            on = TRUE;
    }
    return 0;
}

// Sets out from where it is now; false when it is there already.
bool Go(State& o, bool leaving) {
    constexpr SIZE_T kStack = 64 * 1024;
    o.leaving = leaving;
    o.from = o.opacity;
    o.fromAway = o.away;
    o.began = morph::Now();
    o.waits = true;
    const bool there = leaving ? o.opacity == 0 : o.opacity == 1 && o.away == 0;
    o.length = there || !bloom::Fades() ? 0 : leaving ? kFadeMs * double(o.opacity) : bloom::motion::kEnterMs;
    if (o.length > 0 && !o.framed) {
        const HANDLE frames =
            CreateThread(nullptr, kStack, Frames, o.sheet->Window(), STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (frames) CloseHandle(frames);
        o.framed = frames != nullptr;
        if (!frames) o.length = 0;
    }
    return Step(o);
}

// What is in g_leaving sets out.
void Fade(bool warm) {
    g_leaving->tip.Hide();
    KillTimer(g_leaving->sheet->Window(), kLeaveTimer);
    g_leaving->warm = warm;
    if (!Go(*g_leaving, true)) Drop(g_leaving);
}

void FadeOpen(bool warm) {
    if (!g_open) return;
    Drop(g_leaving);
    g_leaving = std::move(g_open);
    Fade(warm);
}

void Draw() {
    State& o = *g_open;
    const auto& look = o.look;
    Canvas& c = *o.canvas;
    c.Clear();
    const Box all{0, 0, float(c.Width()), float(c.Height())};
    const float corner = o.corner;
    c.Fill(all, corner, o.sheet->HasGlass() ? look.panel : look.solid);
    c.Rim(all, corner, o.scale, look);
    for (size_t i = 0; i < o.spots.size(); i++) {
        const Spot& s = o.spots[i];
        const bool over = int(i) == o.over;
        if (s.index < 0) {
            const bool back = s.button == kBack;
            const bool enabled = back ? o.first > 0 : o.first < o.Last();
            const auto glyph = o.Side() ? (back ? L"\uE70E" : L"\uE70D") : (back ? L"\uE76B" : L"\uE76C");
            const Box& b = s.box;
            if (over && enabled) {
                const float side = S(kButton);
                c.Fill({b.x + (b.w - side) / 2, b.y + (b.h - side) / 2, side, side}, S(8), bloom::Flat(look.plane1));
            }
            c.Glyph(glyph, b, S(14), enabled ? look.text : look.quiet);
            continue;
        }
        const Shown& shown = o.windows[s.index];
        if (s.button == kActivate) {
            const uint32_t plane = shown.window.active ? look.picked.fill.top : over ? look.plane1 : 0;
            if (plane) c.Fill(s.box, S(8), bloom::Flat(plane));
            c.Text(shown.window.title, {s.box.x + S(8), s.box.y, s.box.w - S(16 + kClose), S(kTitle)}, S(kTitleSize),
                   600, look.text);
        } else if (s.button == kClosing) {
            if (over) c.Fill(s.box, S(6), bloom::Flat(look.dangerFill));
            c.Glyph(L"\xE8BB", s.box, S(9), over ? look.dangerInk : look.dim);
        } else {
            const ThumbButton& b = shown.buttons[s.button];
            if (over && Enabled(b)) c.Fill(s.box, S(6), bloom::Flat(look.plane2));
            const int side = int(std::lround(S(16)));
            if (!b.icon) continue;
            const int x = int(s.box.x + s.box.w / 2) - side / 2, y = int(s.box.y + s.box.h / 2) - side / 2;
            if (b.flags & THBF_DISABLED) {
                Canvas dim(side, side);
                dim.Clear();
                dim.Icon(b.icon.get(), side, 0, 0);
                c.Paste(dim, x, y, .55f);
            } else {
                c.Icon(b.icon.get(), side, x, y);
            }
        }
    }
    o.options.Capture(c, L".preview.bmp");
}

// SetThumbnailClip uses client coordinates. DWM takes a rectangle in the complete source, including its frame.
bool Crop(const Shown& shown, SIZE& source, DWM_THUMBNAIL_PROPERTIES& properties) {
    const RECT& clip = shown.thumbnail.clip;
    if (IsRectEmpty(&clip)) return true;
    HWND window = shown.window.handle;
    POINT origin{};
    RECT client{}, frame{}, area{};
    if (!GetClientRect(window, &client) || !IntersectRect(&area, &clip, &client) || !GetWindowRect(window, &frame) ||
        !ClientToScreen(window, &origin))
        return false;
    OffsetRect(&area, origin.x - frame.left, origin.y - frame.top);
    const RECT bounds{0, 0, source.cx, source.cy};
    if (!IntersectRect(&properties.rcSource, &area, &bounds)) return false;
    properties.dwFlags |= DWM_TNP_RECTSOURCE;
    const auto& r = properties.rcSource;
    source = {r.right - r.left, r.bottom - r.top};
    return true;
}

// A full last view keeps the arrows still and covers the last few windows without empty slots.
void Page(State& o, bool opening, const POINT* pointer = nullptr) {
    o.tip.Hide();
    const std::vector<HTHUMBNAIL> before = std::exchange(o.pictures, {});
    o.spots.clear();
    o.over = o.pressed = -1;
    const RECT& m = o.monitor;
    const RECT& button = o.button;
    const Edge edge = o.edge;
    const bool side = o.Side();
    const bool buttons = std::any_of(o.windows.begin(), o.windows.end(), [](const Shown& s) {
        return std::any_of(s.buttons.begin(), s.buttons.end(), Visible);
    });
    const float high = kTitle + kPicture + kPad + (buttons ? kButtons : 0);
    const float room = float(side ? m.bottom - m.top : m.right - m.left) * .9f / o.scale;
    const float stride = (side ? high : kCard) + kGap;
    const int count = int(o.windows.size());
    const float inset = count > 1 && count * stride - kGap + 2 * kPad > room ? kTurn : kPad;
    o.capacity = std::clamp(int((room - 2 * inset + kGap) / stride), 1, count);
    o.first = std::min(o.first, o.Last());
    const float length = o.capacity * stride - kGap + 2 * inset;
    const int width = int(S(side ? kCard + 2 * kPad : length));
    const int height = int(S(side ? length : high + 2 * kPad));
    if (o.Last()) {
        const float turn = S(inset), w = float(width), h = float(height);
        o.spots.push_back({side ? Box{0, 0, w, turn} : Box{0, 0, turn, h}, -1, kBack});
        o.spots.push_back({side ? Box{0, h - turn, w, turn} : Box{w - turn, 0, turn, h}, -1, kForward});
    }
    HWND window = o.sheet->Window();
    for (int i = o.first; i < o.first + o.capacity; i++) {
        const Shown& s = o.windows[i];
        const float along = inset + float(i - o.first) * stride;
        const float x = S(side ? kPad : along), y = S(side ? along : kPad);
        o.spots.push_back({{x, y, S(kCard), S(high)}, i, kActivate});
        o.spots.push_back({{x + S(kCard - kClose - 3), y + S(3), S(kClose), S(kClose)}, i, kClosing});
        const auto visible = std::count_if(s.buttons.begin(), s.buttons.end(), Visible);
        float at = x + (S(kCard) - float(visible) * S(kButton)) / 2;
        for (size_t b = 0; b < s.buttons.size(); b++) {
            if (!Visible(s.buttons[b])) continue;
            o.spots.push_back({{at, y + S(kTitle + kPicture + 4), S(kButton), S(26)}, i, int(b)});
            at += S(kButton);
        }
        HTHUMBNAIL picture = nullptr;
        SIZE source{};
        if (!Live(s.window) || !windows_list::Current(s.window) ||
            FAILED(DwmRegisterThumbnail(window, s.window.handle, &picture)))
            continue;
        DwmQueryThumbnailSourceSize(picture, &source);
        DWM_THUMBNAIL_PROPERTIES p{
            DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY, {}, {}, morph::Alpha(o.opacity), TRUE, FALSE};
        if (!Crop(s, source, p)) {
            DwmUnregisterThumbnail(picture);
            continue;
        }
        o.pictures.push_back(picture);
        const float roomW = S(kCard - 2 * kPad), roomH = S(kPicture);
        const float fit =
            source.cx > 0 && source.cy > 0 ? std::min({roomW / float(source.cx), roomH / float(source.cy), 1.0f}) : 1;
        const float w = float(source.cx) * fit, h = float(source.cy) * fit, px = x + S(kPad) + (roomW - w) / 2,
                    py = y + S(kTitle) + (roomH - h) / 2;
        p.rcDestination = {LONG(px), LONG(py), LONG(px + w), LONG(py + h)};
        DwmUpdateThumbnailProperties(picture, &p);
    }
    const int gap = int(S(kGap));
    int left = button.left + (button.right - button.left - width) / 2;
    int top = button.top + (button.bottom - button.top - height) / 2;
    if (edge == Edge::kBottom) top = button.top - gap - height;
    if (edge == Edge::kTop) top = button.bottom + gap;
    if (edge == Edge::kLeft) left = button.right + gap;
    if (edge == Edge::kRight) left = button.left - gap - width;
    left = std::clamp(left, int(m.left) + gap, std::max(int(m.left) + gap, int(m.right) - gap - width));
    top = std::clamp(top, int(m.top) + gap, std::max(int(m.top) + gap, int(m.bottom) - gap - height));
    if (!o.canvas || o.canvas->Width() != width || o.canvas->Height() != height)
        o.canvas = std::make_unique<Canvas>(width, height);
    o.bounds = {left, top, left + width, top + height};
    if (pointer) o.over = SpotAt(*pointer);
    Draw();
    if (opening) {
        if (o.sheet->Ready()) SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        Go(o, false);
    } else {
        Put(o);
    }
    // The new pictures are there before the old ones go, so none is missing for a frame.
    for (HTHUMBNAIL t : before) DwmUnregisterThumbnail(t);
}

void Turn(State& o, int step, POINT at) {
    const int next = std::clamp(o.first + step, 0, o.Last());
    if (next == o.first) return;
    o.first = next;
    Page(o, false, &at);
}

void Enter(HWND window) {
    g_open->leaveDue = 0;
    KillTimer(window, kLeaveTimer);
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
    g_open->inside = TrackMouseEvent(&track);
}

void Tip(State& o, bool show) {
    if (o.over < 0) return o.tip.Hide();
    const auto& spot = o.spots[o.over];
    if (spot.index < 0 || spot.button == kClosing) return o.tip.Hide();
    const auto& shown = o.windows[spot.index];
    const auto& label = spot.button == kActivate ? shown.thumbnail.tip : shown.buttons[spot.button].tip;
    if (label.empty()) return o.tip.Hide();
    if (!show) return o.tip.Watch(o.sheet->Window());
    if (!windows_list::Current(shown.window)) return o.tip.Hide();
    const Box& box = spot.box;
    RECT cell{LONG(box.x), LONG(box.y), LONG(box.Right()), LONG(box.Bottom())};
    OffsetRect(&cell, o.bounds.left, o.bounds.top);
    o.tip.Show(o.screen, o.dpi, o.edge, o.options, o.look, o.bounds, cell, label);
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    State* o = Of(window);
    if (!o) return DefWindowProcW(window, message, w, l);
    switch (message) {
        case kMsgFrame:
            // Making the window or bringing an app to the front can take longer than several frames.
            if (std::exchange(o->waits, false)) o->began = morph::Now();
            if (Step(*o)) return TRUE;
            o->framed = false;
            if (o->leaving) Drop(g_leaving);
            return FALSE;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DISPLAYCHANGE:
            Dismiss();
            return 0;
    }
    if (o->leaving) return DefWindowProcW(window, message, w, l);
    switch (message) {
        case WM_MOUSEMOVE: {
            Enter(window);
            if (const int now = SpotAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); now != o->over) {
                o->over = now;
                Tip(*o, false);
                Draw();
                Put(*o);
            }
            return 0;
        }
        case WM_MOUSEHOVER:
            if (o->tip.Hover(w) && o->takes && o->over == SpotAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)})) Tip(*o, true);
            return 0;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (!o->takes || !o->Last() || !ScreenToClient(window, &at) || !o->sheet->Contains(at)) break;
            Enter(window);
            o->wheel += (message == WM_MOUSEWHEEL ? -1 : 1) * GET_WHEEL_DELTA_WPARAM(w);
            const int step = o->wheel / WHEEL_DELTA;
            o->wheel %= WHEEL_DELTA;
            Turn(*o, step, at);
            return 0;
        }
        case WM_MOUSELEAVE:
            o->inside = false;
            o->pressed = -1;
            o->tip.Hide();
            if (std::exchange(o->over, -1) >= 0) {
                Draw();
                Put(*o);
            }
            Leave();
            return 0;
        case WM_CANCELMODE:
        case WM_CAPTURECHANGED:
            o->pressed = -1;
            o->tip.Hide();
            return 0;
        case WM_TIMER:
            // A queued WM_TIMER can survive KillTimer and even a return to the same button.
            if (w == kLeaveTimer && o->leaveDue && GetTickCount64() >= o->leaveDue) FadeOpen(true);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            o->tip.Hide();
            o->pressed = o->takes ? SpotAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}) : -1;
            return 0;
        case WM_LBUTTONUP: {
            // Only what was pressed here too: a press that began before they came belongs to the window under them.
            const int at = SpotAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            if (std::exchange(o->pressed, -1) != at || at < 0) return 0;
            const Spot spot = o->spots[size_t(at)];
            if (spot.index < 0) {
                o->wheel = 0;
                // The tail overlaps the preceding page. Back must still return to that page's start.
                const int page = spot.button == kBack ? (o->first - 1) / o->capacity : o->first / o->capacity + 1;
                Turn(*o, page * o->capacity - o->first, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                return 0;
            }
            const Shown& shown = o->windows[spot.index];
            if (!Live(shown.window) || !windows_list::Current(shown.window)) {
                Dismiss();
                return 0;
            }
            const HWND target = shown.window.handle;
            if (spot.button >= 0) {
                const ThumbButton& button = shown.buttons[spot.button];
                if (!Enabled(button)) return 0;
                if (front::Press(target, button) && (button.flags & THBF_DISMISSONCLICK)) Close();
                return 0;
            }
            Close();
            if (spot.button == kClosing)
                windows_list::CloseIt(target);
            else
                windows_list::Show(target);
            return 0;
        }
    }
    return DefWindowProcW(window, message, w, l);
}

}  // namespace

void Open(const Options& options,
          HMONITOR monitor,
          Edge edge,
          RECT button,
          std::vector<Shown> windows,
          const std::wstring& group) {
    std::erase_if(windows, [](const Shown& s) { return !Live(s.window); });
    if (windows.empty()) return Dismiss(monitor);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return Dismiss(monitor);
    if ((g_open && g_open->screen != monitor) || (g_leaving && g_leaving->screen != monitor)) Dismiss();
    const auto same = [&](const std::unique_ptr<State>& one) {
        return one && one->sheet->Ready() && one->screen == monitor && one->edge == edge &&
               EqualRect(&one->button, &button) && one->group == group && one->options == options;
    };
    const bool warm = Warm(monitor);
    if (same(g_leaving) && !same(g_open)) {
        std::swap(g_open, g_leaving);
        if (g_leaving) Fade(true);
    } else if (!same(g_open)) {
        FadeOpen(true);
        g_open = std::make_unique<State>();
    }
    State& o = *g_open;
    const bool back = o.sheet != nullptr;
    if (back) KillTimer(o.sheet->Window(), kLeaveTimer);
    if (!back || !Same(o.windows.front().window, windows.front().window)) o.first = 0;
    o.wheel = 0;
    o.leaveDue = 0;
    o.inside = false;
    o.group = group;
    o.windows = std::move(windows);
    o.monitor = info.rcMonitor;
    o.options = options;
    o.screen = monitor;
    o.edge = edge;
    o.button = button;
    UINT dpi = 96, unused = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &unused);
    o.dpi = dpi;
    o.scale = float(dpi) / 96;
    o.look = LookOf(options);
    o.corner = S(o.look.corner.card);
    const int step = int(std::lround(S(float(bloom::motion::kStep))));
    o.way = {edge == Edge::kLeft    ? -step
             : edge == Edge::kRight ? step
                                    : 0,
             edge == Edge::kTop      ? -step
             : edge == Edge::kBottom ? step
                                     : 0};
    if (!back) {
        o.sheet = std::make_unique<Sheet>(kPreviewClass, Proc, nullptr, o.look, options.glass, options.blur);
        // Beside others that are open it only fades in: between two apps nothing travels.
        o.away = warm || !bloom::Moves() ? 0.0f : 1.0f;
    }
    Page(o, true);
    o.sheet->Seen(true);
}

void Restyle(HMONITOR monitor, const Options& options, const bloom::Look& look) {
    if (!Window(monitor)) return;
    State& o = *g_open;
    o.options = options;
    o.look = look;
    o.sheet->SetGlass(look, options.glass, options.blur);
    if (o.tip.Visible()) {
        o.tip.Restyle(options, look);
        Tip(o, true);
    }
    Draw();
    Put(o);
}

void Refresh(HMONITOR monitor, const std::vector<Button>& buttons) {
    if (!Window(monitor)) return;
    State& o = *g_open;
    // A recycled handle, even in the same process, cannot carry its old preview into a different group.
    const Button* group = nullptr;
    for (const Shown& old : o.windows) {
        const auto next = std::find_if(buttons.begin(), buttons.end(), [&](const Button& b) {
            if (b.app.id != o.group) return false;
            return std::any_of(b.windows.begin(), b.windows.end(),
                               [&](const AppWindow& w) { return Same(old.window, w); });
        });
        if (next != buttons.end()) {
            group = &*next;
            break;
        }
    }
    if (!group || group->badges.size() != group->windows.size()) return Dismiss(monitor);
    const auto& windows = group->windows;
    bool layout = windows.size() != o.windows.size(), redraw = false, tips = false;
    for (size_t i = 0; !layout && i < windows.size(); ++i) {
        Shown& old = o.windows[i];
        const auto& badge = group->badges[i];
        const auto& keys = badge.buttons;
        layout = !Same(old.window, windows[i]) || !EqualRect(&old.thumbnail.clip, &badge.thumbnail.clip) ||
                 keys.size() != old.buttons.size();
        if (layout) break;
        if (old.thumbnail.tip != badge.thumbnail.tip) {
            old.thumbnail.tip = badge.thumbnail.tip;
            tips = true;
        }
        for (size_t j = 0; j < keys.size(); ++j) {
            const auto& key = keys[j];
            auto& button = old.buttons[j];
            if (button == key) continue;
            if (button.id != key.id || Visible(button) != Visible(key)) {
                layout = true;
                break;
            }
            if (o.pressed >= 0 && o.spots[o.pressed].index == int(i) && o.spots[o.pressed].button == int(j))
                o.pressed = -1;
            tips |= button.tip != key.tip;
            redraw |= button.icon != key.icon || button.flags != key.flags;
            button = key;
        }
        if (old.window.title != windows[i].title || old.window.active != windows[i].active) {
            old.window.title = windows[i].title;
            old.window.active = windows[i].active;
            redraw = true;
        }
    }
    if (layout) {
        // Cancel an in-flight press before the same slot can mean another window or thumbnail button.
        o.windows.clear();
        for (size_t i = 0; i < windows.size(); ++i)
            o.windows.push_back({windows[i], group->badges[i].buttons, group->badges[i].thumbnail});
        Page(o, false);
        return;
    }
    if (tips) Tip(o, o.tip.Visible());
    if (redraw) {
        Draw();
        Put(o);
    }
}

void Leave() {
    if (!g_open || g_open->inside || g_open->leaveDue) return;
    g_open->leaveDue = GetTickCount64() + kLeaveMs;
    if (!SetTimer(g_open->sheet->Window(), kLeaveTimer, kLeaveMs, nullptr)) FadeOpen(true);
}

void Close() {
    FadeOpen(false);
    if (g_leaving) g_leaving->warm = false;
}

void Dismiss(HMONITOR monitor) {
    for (auto* one : {&g_open, &g_leaving})
        if (*one && (!monitor || (*one)->screen == monitor)) Drop(*one);
}

HWND Window() {
    return g_open ? g_open->sheet->Window() : nullptr;
}

HWND Window(HMONITOR monitor) {
    return g_open && g_open->screen == monitor ? Window() : nullptr;
}

bool Warm(HMONITOR monitor) {
    return Window(monitor) || (g_leaving && g_leaving->warm && g_leaving->screen == monitor);
}

}  // namespace own::preview
