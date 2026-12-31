// SPDX-License-Identifier: GPL-3.0-only
// The pill of one monitor: where things stand on it, how it is drawn, and what a press does. What it shows comes from
// Bar.
#pragma once

#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../../host/util.h"
#include "bloom_language.h"
#include "canvas.h"
#include "clock_face.h"
#include "calls.h"
#include "app_menu.h"
#include "edit_layout.h"
#include "fetch.h"
#include "file_hover.h"
#include "folder_book.h"
#include "folder_drag.h"
#include "front.h"
#include "held_icon.h"
#include "island.h"
#include "launcher.h"
#include "media.h"
#include "options.h"
#include "overflow.h"
#include "pages.h"
#include "picture.h"
#include "pins.h"
#include "place_plate.h"
#include "room.h"
#include "running_folder.h"
#include "sheet.h"
#include "song_cell.h"
#include "system.h"
#include "tooltip.h"
#include "tray_flyout.h"
#include "usage.h"
#include "window_place.h"
#include "windows_list.h"

namespace own {

struct Shown {
    std::vector<Button> buttons;
    bool customPins = false;
    std::function<void(pins::Action, const std::wstring&, const std::wstring&)> change;
    unsigned pinGeneration = 0;
    std::function<void(folder_book::Gesture)> editFolder;
    std::function<folder_drag::Destination(POINT)> dropAt;
    std::function<bool(POINT)> overBar;  // that point of the screen is on one of the pills or right beside it
    std::function<void(const std::wstring&)> receive;  // Pill::Receive on every bar
    std::function<void(const std::wstring&, const std::vector<std::wstring>&, bool)> extract;
    std::vector<usage::Meter> meters;
    std::function<void()> flipUsage;
    std::map<std::wstring, App> marks;  // the meters' marks, by their file
    std::vector<system_signs::Sign> signs;
    std::vector<TrayIcon> tray;
    std::wstring clock, date;  // the full date, for the clock's name
    std::wstring day;          // the short one, under the time
    wall_clock::Samples clockRoom;
    media::Song song;
    calls::State call;
};

enum class Part {
    kStart,
    kApp,
    kUsage,
    kSign,
    kTray,
    kClock,
    kSong,
    kSongKey,
    kTrayMore,
    kCall,
    kMic,
    kSearch,
    kDesktop,
    kTaskView,
    kWidgets
};

inline constexpr bloom::Phrase kPrevious{L"이전", L"Previous", L"前へ", L"上一步"},
    kNext{L"다음", L"Next", L"次へ", L"下一步"};

struct Item {
    Part part;
    int index;  // in Shown; negative for the two navigation signs in the visible row
    Box box;    // in pixels, from the pill's corner
    std::wstring name;
    bool enabled = true;
    bool shortened = false;  // even a page of its own was too short
};

class Pill : public access::Toolbar {
public:
    Pill(int number, HMONITOR monitor, Edge edge, const Options& options);
    ~Pill() override;
    Pill(const Pill&) = delete;

    HMONITOR Monitor() const { return monitor_; }
    UINT Dpi() const { return dpi_; }
    Edge At() const { return edge_; }
    HWND Window() const override { return sheet_->Window(); }
    bool HasFrame() const { return IsWindow(Window()) && sheet_->Ready(); }
    POINT Source() const override { return sheet_->Source(); }
    const std::vector<Item>& Items() const override { return pages_.Last() ? visible_ : items_; }
    int Focused() const override { return pages_.VisibleIndex(page_, focused_); }

