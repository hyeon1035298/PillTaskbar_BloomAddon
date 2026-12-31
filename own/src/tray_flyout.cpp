// SPDX-License-Identifier: GPL-3.0-only
#include "tray_flyout.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "bloom_language.h"
#include "names.h"
#include "pill.h"

namespace own {
namespace {

// A notification icon has a single screen address even when several bars show the chevron.
TrayFlyout* g_open = nullptr;
// The icon a press went to keeps its address when the popup closes for another program: the icon's own comes to the
// front to show its menu or window and only then asks where its icon is. Without the address the request goes on to
// Windows' taskbar, whose hidden tray is at the far end of the screen. The next opening gives every address anew.
std::optional<TrayIcon> g_held;
constexpr int kAcross = 5, kRows = 5, kCell = 36, kPadding = 8, kGap = 6, kNav = 26, kIcon = 16;
constexpr UINT_PTR kWatch = 1;
constexpr UINT kWatchMs = 30;  // no click is shorter
constexpr int kLeft = 0, kRight = 1, kMiddle = 2;

bool Same(const TrayIcon& a, const TrayIcon& b) {
    return a.registration == b.registration;
}

// A menu or another popup of a program: above the other windows, as it has to lie above Windows' taskbar, and with no
// title bar, which a window that its user keeps on top has.
bool Pops(HWND window) {
    return (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
           (GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) != WS_CAPTION;
}

// The taskbar editor's tray.more and unnamed tray.app labels.
const wchar_t* Label(bool more) {
    return more ? bloom::Say({L"숨은 아이콘 보기", L"Show hidden icons", L"隠れたアイコンを表示", L"显示隐藏的图标"})
                : bloom::Say({L"작업표시줄 트레이", L"Taskbar Tray", L"タスクバートレイ", L"任务栏托盘"});
}

// Which of pressed_ a button message is about, -1 for the others.
int ButtonOf(UINT message) {
    switch (message) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONUP:
            return kLeft;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_RBUTTONUP:
            return kRight;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
        case WM_MBUTTONUP:
            return kMiddle;
        default:
            return -1;
    }
}

}  // namespace

std::wstring TrayIdentity(const TrayIcon& icon) {
    return std::to_wstring(icon.registration);
}

TrayFlyout::TrayFlyout(Pill& pill) : pill_(pill) {}
TrayFlyout::~TrayFlyout() = default;

const wchar_t* TrayFlyout::Name() const {
    return Label(true);
}

void TrayFlyout::Toggle(bool keyboard) {
    if (Window()) return Close();
    if (g_open) g_open->Close();
    if (auto held = std::exchange(g_held, {})) front::SetPlace(*held, {});
    sheet_ =
        std::make_unique<Sheet>(kTrayFlyoutClass, Proc, this, pill_.look_, pill_.options_.glass, pill_.options_.blur);
    HWND w = Window();
    if (!w) return;
    g_open = this;
    access::Came(*this);
    keyboard_ = back_ = keyboard;
    focus_ = keyboard ? 0 : -1;
    first_ = wheel_ = 0;
    over_ = -1;
    pressed_ = {};
    sent_ = menu_ = 0;
    down_ = past_ = false;
    Refresh();
    if (!Window()) return;
    SetWindowTextW(w, Label(false));
    SetWindowLongPtrW(w, GWL_EXSTYLE, GetWindowLongPtrW(w, GWL_EXSTYLE) & ~WS_EX_NOACTIVATE);
    sheet_->Seen(true);
    SetTimer(w, kWatch, kWatchMs, nullptr);
    if (pill_.options_.launches) SetForegroundWindow(w);
    if (Window() && GetFocus() != w) SetFocus(w);
    pill_.Draw();
    if (Window() && Focused() >= 0) {
        access::Focused(w, Focused());
        WaitForFocus();
    }
}

void TrayFlyout::Retire(bool hold) {
    tip_.Hide();
    for (const auto& item : items_) {
        if (item.part != Part::kTray) continue;
        const auto& icon = icons_[item.index];
        if (hold && sent_ && icon.registration == sent_)
            g_held = icon;
        else
            front::SetPlace(icon, {});
    }
    items_.clear();
}

void TrayFlyout::Close(bool redraw, bool toBar, bool hold) {
    HWND w = Window();
    if (!w) return;
    g_open = nullptr;
    SetWindowLongPtrW(w, GWLP_USERDATA, 0);
    access::Gone(w);
    Retire(hold);
    icons_.clear();
    // Closed for everybody before the window goes, since what follows sends messages.
    auto leaving = std::move(sheet_);
    canvas_.reset();
    if (toBar) {
        // While this window is still the active one. Without it Windows picks the next, which may be another app's.
        const HWND bar = pill_.Window();
        SetWindowLongPtrW(bar, GWL_EXSTYLE, GetWindowLongPtrW(bar, GWL_EXSTYLE) & ~WS_EX_NOACTIVATE);
        if (pill_.options_.launches) SetForegroundWindow(bar);
        SetFocus(bar);
    }
    leaving.reset();
    if (redraw) {
        pill_.Draw();
        pill_.EndHover();
    }
}

void TrayFlyout::Sent(const TrayIcon& icon, bool menu) {
    sent_ = icon.registration;
    beside_.reset();
    menu_ = 0;
    if (menu) GetWindowThreadProcessId(icon.owner, &menu_);
}

// A press that starts neither here, nor on the bar, which answers it itself, nor in the menu of an icon.
bool TrayFlyout::PressedOutside() {
    const bool down = std::ranges::any_of(std::array{VK_LBUTTON, VK_RBUTTON, VK_MBUTTON},
                                          [](int button) { return GetAsyncKeyState(button) & 0x8000; });
    POINT at{};
    if (std::exchange(down_, down) || !down || !GetCursorPos(&at)) return false;
    const HWND under = GetAncestor(WindowFromPoint(at), GA_ROOT);
    if (under == Window() || under == pill_.Window()) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(under, &process);
    return !menu_ || process != menu_ || !Pops(under);
}

// The program of an icon comes to the front with its menu, often with a window that nobody sees. Another program in
// front, or a window that shows only later, is where the user went on from the menu.
bool TrayFlyout::WentOn() {
    const HWND front = GetForegroundWindow();
    bool on = false;
    if (menu_ && front && front != Window()) {
        DWORD process = 0;
        GetWindowThreadProcessId(front, &process);
        const bool shows = IsWindowVisible(front) && !IsIconic(front) && !Pops(front) &&
                           !(GetWindowLongPtrW(front, GWL_EXSTYLE) & WS_EX_TOOLWINDOW);
        if (process == menu_ && !beside_) beside_ = shows ? front : nullptr;
        on = process != menu_ || (shows && front != *beside_);
    }
    // Twice in a row, since a menu that closes for a press on the icons leaves some other window in front for a moment.
    return std::exchange(past_, on) && on;
}

void TrayFlyout::SettingsChanged() {
    if (!Window()) return;
    sheet_->SetGlass(pill_.look_, pill_.options_.glass, pill_.options_.blur);
    tip_.Restyle(pill_.options_, pill_.look_);
    SetWindowTextW(Window(), Label(false));
}

void TrayFlyout::Refresh() {
    std::vector<TrayIcon> next;
    for (const auto& icon : pill_.shown_.tray)
        if (!icon.hidden && icon.widget == Widget::kOther) next.push_back(icon);
    if (!std::equal(icons_.begin(), icons_.end(), next.begin(), next.end(), Same)) {
        // A client may leave while another has the keyboard. Follow the identity, not the old slot.
        if (focus_ >= 0 && focus_ < int(icons_.size())) {
            auto at =
                std::find_if(next.begin(), next.end(), [&](const TrayIcon& i) { return Same(i, icons_[focus_]); });
            focus_ = at == next.end() ? std::min(focus_, int(next.size()) - 1) : int(at - next.begin());
        }
        Retire();
        over_ = -1;
    }
    icons_ = std::move(next);
    Layout();
}

RECT TrayFlyout::Place(const Item& item) const {
    const auto& b = item.box;
    return {bounds_.left + LONG(b.x), bounds_.top + LONG(b.y), bounds_.left + LONG(b.Right()),
            bounds_.top + LONG(b.Bottom())};
}

void TrayFlyout::Layout() {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(pill_.Monitor(), &info)) return Close(false);
    monitor_ = info.rcMonitor;
    const auto& bar = pill_.Items();
    const auto more =
        std::find_if(bar.begin(), bar.end(), [](const Item& item) { return item.part == Part::kTrayMore; });
    if (more == bar.end() || icons_.empty()) {
        Close(false);
        return pill_.EndHover();
    }
    const RECT button = pill_.OnScreen(*more);
    auto px = [this](int dips) { return MulDiv(dips, pill_.Dpi(), 96); };
    const int gap = px(kGap);
    RECT room = monitor_;
    switch (pill_.At()) {
        case Edge::kBottom:
            room.bottom = button.top - gap;
            break;
        case Edge::kTop:
            room.top = button.bottom + gap;
            break;
        case Edge::kLeft:
            room.left = button.right + gap;
            break;
        case Edge::kRight:
            room.right = button.left - gap;
            break;
    }
    if (IsRectEmpty(&room)) room = monitor_;
    const int width = room.right - room.left, height = room.bottom - room.top;
    const int pad = std::min({px(kPadding), width / 6, height / 6});
    const int count = int(icons_.size()), wide = width - 2 * pad, high = height - 2 * pad;
    const int cell = std::min({px(kCell), wide, std::max(1, high * 2 / 3)});
    columns_ = std::min({kAcross, wide / cell, count});
    const int needed = (count + columns_ - 1) / columns_;
    const int nav = needed > std::min(kRows, high / cell) ? std::min(px(kNav), high - cell) : 0;
    const int rows = std::min({needed, kRows, (high - nav) / cell});
    capacity_ = rows * columns_;
    const int start = std::min(focus_ < 0 ? first_ : focus_, count - 1) / capacity_ * capacity_;
    const bool pageChanged = start != first_;
    if (pageChanged) {
        Retire();
        over_ = -1;
        first_ = start;
    }
    const int w = 2 * pad + columns_ * cell, h = 2 * pad + rows * cell + nav;
    const LONG x = std::clamp((button.left + button.right - w) / 2, room.left, room.right - w);
    const LONG y = std::clamp((button.top + button.bottom - h) / 2, room.top, room.bottom - h);
    const RECT bounds{x, y, x + w, y + h};
    if (!EqualRect(&bounds, &bounds_)) {
        tip_.Hide();
        over_ = -1;
    }
    bounds_ = bounds;
    items_.clear();
    for (int i = first_; i < std::min(count, first_ + capacity_); ++i) {
        const int n = i - first_;
        const Box box{float(pad + n % columns_ * cell), float(pad + n / columns_ * cell), float(cell), float(cell)};
        auto& icon = icons_[i];
        items_.push_back({Part::kTray, i, box,
                          icon.tip.empty() ? std::wstring(Label(false)) + L" " + std::to_wstring(i + 1) : icon.tip});
        icon.place = Place(items_.back());
        front::SetPlace(icon, icon.place);
    }
    if (nav) {
        const float yNav = float(h - pad - nav);
        items_.push_back({Part::kSign, -1, {0, yNav, float(w / 2), float(nav)}, Say(kPrevious), first_ > 0});
        items_.push_back({Part::kSign,
                          -2,
                          {float(w / 2), yNav, float(w - w / 2), float(nav)},
                          Say(kNext),
                          first_ + capacity_ < count});
    }
    if (!canvas_ || canvas_->Width() != w || canvas_->Height() != h) canvas_ = std::make_unique<Canvas>(w, h);
    Draw();
    if (!sheet_ || !sheet_->Ready()) return Close(false);
    if (tip_.Visible()) Describe(keyboard_ ? Focused() : over_);
    access::Changed(Window());
    if (pageChanged && Focused() >= 0) access::Focused(Window(), Focused());
}

