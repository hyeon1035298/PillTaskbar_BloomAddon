// SPDX-License-Identifier: GPL-3.0-only
#include "pill_detail.h"

#include <utility>
#include <dwmapi.h>
#include <windowsx.h>

#include "autohide_rules.h"
#include "chat_request.h"
#include "bloom_motion.h"
#include "island_motion.h"
#include "guard.h"
#include "edit_link.h"
#include "popups.h"
#include "preview.h"
#include "reveal.h"
#include "names.h"

namespace own {

using namespace pill_detail;

namespace {
// Asks a pill for its next step at every frame Windows composes, and ends with the slide: a pill at rest has no thread
// and no timer.
DWORD WINAPI Frames(void* window) {
    constexpr UINT kAnswerMs = 200;
    for (DWORD_PTR on = TRUE; on;) {
        if (FAILED(DwmFlush())) Sleep(kFrameMs);
        DWORD owner = 0;
        if (!GetWindowThreadProcessId(HWND(window), &owner) || owner != GetCurrentProcessId()) break;
        // The shell can hold the dispatch thread longer than a frame. Keep its clock alive until Slide settles.
        if (!SendMessageTimeoutW(HWND(window), kMsgFrame, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, kAnswerMs, &on))
            on = TRUE;
    }
    return 0;
}
}  // namespace

// The host and widget UI threads can finish opening after the pointer has left the bar.
// Poll only during this hand-off or while a panel is actually published.
void Pill::ExpectPopup(bool coming, DWORD page, HWND widget) {
    if (!there_ || editing_ != edit::View::kEnd) return;
    if (!page || page != comingPage_) CancelUsage();
    comingProcess_.Reset();
    WatchPreview(false);
    preview::Dismiss(monitor_);
    comingUntil_ = coming ? GetTickCount64() + (widget ? popups::kComingHoldMs : popups::kPageOpenMs) : 0;
    comingPage_ = page;
    comingWidget_ = widget;
    comingPart_ = Part::kApp;
    if (options_.hides) {
        KillTimer(Window(), kLeaveTimer);
        Reveal(true);
    }
    SetTimer(Window(), kPopupTimer, kPopupCheckMs, nullptr);
}

// A folder lookup and the launch of a menu both outlive the mouse message. Retire
// them together; an action already selected (e.g. a file picker) has a different lifetime.
void Pill::CancelOpeningMenu(PCWSTR reason) {
    folderPress_.Finish(reason);
    if (!menu_.ticket || menu_.presented) return;
    folderLookup_.reset();
    menu_ = {};
    if (comingPart_ == Part::kApp && !comingWidget_) {
        comingUntil_ = 0;
        comingPage_ = 0;
    }
}

// A keyboard or accessibility invocation has no button-down message. Capture
// the current page before dismissing it so its own button stays a toggle.
void Pill::BeginPress() {
    const bool folder = (menu_.flags & app_menu::kFolder) &&
                        (OpeningPage(Part::kApp) || (menu_.presented && popups::Stays(menu_.presented)));
    turnedOff_ = folder ? menu_.id : std::wstring();
    // The other pages have no strip that says they are open until they show, so such a one counts as open here.
    takenBack_ = OpeningPage(comingPart_) ? comingPart_ : Part::kApp;
    pages::Pressed();
    DismissPopups();
}

void Pill::TrayInput(const TrayIcon& icon, UINT message, POINT at) {
    const HWND widget = icon.widget == Widget::kOther ? nullptr : icon.owner;
    if (message == NIN_KEYSELECT) {
        DismissPopups(widget);
        return front::KeySelect(icon, at);
    }
    // A widget owns its left-button toggle. Keep it until the release sends NIN_SELECT.
    if (message == WM_LBUTTONUP && widget)
        DismissPopups(widget);
    else if (message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK)
        DismissPopups(widget, false);
    else if (message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK ||
             (!widget && (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)))
        DismissPopups();
    front::Click(icon, message, at);
}

void Pill::TrayMenu(const TrayIcon& icon, RECT place) {
    if (!front::SetPlace(icon, place)) return;
    const POINT at{(place.left + place.right) / 2, (place.top + place.bottom) / 2};
    TrayInput(icon, WM_RBUTTONDOWN, at);
    TrayInput(icon, WM_RBUTTONUP, at);
}

void Pill::DismissPopups(HWND widget, bool selecting) {
    CancelSign();
    HWND showing = nullptr;
    if (OpeningPage(comingPart_)) showing = comingPart_ == Part::kApp ? menu_.presented : popups::StripOf(comingPage_);
    RemovePropW(Window(), popups::kTicket);
    if (comingWidget_ && (!selecting || comingWidget_ != widget)) popups::CancelWidget(comingWidget_, monitor_);
    comingWidget_ = nullptr;
    CancelUsage();
    if (showing) popups::TakeBack(showing);
    CancelOpeningMenu();
    comingProcess_.Reset();
    comingUntil_ = 0;
    const bool kept = popups::Close(monitor_, widget);
    // A context press can update an open widget, but does not request a new panel.
    if (kept || (selecting && widget)) return ExpectPopup(!kept, 0, widget);
    KillTimer(Window(), kPopupTimer);
}

void Pill::ExpectPage(DWORD pid, Part part) {
    if (part != Part::kApp || !pid) CancelOpeningMenu(pid ? L"replaced" : L"start-failed");
    ExpectPopup(pid != 0, pid);
    if (options_.launches) pages::Prepare(options_.data, GetDpiForWindow(Window()));
    comingPart_ = part;
    if (pid) {
        comingProcess_.Reset(OpenProcess(SYNCHRONIZE, FALSE, pid));
        if (!comingProcess_) {
            CancelOpeningMenu(L"exited");
            comingUntil_ = 0;
        }
    }
}

void Pill::CancelUsage() {
    if (!usageReady_ && comingPart_ != Part::kUsage) return;
    RemovePropW(Window(), chat_request::kRevealed);
    if (usageReady_) SetEvent(usageReady_.get());  // wake a helper even when no frame will follow
    usageReady_.Reset();
    comingProcess_.Reset();
    comingUntil_ = 0;
}

void Pill::ReleaseUsage() {
    if (GetPropW(Window(), chat_request::kRevealed)) return;
    if (there_ && out_ && !guard::Stopping() && editing_ == edit::View::kEnd && GetTickCount64() < comingUntil_) {
        if (!IsWindowVisible(Window()) && sliding_) return;
        // The request already carries the resting button, not the clipped window of a slide.
        // A changed number can resize the meter between the notification and the first visible frame.
        for (int i = pages_.First(page_); i < pages_.End(page_); ++i) {
            if (items_[i].part != Part::kUsage) continue;
            if (IsWindowVisible(Window()) &&
                SetPropW(Window(), chat_request::kRevealed, HANDLE(UINT_PTR(comingPage_))) &&
                SetEvent(usageReady_.get())) {
                comingUntil_ = GetTickCount64() + popups::kPageOpenMs;
                return;
            }
            break;
        }
    }
    CancelUsage();
}

RECT Pill::UsageAnchor() const {
    RECT group{};
    for (int i = pages_.First(page_); i < pages_.End(page_); ++i) {
        if (items_[i].part != Part::kUsage) continue;
        const RECT cell = OnScreen(items_[i]);
        UnionRect(&group, &group, &cell);
    }
    return group;
}

DWORD Pill::ShowUsage() {
    tray_.Close();
    if (OpeningPage(Part::kUsage)) return comingPage_;
    if (comingWidget_) DismissPopups();
    for (int i = 0; i < int(items_.size()); ++i) {
        if (items_[i].part != Part::kUsage) continue;
        if (pages_.PageOf(i) != page_) GoTo(pages_.PageOf(i), -1);
        if (options_.hides) ComeOut();
        // Bloom needs the real PID synchronously. The helper waits for the reveal before publishing its strip.
        static ULONGLONG next = 0;
        const auto ticket = std::to_wstring(++next);
        const auto event = chat_request::RevealEvent(GetCurrentProcessId(), ticket);
        host::Handle ready(CreateEventW(nullptr, TRUE, FALSE, event.c_str()));
        if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
        const DWORD pid = pages::Open(Window(), options_, pages::Page::kShowUsage, edge_, UsageAnchor(), ticket, {});
        if (!pid) return 0;
        ExpectPage(pid, Part::kUsage);
        if (GetPropW(Window(), chat_request::kRevealed) == HANDLE(UINT_PTR(pid))) return pid;  // reused
        usageReady_ = std::move(ready);
        comingUntil_ = GetTickCount64() + chat_request::kRevealMs;
        ReleaseUsage();
        return pid;
    }
    return 0;
}

bool Pill::OpeningPage(Part part) {
    // Publication ends the hand-off. Until then a press on the same button takes the page back.
    if (!comingUntil_ || comingWidget_ || part != comingPart_) return false;
    PopupHolds();
    return comingUntil_ != 0;
}

bool Pill::PopupHolds() {
    if (comingUntil_ && comingProcess_ && WaitForSingleObject(comingProcess_.get(), 0) != WAIT_TIMEOUT) {
        CancelOpeningMenu(L"exited");
        CancelUsage();
        comingUntil_ = 0;
    }
    // A fast choice can finish before the first 100 ms observation of the strip.
    if (comingPart_ == Part::kApp && !comingWidget_ && !menu_.ticket) comingUntil_ = 0;
    if (!comingUntil_ || GetTickCount64() >= comingUntil_) {
        if (comingUntil_) CancelOpeningMenu(folderLookup_ ? L"lookup-timeout" : L"show-timeout");
        if (comingUntil_ && usageReady_ && !GetPropW(Window(), chat_request::kRevealed)) CancelUsage();
        comingProcess_.Reset();
        comingUntil_ = 0;
        return (signPress_ && signPress_->Active()) || popups::Open(monitor_);
    }
    // A previous popup can still be animating out. Only the requested owner can
    // complete this hand-off. A folder lookup has neither owner until it finishes.
    if (comingWidget_ || comingPage_) {
        if (popups::VisitOpen(monitor_, 0, [&](HWND strip, HMONITOR) {
                if (comingWidget_) return GetPropW(strip, popups::kOpen) == comingWidget_;
                if (comingPart_ == Part::kUsage && GetPropW(strip, chat_request::kPill) != Window()) return false;
                DWORD pid = 0;
                return GetWindowThreadProcessId(strip, &pid) && pid == comingPage_;
            })) {
            usageReady_.Reset();  // the page has passed its wait and published the live flyout
            comingProcess_.Reset();
            comingUntil_ = 0;
        }
    }
    return true;
}

void Pill::HoldForFront(bool hold) {
    if (!there_ || !options_.hides || editing_ != edit::View::kEnd || (island_ && island_->Dragging())) return;
    if (hold == frontHeld_) return;
    frontHeld_ = hold;
    if (hold) {
        KillTimer(Window(), kMissedTimer);
        Reveal(true);
    } else {
        CheckLeave();
    }
}

void Pill::Reveal(bool out) {
    if (!there_ || !options_.hides || editing_ != edit::View::kEnd) return;
    KillTimer(Window(), kLeaveTimer);
    if (out) CancelShow();
    if (out == out_ || (!out && frontHeld_)) return;
    if (!out && PopupHolds()) {
        SetTimer(Window(), kPopupTimer, kPopupCheckMs, nullptr);
        return;
    }
    if (!out) PauseHover();
    const double now = morph::Now();
    // Match StartingValue even when the direction changes between two composition frames.
    if (sliding_)
        from_ = std::lerp(out_ ? 0.f : 1.f, from_, Remaining(now));
    else
        from_ = hidden_;
    out_ = out;
    if (out && shown_.song.playing) Draw();  // it went on meanwhile
    began_ = now;
    morphing_ = island_ && island_->There();
    if (!bloom::Moves() || !(morphing_ ? options_.islandMorph : options_.slides)) return (void)Slide();
    if (sliding_) return;
    sliding_ = true;
    if (HANDLE frames = CreateThread(nullptr, 0, Frames, Window(), 0, nullptr))
        CloseHandle(frames);
    else {
        hidden_ = out_ ? 0.0f : 1.0f;
        from_ = hidden_;
        began_ = 0;
        Slide();
    }
}

float Pill::Remaining(double now) const {
    using namespace bloom;
    if (!Moves()) return 0;
    const double ms = std::max(0., now - began_);
    if (morphing_) {
        if (!options_.islandMorph) return 0;
        const int length = options_.slideMs ? options_.slideMs : morph::kLength;
        return float(1 - morph::Ease(ms / length));
    }
    const int duration = autohide_rules::TraySlideMs(out_, options_.slides, options_.slideMs, false);
    if (!duration) return 0;
    const double part = std::min(ms / duration, 1.);
    // Brake as the bar arrives. When leaving, accelerate out instead of holding the final pixel.
    return float(out_ ? std::pow(1 - part, 3) : 1 - part * part);
}

bool Pill::Slide() {
    const float left = Remaining(morph::Now());
    const float goal = out_ ? 0.0f : 1.0f;
    const POINT before = Away();
    const BYTE opacity = BarOpacity();
    const bool startedHidden = hidden_ == 1;
    hidden_ = std::clamp(goal + (from_ - goal) * left, 0.0f, 1.0f);
    sliding_ = left != 0 && from_ != goal;
    if (hidden_ == 1) Seen(false);
    if (!sliding_) morphing_ = false;
    const POINT now = Away();
    if (startedHidden || before.x != now.x || before.y != now.y || opacity != BarOpacity() || hidden_ == goal) Place();
    Present();
    if (hidden_ == 1) {
        preview::Dismiss(monitor_);
        if (!sliding_ && !out_) {
            tray_.Close(false);
            DismissPopups();
        }
    }
    if (!sliding_) SongMoves();
    return sliding_;
}

POINT Pill::Away() const {
    // A hidden window is parked at its own resting place, not on a neighbouring display.
    if (morphing_ || hidden_ == 1 || hidden_ == 0) return {};
    const LONG span = Side() ? place_.right - place_.left : place_.bottom - place_.top;
    const LONG travel = span + LONG(std::lround(Scale(kMargin)));
    const LONG gone = std::min(travel - 1, LONG(std::lround(hidden_ * float(travel))));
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
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_RBUTTONUP) {
        auto* self = reinterpret_cast<Pill*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (self && self->there_ && !self->out_ && self->island_ && ClientToScreen(window, &at) &&
            self->island_->Contains(at))
            self->island_->Button(message, w, at);
        return 0;
    }
    if (message == WM_MOUSEMOVE) {
        auto* self = reinterpret_cast<Pill*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        RECT r;
        GetClientRect(window, &r);
        const int length = std::max(r.right, r.bottom), at = r.right > r.bottom ? GET_X_LPARAM(l) : GET_Y_LPARAM(l);
        const bool zone = self->InRevealZone(at, length);
        POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ClientToScreen(window, &screen);
        const bool island = self->island_ && self->island_->There();
        if (window == self->strips_.front()) {
            if (zone && (!island || (!self->options_.islandClick && !(w & MK_CONTROL) && !self->island_->Dragging() &&
                                     self->island_->Under(screen))))
                self->PointerAtEdge();
            else
                self->CancelShow();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
    }
    if (message == WM_MOUSELEAVE) reinterpret_cast<Pill*>(GetWindowLongPtrW(window, GWLP_USERDATA))->CancelShow();
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, w, l);
}