    folder_drag::Destination DropAt(POINT screen) const;
    bool OverBar(POINT screen) const;
    void Receive(const std::wstring& folder);
    void Show(const Shown& shown);  // draws anew what changed
    void TickClock(const std::wstring& time);
    bool Configure(Edge edge, const Options& options);  // true if the reservation needs updating after Show
    void AnchorMoved();
    void Follow();  // the monitor changed
    void CheckButtons(bool hideSearch, bool retry = true);
    void Stand(bool there);  // out of the way of a full-screen window, or back
    void Reveal(bool out);   // where the pill hides at its edge
    void HoldForFront(bool hold);
    bool KeepRoom();                 // false when a previous reservation still needs restoration
    void Tell();                     // a new guard has no copy yet
    void Invoke(int item) override;  // an index in Items()
    bool Focus(int item) override;
    std::wstring Identity(int item) const override;
    void TakeKeyboard();
    void Edit(edit::View view);
    std::string EditParts() const;
    bool EditTarget(int step);

private:
    friend class TrayFlyout;
    friend class Tooltip;
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    static LRESULT CALLBACK StripProc(HWND window, UINT message, WPARAM w, LPARAM l);
    bool Slide();  // one step; false once the pill is at rest
    void Present();
    BYTE BarOpacity() const;
    float Remaining(double now) const;
    POINT Away() const;  // how far the pill is from its place now
    LRESULT On(UINT message, WPARAM w, LPARAM l);
    void SizeIcons();
    void Layout(const Shown* next = nullptr);
    void Paginate(float high);
    void PublishPage();
    void GoTo(int page, int focus);
    void Turn(int step);
    void FocusItem(int item);
    int TurnAt(POINT at) const;
    bool CanDragTurn(int step) const;
    void DragAt(const POINT* at);
    void DrawTurns(Canvas& c);
    void Draw();
    void DrawMark(int side);
    void StepAppLights();
    void DrawApp(Canvas& c, const Item& item);
    void DrawIcon(Canvas& c, const Item& item, int size, int x, int y, float opacity = 1);
    void DrawFocus(Canvas& c, int number);
    void DrawMeter(Canvas& c, const Item& item);
    void DrawSong(Canvas& c, const Item& item);
    void SongMoves();  // the ring round its cover, while it can be seen
    void ProgressMoves();
    float MeterLength(const usage::Meter& meter) const;
    void SpaceUsage(size_t first, size_t end, float& length);
    void Place();
    void Strips();
    void Seen(bool shown);
    void Press(UINT message, POINT at, WPARAM keys = 0);
    // A held activation key can cross from the tray opener to the first icon as focus changes.
    static bool RepeatActivation(WPARAM key, LPARAM flags) {
        return (key == VK_RETURN || key == VK_SPACE) && (HIWORD(flags) & KF_REPEAT);
    }
    bool CanInvoke() const;
    void InvokeSlot(int number, bool pointer = false, WPARAM keys = 0, const launcher::BloomPress* start = nullptr);
    void InvokeApp(int number, bool pointer, WPARAM keys);
    void SignAction(int number, bool menu, bool pointer);
    void CancelSign();
    RECT QuickCells() const;  // on the screen, round the network, the volume and the battery
    const Button* AppAt(int item) const;
    int AppItem(const std::wstring& id) const;
    void AppMenu(int item, bool keyboard, bool folderContents = false);
    void ReadFolder(const std::wstring& path, std::function<void(app_menu::Folder)> done);
    bool SameFolder(const Shown& next) const;
    void FolderReady();
    void MenuCommand(app_menu::Command command, UINT_PTR ticket);
    bool MenuTarget(const app_menu::Request& request) const;
    bool MenuMember(const AppWindow& window) const;
    std::optional<folder_drag::Destination> DropFrom(const std::wstring& folder, POINT screen) const;
    void MoveFromFolder(UINT message, WPARAM value, UINT_PTR ticket);
    UINT_PTR Carried(folder_drag::Held held, UINT_PTR ticket);
    const AppWindow* HeldOver(POINT screen, const Button& button, const AppWindow* member = nullptr) const;
    bool Aim(const AppWindow* window, POINT screen);
    bool HoldApp(const Button& source, POINT screen);
    bool PlaceAimed();
    void CheckDrag();
    void OpenApp(const Button& button);
    bool AppKey(WPARAM key, LPARAM state);
    bool AppPointer(UINT message, POINT at, WPARAM keys);
    bool PastDrag(POINT down, POINT at) const;
    void TrackApp(POINT at);
    void CancelApp(bool suppressUp = true, bool paint = true);
    void FileAt(const POINT* screen);
    void FileAtEdge(const POINT* screen);
    void ActivateFileTarget();
    void DrawSlot(Canvas& c, int number);
    void PauseHover();
    void WatchPreview(bool watch);
    void EndHover();
    bool Busy() const { return press_.from >= 0 || fileOver_; }
    static constexpr UINT_PTR kFileTimer = 71, kDragTimer = 72;
    void Preview(int number);
    void Describe(const Item& item);
    void PointerAtEdge(int crossing = 0);
    void CancelShow();
    void CheckLeave();
    bool InRevealZone(int along, int length) const;
    void ExpectPopup(bool coming, DWORD page = 0, HWND widget = nullptr);
    void ExpectPage(DWORD pid, Part part = Part::kApp);
    DWORD ShowUsage();
    RECT UsageAnchor() const;
    void ReleaseUsage();
    void CancelUsage();
    bool OpeningPage(Part part);
    bool PointerHolds() const;
    void CancelOpeningMenu(PCWSTR reason = L"cancelled");
    void BeginPress();
    void DismissPopups(HWND widget = nullptr, bool selecting = true);
    void TrayInput(const TrayIcon& icon, UINT message, POINT at);
    void TrayMenu(const TrayIcon& icon, RECT place);
    bool PopupHolds();
    void ComeOut();
    int ItemAt(POINT at) const;
    RECT OnScreen(const Item& item) const;
    void Drop() {
        edgeHover_.Stop();
        for (HWND strip : strips_) DestroyWindow(strip);
        strips_.clear();
    }
    float Radius() const;
    bool Side() const { return edge_ == Edge::kLeft || edge_ == Edge::kRight; }
    float Scale(float dips) const { return dips * dpi_ / 96; }