void TrayFlyout::Draw() {
    Canvas& c = *canvas_;
    const auto& look = pill_.look_;
    const float scale = pill_.Scale(1), corner = scale * look.corner.card;
    const Box all{0, 0, float(c.Width()), float(c.Height())};
    c.Clear();
    c.Fill(all, corner, sheet_->HasGlass() ? look.panel : look.solid);
    c.Rim(all, corner, scale, look);
    for (int n = 0; n < int(items_.size()); ++n) {
        const auto& item = items_[n];
        const auto& b = item.box;
        if (over_ == n && item.enabled) c.Fill(b, 8 * scale, bloom::Flat(look.plane1));
        if (item.part == Part::kTray) {
            const int side = int(std::round(std::min(b.w, scale * kIcon)));
            if (const HICON icon = icons_[item.index].icon.get())
                c.Icon(icon, side, int(b.x + (b.w - side) / 2), int(b.y + (b.h - side) / 2));
            if (item.index == focus_) c.Ring(b, 8 * scale, 2 * scale, look.text);
        } else {
            c.Glyph(item.index == -1 ? L"\uE76B" : L"\uE76C", b, 12 * scale, item.enabled ? look.text : look.quiet);
        }
    }
    sheet_->Paint(c.Dc(), bounds_, monitor_, corner);
    pill_.options_.Capture(c, L".tray.bmp");
}