bool Pill::PointerHolds() const {
    POINT point{};
    if (!GetCursorPos(&point)) return false;
    if (PtInRect(&place_, point) || (island_ && island_->Contains(point))) return true;
    const RECT area = reveal::ToEdge(place_, Whole(monitor_), edge_);
    RECT strip{};
    return PtInRect(&area, point) ||
           (!strips_.empty() && GetWindowRect(strips_.front(), &strip) && PtInRect(&strip, point));
}

bool Pill::InRevealZone(int along, int length) const {
    using autohide_rules::From;
    const auto from = options_.align == Align::kStart ? From::kStart
                      : options_.align == Align::kEnd ? From::kEnd
                                                      : From::kMiddle;
    return along >= 0 && along < length && !autohide_rules::OutsideZone(along, 0, length, options_.revealZone, from);
}

void Pill::PointerAtEdge(int crossing) {
    if (!there_ || !options_.hides || out_ || editing_ != edit::View::kEnd || showPending_) return;
    const UINT delay =
        std::max(reveal::Delay(edge_, true, options_.showDelay, island_ && island_->There()), UINT(crossing));
    if (delay && reveal::PointerHeld()) return;
    if (delay) showPending_ = SetTimer(Window(), kShowTimer, delay, nullptr) != 0;
    if (!showPending_) ComeOut();
}

void Pill::CancelShow() {
    if (std::exchange(showPending_, false)) KillTimer(Window(), kShowTimer);
}

void Pill::ComeOut() {
    if (!there_ || out_ || reveal::PointerHeld()) return;
    Reveal(true);
    SetTimer(Window(), kMissedTimer, kMissedMs, nullptr);
}

}  // namespace own