    int number_;
    HMONITOR monitor_;
    Edge edge_;
    Options options_;
    bloom::Look look_;
    bloom::Tones tones_;
    std::unique_ptr<Sheet> sheet_;
    Tooltip tip_;
    TrayFlyout tray_{*this};
    std::unique_ptr<Picture> picture_;
    int turn_ = 0;
    std::unique_ptr<Room> room_;  // once KeepRoom was called
    std::unique_ptr<Island> island_;
    std::vector<HWND> strips_;  // the first is where a hidden pill waits for the pointer
    UINT dpi_ = 96;
    RECT place_{};
    Shown shown_;
    bool desktop_ = false;
    shell_slots::Buttons buttons_;
    std::shared_ptr<launcher::SignPress> probe_;
    UINT_PTR searchTicket_ = 0, buttonGeneration_ = 0;
    ULONGLONG volumeAt_ = 0;
    std::shared_ptr<launcher::SignPress> signPress_;
    std::vector<Item> items_;    // full logical order for app_input, including off-page neighbours
    std::vector<Item> visible_;  // the current page and its navigation signs, for UI Automation
    overflow::Pages pages_;
    int page_ = 0, wheel_ = 0, volumeDelta_ = 0, dragTurn_ = 0, overTurn_ = 0;
    bool splitSong_ = false;
    song_cell::Cell song_;
    calls::Ticket callPage_;
    std::vector<uint32_t> mark_;  // on the Start button, premultiplied
    int focused_ = -1, over_ = -1;
    struct AppLight {
        struct Step {
            float from = 0, value = 0;
            bool on = false;
            ULONGLONG since = 0;
        } hover, press, receiving, carried, away;
    };
    std::map<std::wstring, AppLight> appLights_;  // by app, even across a reorder
    std::wstring receiving_;  // the folder that an app carried out of another one's page would go into
    struct {
        UINT_PTR ticket = 0;
        POINT at{};
        ULONGLONG since = 0;
    } carried_;  // the point that the page of this menu ticket asked about last
    struct Aimed {
        AppWindow window;
        window_place::Target target;
    };
    std::optional<Aimed> aim_;  // the window of an app that is held over a screen, and where it would go
    std::unique_ptr<PlacePlate> plate_;
    std::unique_ptr<HeldIcon> heldIcon_;
    int clockSlot_ = -1;
    clock_face::Tray clockInk_;
    clock_face::Background clockBack_;
    struct Pressed {
        int from = -1, to = -1;  // item slots, not positions in the global list
        POINT down{};
        bool dragging = false, released = false;  // released: the button is up, but no message told so yet
        int physical = 0;                         // zero for synthesized input
        folder_drag::Preview preview;
        std::wstring id;
    } press_;
    struct ButtonPress {
        UINT release = 0;
        int turn = 0, slot = -1;
        std::wstring identity;
        launcher::BloomPress bloom;
        POINT down{};
        WPARAM keys = 0;
    } click_;
    launcher::BloomPress pendingStart_;
    DWORD pressed_ = 0, released_ = 0;  // GetTickCount at each end of a pointer press
    bool suppressUp_ = false;
    FileHover fileHover_, edgeHover_;
    bool fileOver_ = false;
    int fileItem_ = -1;
    POINT filePoint_{};
    std::wstring fileApp_;
    ULONGLONG fileSince_ = 0;
    UINT_PTR fileArrival_ = 0;
    HMONITOR fileMonitor_ = nullptr;
    unsigned fileGeneration_ = 0;
    bool fileFolder_ = false;
    app_menu::Request menu_;
    std::wstring turnedOff_;       // the folder whose popup this press closes, open or still on its way
    Part takenBack_ = Part::kApp;  // the usage, music or call page that this press closes while it opens; kApp: none
    pages::FolderPress folderPress_;
    app_menu::Folder menuFolder_;
    folder_windows::View folderWindows_;
    App runningClock_;
    struct WidgetDrawing {
        decltype(TrayIcon::icon) source;
        int side = 0;
        std::vector<uint32_t> pixels;
        void Fit(const TrayIcon& icon, int size);
    };
    std::vector<WidgetDrawing> widgetDrawings_;
    std::shared_ptr<app_menu::FolderLookup> folderLookup_;
    struct MenuWindow {
        DWORD process;
        UINT_PTR arrival;
    };
    std::map<HWND, MenuWindow> menuWindows_;
    bool there_ = true, tracking_ = false;
    edit::View editing_ = edit::View::kEnd;
    bool out_ = true;   // whether it is to be seen, where it hides
    float hidden_ = 0;  // how much of the way to its edge it has gone, 0 to 1
    float from_ = 0;    // and where the slide that runs now began
    bool sliding_ = false;
    double began_ = 0;  // steady clock, milliseconds
    bool morphing_ = false;
    ULONGLONG comingUntil_ = 0;
    DWORD comingPage_ = 0;
    HWND comingWidget_ = nullptr;
    Part comingPart_ = Part::kApp;
    host::Handle usageReady_, comingProcess_;
    bool flashing_ = false;
    bool frontHeld_ = false, showPending_ = false;
};

}  // namespace own