int TrayFlyout::Hit(POINT at) const {
    for (int n = 0; n < int(items_.size()); ++n) {
        const Box& b = items_[n].box;
        if (at.x >= b.x && at.x < b.Right() && at.y >= b.y && at.y < b.Bottom()) return n;
    }
    return -1;
}

void TrayFlyout::Turn(int step) {
    const int last = (int(icons_.size()) - 1) / capacity_;
    const int page = std::clamp(first_ / capacity_ + step, 0, last);
    if (page == first_ / capacity_) return;
    focus_ = page * capacity_;
    Layout();
    WaitForFocus();
}

void TrayFlyout::Invoke(int item) {
    tip_.Hide();
    if (item < 0 || item >= int(items_.size()) || !items_[item].enabled) return;
    const auto& button = items_[item];
    if (button.part == Part::kSign) return Turn(button.index == -1 ? -1 : 1);
    const auto& icon = icons_[button.index];
    const RECT r = icon.place;
    if (!front::SetPlace(icon, r)) return;
    Sent(icon);
    pill_.TrayInput(icon, NIN_KEYSELECT, {(r.left + r.right) / 2, (r.top + r.bottom) / 2});
}

std::wstring TrayFlyout::Identity(int item) const {
    const auto& at = items_[item];
    return at.part == Part::kTray ? TrayIdentity(icons_[at.index]) : std::to_wstring(at.index);
}

