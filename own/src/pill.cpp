// SPDX-License-Identifier: GPL-3.0-only
#include "pill_detail.h"

#include <utility>
#include <shellapi.h>
#include <shellscalingapi.h>

#include "access.h"
#include "bloom_effects.h"
#include "island_motion.h"
#include "edit_link.h"
#include "guard.h"
#include "picture_size.h"
#include "popups.h"
#include "preview.h"
#include "running_clock.h"
#include "settings.h"
#include "widget_pixels.h"
#include "windows_bar.h"
#include "names.h"

namespace own {

using namespace pill_detail;

namespace {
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
}  // namespace

Pill::Pill(int number, HMONITOR monitor, Edge edge, const Options& options)
    : number_(number),
      monitor_(monitor),
      edge_(edge),
      options_(options),
      look_(LookOf(options)),
      tones_(bloom::TonesFor(look_, options.accent)) {
    sheet_ = std::make_unique<Sheet>(kPillClass, Proc, this, look_, options_.glass, options_.blur);
    fileHover_.Watch(Window(), [this](const POINT* point) {
        FileAt(point);
        POINT local{};
        if (point) local = *point;
        DragAt(point && fileOver_ && ScreenToClient(Window(), &local) ? &local : nullptr);
    });
    // Keep a stable monitor identity even while the visible slice shrinks to one pixel.
    SetPropW(Window(), edit::kMonitor, monitor_);
    access::Came(*this);
    if (options_.hides) {
        out_ = false;
        hidden_ = 1;
        if (options_.island) island_ = std::make_unique<Island>(Window(), edge_, options_, monitor_);
    }
    Follow();
    // A companion widget can outlive the bar that opened it.
    if (options_.hides && popups::Open(monitor_)) {
        hidden_ = 0;
        out_ = true;
        ExpectPopup(false);
    }
}

Pill::~Pill() {
    folderPress_.Finish(L"retired");
    if (probe_) probe_->pending = false;
    CancelSign();
    CancelUsage();
    RemovePropW(Window(), popups::kTicket);
    tip_.Hide();
    preview::Dismiss(monitor_);
    tray_.Close(false);
    RemovePropW(Window(), edit::kMonitor);
    RemovePropW(Window(), kPillDepth);
    edit::Leaving(*this);
    CancelApp(true, false);
    fileHover_.Stop();
    // A removed monitor or a replaced edge must not reappear in a guard's crash picture.
    if (picture_) {
        picture_->Head().shown = false;
        guard::Tell(number_, -1);
    }
    access::Gone(Window());
    room_.reset();
    Drop();
    island_.reset();
    // Its messages have to find a pill that is still whole.
    SetWindowLongPtrW(Window(), GWLP_USERDATA, 0);
}

float Pill::Radius() const {
    const float half = float(std::min(place_.right - place_.left, place_.bottom - place_.top)) / 2;
    // This value belongs to the bar, not the windows opened from it.
    const float panel = look_.style == bloom::Style::kGlass ? 32.f : 22.f;
    return std::min(Scale(float(options_.corner)) * panel / kPanelCorner, half);
}

void Pill::WidgetDrawing::Fit(const TrayIcon& icon, int size) {
    if (!icon.icon || size <= 0) return;
    if (source != icon.icon || side != size) {
        pixels.clear();
        constexpr int native = widget_pixels::kSide;
        Canvas original(native, native);
        original.Clear();
        if (!DrawIconEx(original.Dc(), 0, 0, icon.icon.get(), native, native, 0, nullptr, DI_NORMAL)) return;
        GdiFlush();
        if (size <= native) {
            pixels = widget_pixels::Reduce(original.Pixels(), size);
        } else {
            App mark{.size = native, .pixels = {original.Pixels(), original.Pixels() + native * native}};
            pixels = FitPicture(mark, size).pixels;
        }
        source = icon.icon;
        side = size;
    }
}

void Pill::SizeIcons() {
    widgetDrawings_.resize(shown_.tray.size());
    // A vacated widget slot may now hold a hidden or collapsed icon that never draws.
    for (size_t i = 0; i < widgetDrawings_.size(); ++i) {
        const auto& icon = shown_.tray[i];
        auto& cached = widgetDrawings_[i];
        if (cached.source && (icon.hidden || icon.widget == Widget::kOther || cached.source != icon.icon)) cached = {};
    }
    const int side = int(std::lround(Scale(float(AppSide(options_)))));
    for (auto& b : shown_.buttons) {
        if (!running::IsRunning(b.app)) {
            SizePicture(b.app, side);
            continue;
        }
        if (runningClock_.size != side)
            runningClock_ =
                FitPicture({.size = running::kIconCanvas, .pixels = running::ClockIcon(options_.dark)}, side);
        b.app.size = runningClock_.size;
        b.app.pixels = runningClock_.pixels;
    }
    const int stamp = int(std::lround(Scale(14)));
    for (auto& [id, mark] : shown_.marks) SizePicture(mark, stamp);
}

bool Pill::Configure(Edge edge, const Options& options) {
    const bool moved = edge != edge_;
    const bool hiding = options.hides != options_.hides;
    const bool reserve = moved || hiding || (!options.hides && options.height != options_.height);
    const bool search = options.hideSearch != options_.hideSearch;
    const bool glass = options.glass != options_.glass || options.blur != options_.blur;
    if (moved) {
        AnchorMoved();
        clockInk_ = {};
    }
    if (options.dark != options_.dark) runningClock_ = {};
    if (options.start != options_.start || options.dark != options_.dark || options.style != options_.style ||
        options.accent != options_.accent)
        mark_.clear();
    const auto look = LookOf(options);
    if (glass || look.frost != look_.frost || look.haze != look_.haze)
        sheet_->SetGlass(look, options.glass, options.blur);
    options_ = options;
    edge_ = edge;
    look_ = look;
    tones_ = bloom::TonesFor(look_, options.accent);
    tip_.Restyle(options_, look_);
    preview::Restyle(monitor_, options_, look_);
    tray_.SettingsChanged();

    if (options_.island) {
        if (island_)
            island_->Configure(edge_, options_);
        else {
            island_ = std::make_unique<Island>(Window(), edge_, options_, monitor_);
            island_->Edit(editing_ != edit::View::kEnd);
        }
    } else
        morphing_ = false;
    if (hiding) {
        CancelShow();
        KillTimer(Window(), kLeaveTimer);
        KillTimer(Window(), kMissedTimer);
        frontHeld_ = sliding_ = morphing_ = flashing_ = false;
        out_ = !options_.hides || editing_ == edit::View::kBar ||
               (editing_ == edit::View::kEnd &&
                (Busy() || focused_ >= 0 || tray_.Window() || preview::Window(monitor_) || PopupHolds()));
        hidden_ = from_ = out_ ? 0.f : 1.f;
    }
    if (moved || hiding) Strips();
    if (search) CheckButtons(options_.hideSearch);
    return reserve;
}

void Pill::AnchorMoved() {
    // A surviving HWND does not invalidate the screen coordinates held by an external flyout.
    DismissPopups();
    menu_ = {};
    click_ = {};
    tip_.Hide();
    preview::Dismiss(monitor_);
    tray_.Close(false);
}

void Pill::Follow() {
    CancelSign();
    CancelOpeningMenu();
    preview::Dismiss(monitor_);
    const bool hadTray = tray_.Window() != nullptr;
    click_ = {};
    tray_.Close(false);
    CancelApp(true, false);
    if (fileOver_) FileAt(nullptr);
    DragAt(nullptr);
    if (over_ >= 0) PauseHover();
    overTurn_ = 0;
    volumeDelta_ = wheel_ = 0;
    UINT x = 96, y = 96;
    GetDpiForMonitor(monitor_, MDT_EFFECTIVE_DPI, &x, &y);
    dpi_ = x;
    SizeIcons();
    Strips();
    if (probe_) probe_->pending = false;
    probe_.reset();
    buttons_ = {};
    CheckButtons(options_.hideSearch);
    Layout();
    Draw();
    SongMoves();
    access::Changed(Window());
    if (Focused() >= 0) access::Focused(Window(), Focused());
    if (island_ && (morphing_ || editing_ == edit::View::kIsland)) {
        island_->Draw(shown_, Whole(monitor_), dpi_);
        Present();
    }
    edit::Changed(*this);
    if (hadTray && there_ && out_) EndHover();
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
    if (options_.hides && !strips_.empty())
        edgeHover_.Watch(strips_.front(), [this](const POINT* point) { FileAtEdge(point); });
    else
        edgeHover_.Stop();
}

bool Pill::KeepRoom() {
    // Overlay must see the shell's fixed boundary, without the extra height reserved by this pill.
    if (options_.hides && room_ && !room_->Leave()) return true;
    if (!windows_bar::Overlay(monitor_, edge_, options_.hides)) return false;
    if (options_.hides) return true;
    const int height = int(std::lround(Scale(float(options_.height))));
    const int extra = height - windows_bar::FixedRoom(monitor_, edge_);
    if (extra <= 0) {
        if (room_) room_->Leave();
        return true;
    }
    if (!room_) room_ = std::make_unique<Room>(Window());
    room_->Take(AppBarEdge(edge_), Whole(monitor_), extra);
    return true;
}

void Pill::CheckButtons(bool hideSearch, bool retry) {
    options_.hideSearch = hideSearch;
    if (!options_.launches || guard::Stopping()) return;
    const bool desktop = settings::DesktopCorner();
    bool redraw = desktop != desktop_;
    desktop_ = desktop;
    const auto settings = shell_slots::Settings::Read(hideSearch);
    if (settings != buttons_.settings || (buttons_.Any() && !buttons_.Here(monitor_))) {
        if (probe_) probe_->pending = false;
        probe_.reset();
        if (signPress_ && signPress_->buttons) CancelSign();
        redraw |= buttons_.Any();
        buttons_ = {settings};
    }
    if (redraw && picture_) {
        click_ = {};
        Show(shown_);
    }
    if (probe_ && probe_->Active()) return;
    KillTimer(Window(), kButtonsTimer);
    if (settings == shell_slots::Settings{}) return;
    // A setting notification can precede XAML. Retry once, then use the bar's existing minute wake.
    if (retry) SetTimer(Window(), kButtonsTimer, kButtonsRetryMs, nullptr);
    static UINT_PTR ticket = 0;  // A replacement pill can reuse an HWND.
    searchTicket_ = ++ticket;
    probe_ = std::make_shared<launcher::SignPress>();
    probe_->until = GetTickCount64() + kButtonsRetryMs;
    probe_->buttons = std::make_shared<shell_slots::Buttons>();
    probe_->buttons->settings = settings;
    launcher::Shell(launcher::Action::kCheckSearch, monitor_, Window(), searchTicket_, probe_);
}

void Pill::Tell() {
    if (picture_) guard::Tell(number_, turn_);
}

void Pill::Show(const Shown& shown) {
    const int before = Focused(), previousPage = page_;
    if (shown_.pinGeneration != shown.pinGeneration) {
        CancelApp(true, false);
        if (SameFolder(shown)) {
            menu_.pinGeneration = shown.pinGeneration;
        } else {
            CancelOpeningMenu();
            folderLookup_.reset();
            if (menu_.flags & (app_menu::kFolder | app_menu::kFolderMenu)) menu_ = {};
        }
    }
    Layout(&shown);
    if (menu_.ticket && !menu_.presented && AppItem(menu_.id) < 0) CancelOpeningMenu();
    preview::Refresh(monitor_, shown_.buttons);
    if (menu_.flags & (app_menu::kFolder | app_menu::kFolderMenu)) {
        const auto* group = AppAt(AppItem(menu_.id));
        if (group && group->app.folder)
            folderWindows_.Update(running::Members(*group));
        else {
            folderPress_.Finish(L"removed");
            menu_ = {};
        }
    }
    if (fileItem_ >= 0 &&
        (!AppAt(fileItem_) || AppAt(fileItem_)->app.id != fileApp_ || pages_.PageOf(fileItem_) != page_))
        FileAt(nullptr);
    Draw();
    if (options_.island && island_) island_->Draw(shown_, Whole(monitor_), dpi_);
    Present();
    if (!options_.island) island_.reset();
    if (there_ && options_.hides && !options_.staysOnFlash) {
        const bool flashing = std::any_of(shown_.buttons.begin(), shown_.buttons.end(), [](const Button& button) {
            return std::any_of(button.windows.begin(), button.windows.end(),
                               [](const AppWindow& w) { return w.flashing; });
        });
        if (flashing && !flashing_) Reveal(true);
        if (!flashing && flashing_) EndHover();
        flashing_ = flashing;
    } else if (std::exchange(flashing_, false))
        EndHover();
    SongMoves();
    access::Changed(Window());
    if (Focused() >= 0 && (Focused() != before || page_ != previousPage)) access::Focused(Window(), Focused());
    edit::Changed(*this);
}

void Pill::Edit(edit::View view) {
    editing_ = view;
    const bool hold = view != edit::View::kEnd;
    if (hold) {
        DismissPopups();
        menu_ = {};  // A presented page can still have a drop or command queued.
        click_ = {};
        wheel_ = 0;
        tray_.Close(false);
        CancelApp(true, false);
        if (fileOver_) FileAt(nullptr);
        DragAt(nullptr);
    }
    WatchPreview(false);
    frontHeld_ = false;
    CancelShow();
    for (auto timer : {kLeaveTimer, kMissedTimer}) KillTimer(Window(), timer);
    if (hold) {
        preview::Dismiss(monitor_);
        overTurn_ = 0;
        over_ = -1;
        tracking_ = false;
    }
    if (island_) island_->Edit(hold);
    // Hold a stationary surface for the outlines, without changing the reserved work area or taking focus.
    // A disabled island has no surface. A fixed taskbar stays where it is while the card offers to enable it.
    out_ = !options_.hides || view == edit::View::kBar || (!hold && focused_ >= 0);
    hidden_ = out_ ? 0.0f : 1.0f;
    sliding_ = false;
    morphing_ = false;
    if (!out_) Seen(false);
    if (island_) island_->Seen(there_ && !out_);
    if (out_) {
        Draw();
        Seen(there_);
    }
    SongMoves();
}

std::string Pill::EditParts() const {
    const RECT m = Whole(monitor_);
    if (IsRectEmpty(&m)) return {};
    // The card uses the full edge to place itself and to choose the monitor, not the length of the button row.
    const int thickness = int(std::lround(Scale(float(options_.height))));
    edit::Layout layout(editing_, edge_, dpi_, m, StripAt(m, edge_, thickness));
    if (there_ && editing_ == edit::View::kIsland && island_) island_->Parts(layout);
    RECT r;
    if (there_ && editing_ == edit::View::kBar && IsWindowVisible(Window()) && GetWindowRect(Window(), &r))
        layout.Bar(r, Items(), shown_, page_, [](const AppWindow& w) { return windows_list::Current(w); });
    return layout.Text();
}

bool Pill::EditTarget(int step) {
    if (editing_ != edit::View::kBar || !there_ || !IsWindowVisible(Window()) || guard::Stopping()) return false;
    if (!step) return true;
    if (!pages_.HasButtons() || (step != -1 && step != 1)) return false;
    const Item& arrow = step < 0 ? visible_.front() : visible_.back();
    if (!arrow.enabled || arrow.part != Part::kSign || arrow.index != (step < 0 ? -1 : -2)) return false;
    Turn(step);
    return true;
}

void Pill::Seen(bool shown) {
    sheet_->Seen(shown, editing_ == edit::View::kEnd);
    if (picture_) picture_->Head().shown = IsWindowVisible(Window());
}

BYTE Pill::BarOpacity() const {
    if (!morphing_) return 255;
    return morph::Alpha(morph::Bar(1 - hidden_));
}

void Pill::Present() {
    // Submit the picture first. During a morph the bar never moves: it is revealed under the growing island.
    const bool showIsland = options_.island && there_ && hidden_ == 1;
    if (island_ && showIsland) island_->Seen(true);
    Seen(there_ && hidden_ < 1 && BarOpacity() != 0);
    if (usageReady_) ReleaseUsage();
    if (!island_ || !options_.island || showIsland) return;
    if (there_ && morphing_ && hidden_ > 0 && hidden_ < 1)
        island_->Morph(place_, Radius(), bloom::At(sheet_->HasGlass() ? look_.panel : look_.solid, 0.5), 1 - hidden_);
    else
        island_->Seen(false);
}

void Pill::Stand(bool there) {
    if (there == there_) return;
    if (!there) {
        PauseHover();
        DismissPopups();
        tray_.Close();
        click_ = {};
        CancelApp();
        if (fileOver_) FileAt(nullptr);
        if (options_.hides && editing_ == edit::View::kEnd) {
            frontHeld_ = false;
            CancelShow();
            KillTimer(Window(), kLeaveTimer);
            KillTimer(Window(), kMissedTimer);
            sliding_ = morphing_ = out_ = flashing_ = false;
            hidden_ = from_ = 1;
        }
    }
    there_ = there;
    Present();
    SongMoves();
    for (HWND strip : strips_) ShowWindow(strip, there ? SW_SHOWNOACTIVATE : SW_HIDE);
}

}  // namespace own
