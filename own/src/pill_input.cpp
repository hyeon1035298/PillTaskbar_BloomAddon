// SPDX-License-Identifier: GPL-3.0-only
#include "pill_detail.h"

#include <utility>
#include <windowsx.h>

#include "access.h"
#include "chat_request.h"
#include "edit_link.h"
#include "fullscreen.h"
#include "guard.h"
#include "popups.h"
#include "preview.h"
#include "reveal.h"
#include "settings.h"
#include "volume_wheel.h"
#include "windows_bar.h"
#include "names.h"

namespace own {

using namespace pill_detail;

int Pill::ItemAt(POINT at) const {
    if (!sheet_->Contains(at)) return -1;
    const POINT source = sheet_->Source();
    at.x += source.x;
    at.y += source.y;
    for (int i = pages_.First(page_); i < pages_.End(page_); ++i) {
        const Box& b = items_[i].box;
        if (float(at.x) >= b.x && float(at.x) < b.Right() && float(at.y) >= b.y && float(at.y) < b.Bottom()) return i;
        // The gaps between visible accounts belong to the same usage control.
        if (items_[i].part == Part::kUsage && i + 1 < pages_.End(page_) && items_[i + 1].part == Part::kUsage) {
            const Box& next = items_[i + 1].box;
            if (Side() ? at.y >= b.Bottom() && at.y < next.y : at.x >= b.Right() && at.x < next.x) return i;
        }
    }
    return -1;
}

std::wstring Pill::Identity(int number) const {
    const auto& item = Items()[number];
    if (item.index < 0) return {};
    switch (item.part) {
        case Part::kApp:
            return shown_.buttons[item.index].app.id;
        case Part::kTray:
            return TrayIdentity(shown_.tray[item.index]);
        case Part::kUsage:
            return shown_.meters[item.index].id;
        case Part::kSign:
            return std::to_wstring(int(shown_.signs[item.index].kind));
        case Part::kSearch:
        case Part::kTaskView:
        case Part::kWidgets:
            return std::to_wstring(buttonGeneration_);
        case Part::kCall:
        case Part::kMic:
            return std::to_wstring(shown_.call.start);
        default:
            return {};
    }
}

bool Pill::Focus(int item) {
    // Invoke may ask for focus first. Do not steal activation from the app being
    // toggled or dismiss its tray before that invocation reaches the UI thread.
    if (!there_ || editing_ != edit::View::kEnd || GetFocus() != Window() || item < 0 || item >= int(Items().size()) ||
        !Items()[item].enabled)
        return false;
    const int slot = pages_.Slot(page_, item);
    if (slot < 0) return false;
    FocusItem(slot);
    return Focused() == item;
}

bool Pill::CanInvoke() const {
    // A pending accessibility request can outlive the last visible frame or arrive in the editor.
    return there_ && editing_ == edit::View::kEnd && (out_ || IsWindowVisible(Window()));
}

void Pill::Invoke(int number) {
    if (number < 0) return;
    if (number >= int(Items().size())) return;
    const int slot = pages_.Slot(page_, number);
    if (slot >= 0) return InvokeSlot(slot);
    if (CanInvoke()) Turn(number == 0 ? -1 : 1);
}

void Pill::InvokeSlot(int number, bool pointer, WPARAM keys, const launcher::BloomPress* start) {
    if (!CanInvoke() || number < pages_.First(page_) || number >= pages_.End(page_)) return;
    const Item item = items_[number];
    // The press ended every page on its way, so one on its way at the release was asked for by Bloom in between.
    if (pointer && item.part != Part::kApp && OpeningPage(item.part)) return;
    if (!pointer && item.part != Part::kTray && item.part != Part::kApp) BeginPress();
    CancelSign();
    if (item.part != Part::kApp) CancelOpeningMenu();
    WatchPreview(false);
    preview::Dismiss(monitor_);
    if (item.part != Part::kTrayMore) tray_.Close();
    // The press took back a page that was still opening, so its release opens nothing.
    const bool closes = item.part != Part::kApp && std::exchange(takenBack_, Part::kApp) == item.part;
    const auto openPage = [&](pages::Page page, RECT button, const std::wstring& what) {
        return closes ? 0 : pages::Open(Window(), options_, page, edge_, button, what, {});
    };
    switch (item.part) {
        case Part::kTrayMore: {
            // A visible slice can still receive a press while sliding away.
            const bool opening = !tray_.Window();
            if (opening) Reveal(true);
            tray_.Toggle(number == focused_);
            if (opening && !tray_.Window()) EndHover();
            break;
        }
        case Part::kStart:
            if (!options_.launches) break;
            if (options_.start == StartButton::kBloom)
                pendingStart_.Request(Window(), start);
            else
                launcher::ShowStart();
            break;
        case Part::kSearch:
        case Part::kTaskView:
        case Part::kWidgets: {
            if (!options_.launches || !out_ || sliding_ || Busy() || guard::Stopping() ||
                (item.part == Part::kSearch && options_.hideSearch))
                break;
            using launcher::Action;
            const auto action = item.part == Part::kSearch     ? Action::kSearch
                                : item.part == Part::kTaskView ? Action::kTaskView
                                                               : Action::kWidgets;
            signPress_ = std::make_shared<launcher::SignPress>();
            signPress_->buttons = std::make_shared<shell_slots::Buttons>(buttons_);
            launcher::Shell(action, monitor_, Window(), 0, signPress_);
            break;
        }
        case Part::kDesktop:
            if (options_.launches && out_ && !sliding_ && !Busy())
                launcher::Shell(launcher::Action::kDesktop, monitor_, Window());
            break;
        case Part::kTray: {
            const RECT r = OnScreen(item);
            const POINT middle{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
            const auto& icon = shown_.tray[item.index];
            if (!front::SetPlace(icon, r)) return;
            TrayInput(icon, NIN_KEYSELECT, middle);
            break;
        }
        case Part::kApp:
            return InvokeApp(number, pointer, keys);
        case Part::kUsage:
            ExpectPage(openPage(pages::Page::kUsage, UsageAnchor(), {}), item.part);
            break;
        case Part::kSign:
        case Part::kClock:
            SignAction(number, false, pointer);
            break;
        case Part::kSong: {
            if (!options_.launches || !shown_.song.there) break;
            RECT button = OnScreen(item);
            // The anchor spans the whole widget, including its three hover keys.
            if (song_.key > 0) button.right = button.left + LONG(std::lround(song_.wide));
            ExpectPage(openPage(pages::Page::kSong, button, {}), item.part);
            break;
        }
        case Part::kSongKey:
            if (item.enabled) media::Send(song_cell::kCommands[item.index]);
            break;
        case Part::kCall: {
            if (!options_.launches || !shown_.call.start || !shown_.call.use) break;
            auto ticket = calls::Ticket::For(shown_.call);
            if (!ticket.key) break;
            RECT button = OnScreen(item);
            if (number + 1 < pages_.End(page_)) {
                const RECT mic = OnScreen(items_[number + 1]);
                UnionRect(&button, &button, &mic);
            }
            ticket.pid = openPage(pages::Page::kCall, button, ticket.Encode());
            callPage_ = ticket;
            ExpectPage(ticket.pid, item.part);
            break;
        }
        case Part::kMic:
            if (options_.launches && item.enabled) calls::Mute(shown_.call.start, !shown_.call.muted);
            break;
    }
}

void Pill::CancelSign() {
    if (signPress_) signPress_->pending = false;
    signPress_.reset();
}

void Pill::SignAction(int number, bool menu, bool pointer) {
    if (!options_.launches || !CanInvoke()) return;
    const auto& item = items_[number];
    const bool clock = item.part == Part::kClock;
    const auto kind = clock ? system_signs::Kind::kBell : shown_.signs[item.index].kind;
    using launcher::Action;
    const Action action = !menu ? Action::kSystem : clock ? Action::kClockMenu : Action::kSystemMenu;
    CancelSign();
    signPress_ = std::make_shared<launcher::SignPress>();
    // Only a pointer click asks Bloom first. Keyboard activation opens Windows' own panel.
    if (!menu && pointer && system_signs::Quick(kind)) {
        signPress_->cells = QuickCells();
        signPress_->pressed = pressed_;
    }
    launcher::Shell(action, monitor_, Window(), UINT_PTR(kind), signPress_);
}

RECT Pill::QuickCells() const {
    RECT all{};
    for (int i = pages_.First(page_); i < pages_.End(page_); i++) {
        const Item& item = items_[i];
        if (item.part != Part::kSign || !system_signs::Quick(shown_.signs[item.index].kind)) continue;
        const RECT cell = OnScreen(item);
        UnionRect(&all, &all, &cell);
    }
    return all;
}

void Pill::Press(UINT message, POINT at, WPARAM keys) {
    const DWORD tick = message == WM_MOUSEMOVE ? 0 : GetTickCount();
    keys &= MK_CONTROL | MK_SHIFT;
    if (message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK || message == WM_RBUTTONUP) {
        // Blank space is a target only on the painted pill, never in its transparent corners.
        const POINT source = sheet_->Source();
        const int x = at.x + source.x, y = at.y + source.y;
        if (!picture_ || !sheet_->Contains(at) || x < 0 || y < 0 || x >= picture_->Paper().Width() ||
            y >= picture_->Paper().Height() || !(picture_->Paper().Pixels()[y * picture_->Paper().Width() + x] >> 24)) {
            click_ = {};
            return;
        }
    }
    if (message != WM_MOUSEMOVE) {
        WatchPreview(false);
        preview::Dismiss();
    }
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_RBUTTONDOWN ||
        message == WM_RBUTTONDBLCLK || message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK) {
        const int hit = ItemAt(at);
        const bool opening = menu_.ticket && !menu_.presented;
        if (opening && message == WM_RBUTTONDOWN && !(menu_.flags & app_menu::kFolder)) {
            const auto* app = AppAt(hit);
            if (app && app->app.id == menu_.id && OpeningPage(Part::kApp)) {
                if (app->app.folder) folderPress_.Repeated();
                click_ = {};
                return;
            }
        }
        // The widget handles its own toggle. Closing it first would eat a second press.
        if (hit < 0 || items_[hit].part != Part::kTray)
            BeginPress();
        else if (opening)
            CancelOpeningMenu();
    }
    if (tray_.Window() && message != WM_MOUSEMOVE) {
        const int hit = ItemAt(at);
        if (hit < 0 || items_[hit].part != Part::kTrayMore) tray_.Close();
    }
    const int step = TurnAt(at);
    launcher::BloomPress start;
    // App drags own capture. All other releases must finish the same physical
    // button on the same target, even when a tray or app refresh moved the cells.
    if (message != WM_MOUSEMOVE) {
        const int slot = ItemAt(at);
        const auto identity = [&]() -> std::wstring {
            if (slot < 0) return {};
            const Item& item = items_[slot];
            if (item.part == Part::kSign && system_signs::Quick(shown_.signs[item.index].kind) &&
                (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_LBUTTONUP))
                return L"quick";
            auto id = Identity(pages_.VisibleIndex(page_, slot));
            return std::to_wstring(int(item.part)) + L":" + (id.empty() ? std::to_wstring(item.index) : id);
        };
        const bool up = message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP;
        if (!up) {
            const UINT release = (message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK)   ? WM_RBUTTONUP
                                 : (message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK) ? WM_MBUTTONUP
                                                                                              : WM_LBUTTONUP;
            click_ = {release, step, slot, identity()};
            click_.down = at;
            click_.keys = keys;
            if (release == WM_LBUTTONUP && slot >= 0 && items_[slot].part == Part::kStart && options_.launches &&
                options_.start == StartButton::kBloom)
                click_.bloom = launcher::BloomPress::Read();
            pressed_ = tick;
        } else {
            released_ = tick;
            auto down = std::exchange(click_, {});
            keys |= down.keys;
            if (press_.from < 0 && (down.release != message || down.turn != step ||
                                    (down.slot != slot && down.identity != L"quick") || down.identity != identity()))
                return;
            if (message == WM_MBUTTONUP && AppAt(slot) && PastDrag(down.down, at)) return;
            start = down.bloom;
        }
    }
    if (AppPointer(message, at, keys)) return;
    if (step) {
        if (message == WM_LBUTTONUP) Turn(step);
        return;
    }
    const int number = ItemAt(at);
    if (message == WM_RBUTTONUP && options_.launches && CanInvoke() && out_ && !sliding_ && !Busy()) {
        if (number >= 0 && items_[number].part == Part::kStart)
            return launcher::Shell(launcher::Action::kStartMenu, monitor_, Window());
        if (number < 0 && sheet_->Contains(at)) return launcher::Shell(launcher::Action::kBarMenu, monitor_, Window());
    }
    if (number < 0) return;
    const Item& item = items_[number];
    if (item.part == Part::kTray) {
        ClientToScreen(Window(), &at);
        const auto& icon = shown_.tray[item.index];
        if (message != WM_MOUSEMOVE && !front::SetPlace(icon, OnScreen(item))) return;
        TrayInput(icon, message, at);
        return;
    }
    if (message == WM_LBUTTONUP) return InvokeSlot(number, true, keys, &start);
    if (message == WM_RBUTTONUP && (item.part == Part::kSign || item.part == Part::kClock))
        return SignAction(number, true, true);
    if (message == WM_RBUTTONUP && item.part == Part::kUsage && CanInvoke() && shown_.flipUsage)
        return shown_.flipUsage();
    if (item.part != Part::kApp) return;
    if (message == WM_MBUTTONUP && CanInvoke() && out_ && !Busy()) return InvokeApp(number, true, keys | MK_MBUTTON);
    if (message == WM_RBUTTONUP) {
        AppMenu(number, false);
    }
}

// Only the first live picture waits for system hover. Text tips still wait for a resting pointer.
void Pill::WatchPreview(bool watch) {
    if (!watch) return tip_.Hide();
    if (const auto* app = AppAt(over_); app && !app->windows.empty() && preview::Warm(monitor_)) {
        tip_.Hide();
        return Preview(over_);
    }
    tip_.Watch(Window());
}

void Pill::PauseHover() {
    WatchPreview(false);
    KillTimer(Window(), kLeaveTimer);
    preview::Dismiss(monitor_);
    over_ = -1;
    overTurn_ = 0;
}

void Pill::CheckLeave() {
    if (options_.hides && out_ && !frontHeld_)
        SetTimer(Window(), kLeaveTimer, reveal::Delay(edge_, false, options_.hideDelay), nullptr);
}

void Pill::EndHover() {
    if (!options_.hides || Busy() || focused_ >= 0) return;
    POINT cursor;
    if (!GetCursorPos(&cursor) || !PtInRect(&place_, cursor)) CheckLeave();
}

void Pill::Describe(const Item& item) {
    if (tray_.Window() || folderLookup_ || PopupHolds() || preview::Warm(monitor_) ||
        (item.part == Part::kApp && !shown_.buttons[item.index].windows.empty()))
        return tip_.Hide();
    const auto& text = item.part == Part::kUsage ? shown_.meters[item.index].tip : item.name;
    tip_.Show(*this, place_, OnScreen(item), text.empty() ? item.name : text);
}

void Pill::Preview(int number) {
    if (!CanInvoke() || !out_ || Busy() || click_.release || number < pages_.First(page_) ||
        number >= pages_.End(page_) || tray_.Window() || folderLookup_ || PopupHolds() || !IsWindowVisible(Window()))
        return;
    const auto* app = AppAt(number);
    if (!app || app->windows.empty()) {
        // A preview can still be fading out at the end of the next button's system hover time.
        if (sliding_ || preview::Warm(monitor_)) return tip_.Wait(Window(), kPopupCheckMs);
        return Describe(items_[number]);
    }
    const Button& button = *app;
    std::vector<preview::Shown> windows;
    for (size_t i = 0; i < button.windows.size(); i++)
        if (windows_list::Current(button.windows[i]))
            windows.push_back({button.windows[i], button.badges[i].buttons, button.badges[i].thumbnail});
    preview::Open(options_, monitor_, edge_, OnScreen(items_[number]), std::move(windows), button.app.id);
}

void Pill::TakeKeyboard() {
    if (editing_ != edit::View::kEnd) return;
    tray_.Close();
    Reveal(true);
    SetWindowLongPtrW(Window(), GWL_EXSTYLE, GetWindowLongPtrW(Window(), GWL_EXSTYLE) & ~WS_EX_NOACTIVATE);
    SetForegroundWindow(Window());
    SetFocus(Window());
    const int first = pages_.First(page_);
    int target = first;
    while (target < pages_.End(page_) &&
           (items_[target].part == Part::kStart || items_[target].part == Part::kSearch ||
            items_[target].part == Part::kTaskView || items_[target].part == Part::kWidgets))
        ++target;
    FocusItem(target < pages_.End(page_) && AppAt(target) ? target : first);
}

LRESULT Pill::On(UINT message, WPARAM w, LPARAM l) {
    const HWND window = Window();
    if (message >= 0xC000 && message == launcher::PressMessage()) return pendingStart_.Confirm(HWND(w), l);
    if (auto reply = edit::Receive(*this, message, w, l)) return *reply;
    if (message == WM_COPYDATA) {
        const auto* packet = reinterpret_cast<const COPYDATASTRUCT*>(l);
        if (!packet || packet->cbData || !options_.launches || !options_.usage || !there_ || Busy() ||
            editing_ != edit::View::kEnd || guard::Stopping() || !chat_request::Confirm(window, HWND(w), packet))
            return 0;
        return ShowUsage();
    }
    if (editing_ != edit::View::kEnd) {
        // A reveal frame or a pointer event may already be queued when the editor takes the surface.
        if (message == kMsgIsland) return 0;
        if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) return 0;
        if (message == WM_TIMER && (w == kLeaveTimer || w == kShowTimer || w == kMissedTimer)) {
            KillTimer(window, w);
            return 0;
        }
        if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || message == WM_MOUSELEAVE) return 0;
    }
    switch (message) {
        case launcher::kSearchReady: {
            // The message carries no pointer or visibility decision. Only the completed worker owns those.
            if (!probe_ || !w || w != searchTicket_ || probe_->pending || guard::Stopping()) return 0;
            auto probe = std::exchange(probe_, {});
            const auto settings = shell_slots::Settings::Read(options_.hideSearch);
            shell_slots::Buttons next{settings};
            if (GetTickCount64() < probe->until && probe->buttons->settings == settings &&
                probe->buttons->Here(monitor_))
                next = std::move(*probe->buttons);
            if (!next.Missing()) KillTimer(window, kButtonsTimer);
            if (!buttons_.Any() && !next.Any()) {
                buttons_ = std::move(next);
            } else if (buttons_ != next) {
                if (signPress_ && signPress_->buttons) CancelSign();
                buttonGeneration_ = w;
                buttons_ = std::move(next);
                click_ = {};
                Show(shown_);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            tip_.Hide();
            if (Busy() || editing_ != edit::View::kEnd) break;
            const POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            POINT local = screen;
            if (!ScreenToClient(window, &local)) break;
            RECT client;
            if (!GetClientRect(window, &client) || !PtInRect(&client, local)) break;
            const int number = ItemAt(local);
            const int delta = GET_WHEEL_DELTA_WPARAM(w);
            if (message == WM_MOUSEWHEEL && number >= 0 && items_[number].part == Part::kSign &&
                shown_.signs[items_[number].index].kind == system_signs::Kind::kVolume) {
                wheel_ = 0;
                POINT cursor{};
                if (options_.launches && CanInvoke() && out_ && !sliding_ && GetCursorPos(&cursor) &&
                    ScreenToClient(window, &cursor) && ItemAt(cursor) == number) {
                    const auto now = GetTickCount64();
                    if (now - volumeAt_ > system_signs::WheelSteps::kExpiryMs || volumeDelta_ * delta < 0)
                        volumeDelta_ = 0;
                    volumeAt_ = now;
                    volumeDelta_ += delta;
                    system_signs::StepVolume(volumeDelta_ / WHEEL_DELTA);
                    volumeDelta_ %= WHEEL_DELTA;
                } else {
                    volumeDelta_ = 0;
                }
                return 0;
            }
            volumeDelta_ = 0;
            if (message == WM_MOUSEWHEEL && number >= 0 && items_[number].part == Part::kTray) {
                const auto& item = items_[number];
                const auto& icon = shown_.tray[item.index];
                if (icon.widget == Widget::kBrightness) front::SetPlace(icon, OnScreen(item));
                if (front::Wheel(icon, delta, screen)) {
                    wheel_ = 0;
                    return 0;
                }
            }
            if (pages_.Last()) {
                wheel_ += message == WM_MOUSEWHEEL ? -delta : delta;
                Turn(wheel_ / WHEEL_DELTA);
                wheel_ %= WHEEL_DELTA;
                return 0;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (press_.from >= 0) {
                TrackApp(at);
                DragAt(press_.dragging ? &at : nullptr);
                return 0;
            }
            if (fileOver_) return 0;
            if (click_.release == WM_MBUTTONUP && AppAt(click_.slot) && PastDrag(click_.down, at)) click_ = {};
            KillTimer(window, kLeaveTimer);
            if (!tracking_) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                tracking_ = TrackMouseEvent(&track);
            }
            const int turn = TurnAt(at);
            if (int now = ItemAt(at); now != over_ || turn != overTurn_) {
                over_ = now;
                overTurn_ = turn;
                Draw();
                if (preview::Window(monitor_)) preview::Leave();
                WatchPreview(now >= 0 && !(w & Tooltip::kButtons) && !click_.release && !tray_.Window() &&
                             !folderLookup_ && !PopupHolds());
            } else if (w & Tooltip::kButtons) {
                tip_.Hide();
            }
            if (over_ >= 0 && items_[over_].part == Part::kTray) Press(message, at);
            return 0;
        }
        case WM_MOUSEHOVER:
            if (over_ >= 0 && ItemAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}) == over_ && tip_.Hover(w)) Preview(over_);
            return 0;
        case WM_MOUSELEAVE:
            volumeDelta_ = 0;
            tracking_ = false;
            tip_.Hide();
            if (press_.from < 0) click_ = {};
            if (Busy()) return 0;
            over_ = -1;
            overTurn_ = 0;
            if (preview::Window(monitor_)) preview::Leave();
            Draw();
            if (options_.hides && !tray_.Window()) CheckLeave();
            return 0;
        case WM_TIMER:
            if (w == kButtonsTimer) {
                KillTimer(window, w);
                CheckButtons(options_.hideSearch, false);
            } else if (w == Tooltip::kTimer) {
                if (tip_.Due()) Preview(over_);
            } else if (w == kAppLightTimer) {
                KillTimer(window, w);
                Draw();
            } else if (w == kDragTimer) {
                CheckDrag();
            } else if (w == kTurnTimer) {
                if (!CanDragTurn(dragTurn_))
                    DragAt(nullptr);
                else
                    Turn(dragTurn_);
            } else if (w == kFileTimer) {
                ActivateFileTarget();
            } else if (w == kReceiveTimer) {
                Receive({});
                if (press_.from < 0) Aim(nullptr, {});
            } else if (w == kPopupTimer) {
                if (!there_ || editing_ != edit::View::kEnd) {
                    if (PopupHolds())
                        DismissPopups();
                    else
                        KillTimer(window, kPopupTimer);
                } else if (!PopupHolds()) {
                    KillTimer(window, kPopupTimer);
                    EndHover();
                }
            } else if (w == kShowTimer) {
                if (!showPending_) return 0;
                CancelShow();
                if (!island_ || !island_->There() || (!island_->Dragging() && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)))
                    ComeOut();
            } else if (w == kSongTimer) {
                Draw();
            } else if (w == kProgressTimer) {
                ProgressMoves();
                Draw();
            } else if (w == kMissedTimer) {
                KillTimer(window, kMissedTimer);
                // Over the pill it leaves with WM_MOUSELEAVE. Where the pointer is unknown (the lock screen) the pill
                // stays.
                POINT at;
                if (GetCursorPos(&at) && !PtInRect(&place_, at) && focused_ < 0) CheckLeave();
            } else if (w == kLeaveTimer && !Busy() && !flashing_ && focused_ < 0 && !preview::Window(monitor_) &&
                       !tray_.Window() && !PointerHolds()) {
                Reveal(false);  // else the timer comes again
            }
            return 0;
        case kMsgFrame:
            return sliding_ && Slide();
        case kMsgIsland:
            if (w == kIslandLeft)
                CancelShow();
            else if (w == kIslandPressed)
                ComeOut();
            else if (!options_.islandClick && island_ && !island_->Dragging() &&
                     !(GetAsyncKeyState(VK_CONTROL) & 0x8000))
                PointerAtEdge(int(l));
            return 0;
        case kMsgRoom:
            if (w == ABN_FULLSCREENAPP) fullscreen::Changed();
            if (w == ABN_POSCHANGED && room_) room_->Settle();
            if (w == ABN_STATECHANGE || w == ABN_POSCHANGED) windows_bar::Changed();
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
        case WM_MBUTTONUP:
            Press(message, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}, w);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_CANCELMODE:
        case WM_CAPTURECHANGED:
        case WM_DPICHANGED:
            if (message == WM_DPICHANGED) windows_bar::Changed(true);
            tip_.Hide();
            click_ = {};
            if (message != WM_CAPTURECHANGED) tray_.Close();
            CancelApp();
            DragAt(nullptr);
            if (fileOver_ && message != WM_CAPTURECHANGED) FileAt(nullptr);
            break;
        case app_menu::kCurrent:
            if (editing_ != edit::View::kEnd || guard::Stopping() ||
                !menu_.Owns(HWND(w), UINT_PTR(l), shown_.pinGeneration) ||
                ((menu_.flags & app_menu::kLaunch) && !MenuTarget(menu_)))
                return 0;
            if (menu_.presented) return menu_.presented == HWND(w);
            if (!there_ || !out_ || GetTickCount64() >= comingUntil_ || comingPage_ != menu_.pagePid ||
                AppItem(menu_.id) < 0)
                return 0;
            menu_.presented = HWND(w);
            return 1;
        case folder_windows::kQuery: {
            if (!l || UINT_PTR(l) != menu_.ticket || !(menu_.flags & (app_menu::kFolder | app_menu::kFolderMenu)))
                return 0;
            DWORD process = 0;
            if (w) GetWindowThreadProcessId(HWND(w), &process);
            const UINT_PTR result = folderWindows_.Query(HWND(w), process);
            // The folder view can outlive a shell notification, even when the new window has the same PID.
            if (w && result && !windows_list::Current({.handle = HWND(w), .process = process, .arrival = result / 2}))
                return 0;
            return result;
        }
        case calls::kMic: {
            DWORD pid = 0;
            const DWORD thread = GetWindowThreadProcessId(HWND(w), &pid);
            if (options_.launches && CanInvoke() && thread && callPage_.Accept(uint64_t(l), pid, shown_.call) &&
                popups::VisitOpen(popups::kPage, monitor_, thread,
                                  [w](HWND strip, HMONITOR) { return strip == HWND(w); }))
                calls::Mute(shown_.call.start, (l & 1) != 0);
            return 0;
        }
        case app_menu::kOpened:
            if (menu_.ticket == w && menu_.presented)
                folderPress_.Finish(L"shown", DWORD(l), folder_timing::Timing::Read(menu_.presented));
            return 0;
        case app_menu::kFolderReady:
            FolderReady();
            return 0;
        case app_menu::kCarried:
            return LRESULT(Carried(folder_drag::Held::Read(w), UINT_PTR(l)));
        case app_menu::kDrop:
        case app_menu::kReorder:
            MoveFromFolder(message, w, UINT_PTR(l));
            return 0;
        case app_menu::kCommand:
            MenuCommand(app_menu::Command(w), UINT_PTR(l));
            if (focused_ >= 0 && pages_.Last()) FocusItem(focused_);
            return 0;
        case WM_SYSKEYDOWN:
            if (w == VK_F10 && GetKeyState(VK_SHIFT) < 0 && AppKey(w, l)) return 0;
            break;
        case WM_KEYDOWN: {
            tip_.Hide();
            if (fileOver_ || RepeatActivation(w, l)) return 0;
            if (tray_.Window()) return SendMessageW(tray_.Window(), message, w, l);
            if (AppKey(w, l)) return 0;
            const int count = int(items_.size());
            int step = 0;
            if (w == VK_RIGHT || w == VK_DOWN || (w == VK_TAB && GetKeyState(VK_SHIFT) >= 0)) step = 1;
            if (w == VK_LEFT || w == VK_UP || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0)) step = -1;
            if (step && count) FocusItem(focused_ < 0 ? (step < 0 ? count - 1 : 0) : (focused_ + step + count) % count);
            if (w == VK_HOME) FocusItem(0);
            if (w == VK_END) FocusItem(count - 1);
            if (w == VK_PRIOR && page_ > 0) FocusItem(pages_.End(page_ - 1) - 1);
            if (w == VK_NEXT && page_ < pages_.Last()) FocusItem(pages_.First(page_ + 1));
            if (w == VK_RETURN || w == VK_SPACE) InvokeSlot(focused_);
            return 0;
        }
        case WM_KILLFOCUS:
            tip_.Hide();
            CancelApp();
            focused_ = -1;
            if (!tray_.Window()) CheckLeave();
            SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
            Draw();
            return 0;
        case access::kRequest:
            access::Act(*this, w);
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