bool TrayFlyout::Focus(int item) {
    const HWND w = Window();
    if (!w || item < 0 || item >= int(items_.size()) || items_[item].part != Part::kTray) return false;
    const TrayIcon icon = icons_[items_[item].index];
    if (pill_.options_.launches && GetForegroundWindow() != w) SetForegroundWindow(w);
    if (Window() == w && GetFocus() != w) SetFocus(w);
    if (Window() != w || GetFocus() != w || (pill_.options_.launches && GetForegroundWindow() != w)) return false;
    // Messages sent meanwhile may have refreshed the icons.
    const auto at = std::find_if(icons_.begin(), icons_.end(), [&](const TrayIcon& i) { return Same(i, icon); });
    if (at == icons_.end()) return false;
    keyboard_ = true;
    FocusIcon(int(at - icons_.begin()));
    return Window() == w;
}

void TrayFlyout::FocusIcon(int icon) {
    focus_ = icon;
    if (focus_ < first_ || focus_ >= first_ + capacity_) {
        Layout();
    } else {
        Draw();
        access::Focused(Window(), Focused());
    }
    WaitForFocus();
}

void TrayFlyout::WaitForFocus() {
    if (!Window() || !keyboard_ || Focused() < 0) return;
    UINT delay = 400;
    SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &delay, 0);
    tip_.Wait(Window(), delay);
}

void TrayFlyout::Describe(int item) {
    const bool beside = menu_ && GetForegroundWindow() != Window();  // the menu of an icon, which the tip could cover
    if (beside || item < 0 || item >= int(items_.size()) || !items_[item].enabled || !pill_.there_ || !pill_.out_ ||
        pill_.Busy() || pill_.PopupHolds() || !IsWindowVisible(Window()) ||
        std::any_of(pressed_.begin(), pressed_.end(), [](const auto& id) { return !id.empty(); }))
        return tip_.Hide();
    tip_.Show(pill_, bounds_, Place(items_[item]), items_[item].name);
}

void TrayFlyout::Key(WPARAM key) {
    tip_.Hide();
    if (key == VK_ESCAPE) {
        const bool back = back_;
        Close(true, back);
        if (back) {
            for (int n = 0; n < int(pill_.items_.size()); ++n)
                if (pill_.items_[n].part == Part::kTrayMore) return pill_.FocusItem(n);
        }
        return;
    }
    keyboard_ = true;
    const int count = int(icons_.size());
    int to = focus_ < 0 ? first_ : focus_;
    switch (key) {
        case VK_HOME:
            to = 0;
            break;
        case VK_END:
            to = count - 1;
            break;
        case VK_PRIOR:
            return Turn(-1);
        case VK_NEXT:
            return Turn(1);
        case VK_TAB:
            to += GetKeyState(VK_SHIFT) < 0 ? -1 : 1;
            break;
        case VK_LEFT:
            --to;
            break;
        case VK_RIGHT:
            ++to;
            break;
        case VK_UP:
            to -= columns_;
            break;
        case VK_DOWN:
            to += columns_;
            break;
        case VK_SPACE:
        case VK_RETURN:
            return Invoke(to - first_);
        case VK_APPS:
        case VK_F10: {
            if (key == VK_F10 && GetKeyState(VK_SHIFT) >= 0) return;
            const auto& icon = icons_[to];
            Sent(icon, true);
            pill_.TrayMenu(icon, icon.place);
            return;
        }
        default:
            return;
    }
    FocusIcon(to < 0 ? count - 1 : to >= count ? 0 : to);
}

LRESULT TrayFlyout::On(UINT message, WPARAM w, LPARAM l) {
    const HWND window = Window();
    switch (message) {
        case WM_GETOBJECT:
            if (LRESULT given = access::Give(*this, w, l)) return given;
            break;
        case access::kRequest:
            access::Act(*this, w);
            return 0;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            tip_.Hide();
            wheel_ += (message == WM_MOUSEWHEEL ? -1 : 1) * GET_WHEEL_DELTA_WPARAM(w);
            Turn(wheel_ / WHEEL_DELTA);
            wheel_ %= WHEEL_DELTA;
            return 0;
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_MBUTTONDBLCLK: {
            POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const int n = Hit(at);
            const bool wasKeyboard = std::exchange(keyboard_, false);
            if (wasKeyboard || message != WM_MOUSEMOVE || (w & Tooltip::kButtons)) tip_.Hide();
            if (message == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                TrackMouseEvent(&track);
                if (std::exchange(over_, n) != n || wasKeyboard) {
                    if (n >= 0 && !(w & Tooltip::kButtons))
                        tip_.Watch(window);
                    else
                        tip_.Hide();
                    Draw();
                }
            } else if (message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP) {
                // A press counts only where this button went down, on the item that is still under the pointer.
                const std::wstring down = std::exchange(pressed_[ButtonOf(message)], {});
                if (n < 0 || down.empty() || down != Identity(n)) return 0;
            } else {
                pressed_[ButtonOf(message)] = n < 0 ? std::wstring() : Identity(n);
                down_ = true;  // it started here, wherever the pointer is at the next look
            }
            if (n < 0) return 0;
            const auto& item = items_[n];
            if (item.part == Part::kSign) {
                if (message == WM_LBUTTONUP) Invoke(n);
            } else {
                const auto& icon = icons_[item.index];
                if (ClientToScreen(window, &at) && front::SetPlace(icon, icon.place)) {
                    if (message != WM_MOUSEMOVE) Sent(icon, ButtonOf(message) == kRight);
                    pill_.TrayInput(icon, message, at);
                }
            }
            return 0;
        }
        case WM_MOUSEHOVER:
            if (!keyboard_ && over_ >= 0 && Hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}) == over_ && tip_.Hover(w))
                Describe(over_);
            return 0;
        case WM_MOUSELEAVE:
            // The button may come up outside, where this window is not told.
            if (!keyboard_) tip_.Hide();
            pressed_ = {};
            if (std::exchange(over_, -1) >= 0) Draw();
            return 0;
        case WM_TIMER:
            if (w == Tooltip::kTimer) {
                if (tip_.Due() && keyboard_ && GetFocus() == window) Describe(Focused());
            } else if (w == kWatch && (PressedOutside() || WentOn())) {
                Close(true, false, true);
            }
            return 0;
        case WM_SYSKEYDOWN:
            if (w != VK_F10 || GetKeyState(VK_SHIFT) >= 0) break;
            [[fallthrough]];
        case WM_KEYDOWN:
            if (!Pill::RepeatActivation(w, l)) Key(w);
            return 0;
        case WM_CAPTURECHANGED:
        case WM_DPICHANGED:
            tip_.Hide();
            break;
        case WM_ACTIVATE:
            if (LOWORD(w) != WA_INACTIVE) break;
            // The icons stay beside the menu of one of them.
            if (!menu_) Close(true, false, true);
            return 0;
        case WM_KILLFOCUS:
            // Activating a new popup can focus it twice. The second focus names this same HWND.
            if (HWND(w) == window) return 0;
            // No window named: the keyboard went to another program, as when that one is activated.
            if (w || !menu_) Close(true, false, !w);
            return 0;
        case WM_CANCELMODE:
        case WM_CLOSE:
            Close();
            return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

LRESULT CALLBACK TrayFlyout::Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<TrayFlyout*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self && self->Window() == window ? self->On(message, w, l) : DefWindowProcW(window, message, w, l);
}

}  // namespace own
