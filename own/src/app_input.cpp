// SPDX-License-Identifier: GPL-3.0-only
#include "pill.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>

#include "access.h"
#include "folder_view.h"
#include "folder_pins.h"
#include "launcher.h"
#include "pages.h"
#include "pill_detail.h"

namespace own {

struct app_menu::FolderLookup {
    HWND window;
    std::wstring path;
    std::set<std::wstring, pins::Less> pinned;
    std::function<void(Folder)> done;
    Folder view;
    std::atomic<bool> ready = false;
};

namespace {
constexpr UINT kDragCheckMs = 10, kFileHoverMs = 500;
constexpr UINT kSilentMs = 300;  // a page that carries an app asks far more often than this

DWORD WINAPI ReadFolderOnWorker(void* context) {
    std::unique_ptr<std::shared_ptr<app_menu::FolderLookup>> owner(
        static_cast<std::shared_ptr<app_menu::FolderLookup>*>(context));
    auto& lookup = **owner;
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) lookup.view = FolderSnapshot(lookup.path, lookup.pinned);
    if (SUCCEEDED(com)) CoUninitialize();
    lookup.ready = true;
    PostMessageW(lookup.window, app_menu::kFolderReady, 0, 0);
    return 0;
}
}  // namespace

// The pill's message loop is watched by its guard. Even reading a local shortcut directory can
// stall on a disk or a sync provider. The worker never dereferences a Pill or a posted pointer.
void Pill::ReadFolder(const std::wstring& path, std::function<void(app_menu::Folder)> done) {
    auto lookup = std::make_shared<app_menu::FolderLookup>();
    lookup->window = Window();
    lookup->path = path;
    for (const Button& b : shown_.buttons)
        if (b.pinned) RememberPin(lookup->pinned, b.app);
    lookup->done = std::move(done);
    folderLookup_ = lookup;
    auto* job = new std::shared_ptr<app_menu::FolderLookup>(lookup);
    if (!QueueUserWorkItem(ReadFolderOnWorker, job, WT_EXECUTEDEFAULT)) {
        delete job;
        folderLookup_.reset();
        lookup->done({path});
    }
}

void Pill::FolderReady() {
    if (!folderLookup_ || !folderLookup_->ready) return;
    auto lookup = std::exchange(folderLookup_, {});
    lookup->done(std::move(lookup->view));
}

bool Pill::SameFolder(const Shown& next) const {
    if (!(menu_.flags & (app_menu::kFolder | app_menu::kFolderMenu))) return false;
    const auto* before = AppAt(AppItem(menu_.id));
    const auto after =
        std::find_if(next.buttons.begin(), next.buttons.end(), [&](const Button& b) { return b.app.id == menu_.id; });
    if (!before || after == next.buttons.end() || !after->app.folder || before->pinned != after->pinned ||
        menu_.launch != after->app.path || before->app.members != after->app.members)
        return false;
    // A member pinned separately is omitted from the page. A pin outside this folder cannot change its view.
    auto separate = [&](const Shown& shown) {
        PinnedKeys keys;
        for (const auto& b : shown.buttons)
            if (b.pinned) RememberPin(keys, b.app);
        const auto& folder = after->app;
        std::erase_if(keys, [&](const auto& key) {
            // Before shortcut details arrive FolderSnapshot can match the direct child by path alone.
            const bool link = pins::IsShortcut(key) && key.rfind(L'\\') == folder.path.size() &&
                              folder_windows::HasPrefix(key, folder.path);
            return !link && !running::Holds(folder, key);
        });
        return keys;
    };
    return separate(shown_) == separate(next);
}

const Button* Pill::AppAt(int number) const {
    if (number < 0 || number >= int(items_.size()) || items_[number].part != Part::kApp) return nullptr;
    return &shown_.buttons[items_[number].index];
}

int Pill::AppItem(const std::wstring& id) const {
    for (int i = 0; i < int(items_.size()); ++i)
        if (const Button* button = AppAt(i); button && button->app.id == id) return i;
    return -1;
}

void Pill::DrawSlot(Canvas& c, int number) {
    const auto& preview = press_.preview;
    const bool moving = press_.dragging && preview.slot >= 0;
    const int source = moving ? preview.Original(press_.from, number) : number;
    const Item& slot = items_[number];
    if (source == number) {
        DrawApp(c, slot);
    } else {
        const Item& app = items_[source];
        DrawApp(c, {Part::kApp, app.index, slot.box, app.name});
    }
    // The high-contrast outline marks a drop target, not an ordinary click.
    const bool highlight = preview.target >= 0 ? source == preview.target : number == preview.slot;
    if ((moving && !preview.armed && highlight) || number == fileItem_) {
        const Box& b = slot.box;
        const float inset = Scale(2), side = std::min(b.w, b.h) - 2 * inset;
        c.Ring({b.x + (b.w - side) / 2, b.y + (b.h - side) / 2, side, side}, std::min(Scale(10), side / 2), Scale(2),
               look_.text);
    }
}

bool Pill::AppPointer(UINT message, POINT at, WPARAM keys) {
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        CancelApp(false);
        Aim(nullptr, {});
        suppressUp_ = false;
        const int from = ItemAt(at);
        const auto* app = AppAt(from);
        if (!app) return false;
        press_ = {.from = from, .to = from, .down = at, .id = app->app.id};
        PauseHover();
        const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        if (GetAsyncKeyState(button) & 0x8000) press_.physical = button;
        SetCapture(Window());
        if (GetCapture() != Window())
            CancelApp();
        else {
            SetTimer(Window(), kDragTimer, kDragCheckMs, nullptr);
            Draw();
        }
        return true;
    }
    if (message == WM_LBUTTONUP && std::exchange(suppressUp_, false)) return true;
    if (press_.from < 0) return false;
    if (message != WM_LBUTTONUP) {
        CancelApp();
        return true;
    }
    TrackApp(at);
    if (PlaceAimed()) {
        CancelApp(false);
        return true;
    }
    const Pressed done = press_;
    // Keep the previewed arrangement until the order change is painted on all monitors.
    const bool merge = done.dragging && done.preview.armed;
    const bool move = !merge && done.dragging && done.to >= 0 && done.to != done.from && shown_.change;
    CancelApp(false, !move);
    const Button* source = AppAt(done.from);
    const Button* target = AppAt(merge ? done.preview.target : done.to);
    if (!source || !target) return true;
    if (merge) {
        if (shown_.editFolder && source != target && source->pinned && target->pinned && !source->app.folder &&
            !running::IsRunning(target->app))
            shown_.editFolder({folder_book::Action::kCombine, source->app.id, target->app.id});
    } else if (done.dragging) {
        if (move) shown_.change(pins::Action::kMove, source->app.id, target->app.id);
    } else if (ItemAt(at) == done.from && source->app.id == done.id) {
        // A captured press is already in logical slots. Only automation needs the visible-page mapping.
        InvokeSlot(done.from, true, keys);
    }
    return true;
}

bool Pill::PastDrag(POINT down, POINT at) const {
    return std::abs(at.x - down.x) >= std::max(1, GetSystemMetricsForDpi(SM_CXDRAG, dpi_)) ||
           std::abs(at.y - down.y) >= std::max(1, GetSystemMetricsForDpi(SM_CYDRAG, dpi_));
}

void Pill::TrackApp(POINT at) {
    const Button* source = AppAt(press_.from);
    if (!source || GetCapture() != Window()) return CancelApp();
    if (!press_.dragging) {
        if (!PastDrag(press_.down, at)) return;
        press_.dragging = true;
    }
    // Layout has already exchanged axes on a vertical bar. Clamp to the last visible slot
    // of this group: moving a running program never implicitly pins it, or vice versa.
    int to = ItemAt(at);
    if (running::IsRunning(source->app) || (AppAt(to) && running::IsRunning(AppAt(to)->app))) to = -1;
    if (!AppAt(to)) to = -1;
    while (to >= 0 && to != press_.from && AppAt(to) && AppAt(to)->pinned != source->pinned)
        to += to < press_.from ? 1 : -1;
    if (!AppAt(to)) to = -1;
    // Dwell follows the visible icon even after earlier swaps. A quick release still
    // reorders; an armed release submits only the merge, never both operations.
    const auto* neighbour = AppAt(to);
    const bool mayMerge = shown_.editFolder && source->pinned && !source->app.folder && neighbour &&
                          neighbour->pinned && ItemAt(at) == to;
    float share = 0;
    if (mayMerge) {
        const Box& box = items_[to].box;
        const POINT offset = sheet_->Source();
        share = Side() ? (at.y + offset.y - box.y) / box.h : (at.x + offset.x - box.x) / box.w;
    }
    const bool changed = press_.preview.Move(press_.from, to, share, mayMerge, GetTickCount64(), options_.mergeDelay);
    POINT screen = at;
    ClientToScreen(Window(), &screen);
    const bool held = HoldApp(*source, screen);
    if (std::exchange(press_.to, to) != to || changed || held) Draw();
}

void Pill::CancelApp(bool suppressUp, bool paint) {
    if (press_.from < 0) return;
    press_ = {};
    Aim(nullptr, {});
    heldIcon_.reset();
    suppressUp_ = suppressUp;
    KillTimer(Window(), kDragTimer);
    if (GetCapture() == Window()) ReleaseCapture();
    EndHover();
    if (paint) Draw();
}

void Pill::FileAtEdge(const POINT* screen) {
    if (!screen || !there_ || out_ || strips_.empty()) return;
    RECT strip;
    if (!GetWindowRect(strips_.front(), &strip)) return;
    const LONG at = Side() ? screen->y - strip.top : screen->x - strip.left;
    const LONG length = Side() ? strip.bottom - strip.top : strip.right - strip.left;
    if (InRevealZone(at, length)) ComeOut();
}

namespace {
// A folder has no implicit choice between running apps. Multiple windows of one
// verified member follow the same display and foreground policy as its own button.
const AppWindow* FileWindow(const Button& button, HMONITOR monitor) {
    if (running::IsRunning(button.app)) return nullptr;
    const HWND front = windows_list::TaskOf(GetForegroundWindow());
    const AppWindow* best = nullptr;
    int score = -1;
    std::wstring member;
    for (const auto& window : button.windows) {
        if (button.app.folder) {
            const auto key = identity::WindowKey(window.app, window.path);
            if (!running::Holds(button.app, key) || (!member.empty() && !pins::Same(member, key))) return nullptr;
            if (member.empty()) member = key;
        }
        if (!windows_list::Current(window) ||
            MonitorFromWindow(window.handle, MONITOR_DEFAULTTONEAREST) != window.monitor)
            continue;
        const int rank =
            (window.monitor == monitor ? 4 : 0) + (window.handle == front ? 2 : 0) + !IsIconic(window.handle);
        if (rank > score) {
            best = &window;
            score = rank;
        }
    }
    return best;
}
}  // namespace

void Pill::FileAt(const POINT* screen) {
    if (!screen || !there_) {
        if (!fileOver_) return;
        fileOver_ = false;
        fileItem_ = -1;
        fileArrival_ = 0;
        fileApp_.clear();
        KillTimer(Window(), kFileTimer);
        EndHover();
        Draw();
        return;
    }
    if (!fileOver_) {
        CancelApp();
        PauseHover();
        fileOver_ = true;
        Reveal(true);
    }
    filePoint_ = *screen;
    POINT at = filePoint_;
    int number = ScreenToClient(Window(), &at) ? ItemAt(at) : -1;
    const Button* app = AppAt(number);
    if (!app || app->windows.empty() || running::IsRunning(app->app)) number = -1;
    if (number == fileItem_) return;
    fileItem_ = number;
    fileApp_ = number >= 0 ? app->app.id : L"";
    KillTimer(Window(), kFileTimer);
    fileArrival_ = 0;
    if (const auto* target = number >= 0 ? FileWindow(*app, monitor_) : nullptr) {
        fileGeneration_ = shown_.pinGeneration;
        fileFolder_ = app->app.folder;
        fileArrival_ = target->arrival;
        fileMonitor_ = target->monitor;
        fileSince_ = GetTickCount64();
        if (!SetTimer(Window(), kFileTimer, kFileHoverMs, nullptr)) fileArrival_ = 0;
    }
    Draw();
}

void Pill::ActivateFileTarget() {
    if (!fileOver_ || !fileArrival_ || GetTickCount64() - fileSince_ < kFileHoverMs) return;
    KillTimer(Window(), kFileTimer);
    // A queued timer cannot spend the dwell again, even if showing a window pumps messages.
    const auto arrival = std::exchange(fileArrival_, 0);
    const auto* button = AppAt(fileItem_);
    POINT point = filePoint_;
    if (!button || button->app.id != fileApp_ || button->app.folder != fileFolder_ ||
        shown_.pinGeneration != fileGeneration_ || !ScreenToClient(Window(), &point) || ItemAt(point) != fileItem_)
        return;
    const auto* best = FileWindow(*button, monitor_);
    if (!best || best->arrival != arrival || best->monitor != fileMonitor_) return;
    // Show, not Activate: dragging across a button must never minimize or launch the app.
    if (best->handle != windows_list::TaskOf(GetForegroundWindow()) || IsIconic(best->handle))
        windows_list::Show(best->handle);
}

void Pill::InvokeApp(int number, bool pointer, WPARAM keys) {
    const Button* button = AppAt(number);
    if (!button) return;
    // Ctrl+Shift is a different shell verb, not an ordinary launch or a request to cycle.
    if ((keys & MK_SHIFT) && (keys & MK_CONTROL)) return;
    if (button->app.folder) {
        if (!(keys & (MK_SHIFT | MK_MBUTTON))) AppMenu(number, !pointer, true);
        return;
    }
    if (pointer)
        CancelOpeningMenu();
    else
        DismissPopups();
    if ((keys & (MK_SHIFT | MK_MBUTTON)) || button->windows.empty()) return OpenApp(*button);
    if (button->windows.size() == 1) {
        const auto& window = button->windows.front();
        if (windows_list::Current(window)) windows_list::Activate(window.handle);
        return;
    }
    // The picture strip is pointer-only. Keyboard and automation keep their direct invocation.
    if (pointer && !(keys & MK_CONTROL)) return Preview(number);
    const HWND active = windows_list::TaskOf(GetForegroundWindow());
    HWND first = nullptr, recent = nullptr;
    LONGLONG best = 0;
    bool advance = false;
    for (const auto& window : button->windows) {
        LONGLONG rank = 0;
        if (!windows_list::Current(window, &rank)) continue;
        if (advance) return windows_list::Show(window.handle);
        if (!first) first = window.handle;
        if (!recent || rank > best) {
            recent = window.handle;
            best = rank;
        }
        advance = window.handle == active && !IsIconic(active);
    }
    if (first) windows_list::Show(advance ? first : recent);
}

void Pill::OpenApp(const Button& button) {
    if (!options_.launches || button.app.folder || button.app.launch.empty()) return;
    SHELLEXECUTEINFOW request{sizeof(request)};
    request.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_ASYNCOK;
    request.hwnd = Window();
    request.lpFile = button.app.launch.c_str();
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) MessageBeep(MB_ICONWARNING);
}

void Pill::AppMenu(int number, bool keyboard, bool folderContents) {
    using namespace app_menu;
    const Button* button = AppAt(number);
    if (!button) return;
    if (!folderContents && menu_.id == button->app.id && !(menu_.flags & kFolder) && OpeningPage(Part::kApp)) {
        if (button->app.folder) folderPress_.Repeated();
        return;
    }
    if (keyboard) {
        tray_.Close();
        BeginPress();
    }
    const bool closes = folderContents && std::exchange(turnedOff_, {}) == button->app.id;
    PauseHover();
    folderPress_.Finish(L"replaced");
    menu_ = {};
    folderLookup_.reset();
    menuFolder_ = {};
    menuWindows_.clear();
    const RECT box = OnScreen(items_[number]);
    const App& app = button->app;
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return;
    menu_.pill = Window();
    std::memcpy(&menu_.ticket, guid.Data4, sizeof(menu_.ticket));
    menu_.id = app.id;
    menu_.launch = app.folder ? app.path : app.launch;
    menu_.pinGeneration = shown_.pinGeneration;
    if (keyboard) menu_.flags |= kKeyboard;
    if (app.folder) {
        if (!pins::ValidId(app.path)) return;
        folderPress_.Begin(app.id, keyboard ? GetTickCount() : released_, keyboard ? 0 : released_ - pressed_);
        if (closes) {
            // Before the lookup: a press that comes while one runs would take this for a folder on its way.
            folderPress_.Finish(L"toggle");
            menu_ = {};
            return ExpectPopup(false);
        }
        menu_.flags |= folderContents ? kFolder : kFolderMenu;
        if (options_.launches) menu_.flags |= kLaunch;
        folderWindows_.Update(running::Members(*button));
        const auto windows = running::FirstView(*button, folderWindows_.revision).Encode();
        if (running::IsRunning(app)) {
            auto page = menu_;
            page.id = folder_windows::kRunning;
            menu_.pagePid =
                pages::Open(Window(), options_, folderContents ? pages::Page::kFolder : pages::Page::kFolderMenu, edge_,
                            box, page.Encode(), app.name, &folderPress_, windows);
            ExpectPage(menu_.pagePid);
            return;
        }
        if (button->pinned && (folderContents ? bool(shown_.extract) : bool(shown_.change))) menu_.flags |= kPinned;
        ExpectPopup(true);
        return ReadFolder(
            app.path, [this, box, folderContents, name = app.name, ticket = menu_.ticket, windows](Folder view) {
                if (menu_.ticket != ticket || !there_ || !out_ || editing_ != edit::View::kEnd) return;
                menuFolder_ = std::move(view);
                if (!menuFolder_.complete) menu_.flags &= ~kPinned;
                if (!folderContents && (menu_.flags & kPinned) && shown_.extract && !menuFolder_.links.empty())
                    menu_.flags |= kUngroupAllowed;
                auto page = menu_;
                page.id = menuFolder_.Encode();
                menu_.pagePid =
                    pages::Open(Window(), options_, folderContents ? pages::Page::kFolder : pages::Page::kFolderMenu,
                                edge_, box, page.Encode(), name, &folderPress_, windows);
                ExpectPage(menu_.pagePid);
            });
    }
    for (const auto& window : button->windows) {
        if (windows_list::Current(window)) menuWindows_[window.handle] = {window.process, window.arrival};
    }
    menu_.windows = menuWindows_.size();
    if (button->pinned) menu_.flags |= kPinned;
    if (button->canPin && menu_.windows) menu_.flags |= kPinAllowed;
    if (shown_.customPins) menu_.flags |= kCustom;
    if (options_.launches && !app.launch.empty() && (menu_.windows || (button->pinned && button->windows.empty())))
        menu_.flags |= kLaunch;
    std::wstring label = app.name.empty() ? app.id : app.name;
    if (size_t slash = label.find_last_of(L"\\/"); slash != label.npos) label = label.substr(slash + 1);
    std::replace(label.begin(), label.end(), L'"', L' ');
    auto page = menu_;
    if (!pins::ValidId(page.id))
        page.id = L"|";
    else if ((page.flags & kLaunch) && pins::IsShortcut(app.launch) && !pins::Same(page.id, app.launch))
        page.id += L"|" + app.launch;  // paired Windows pin: inspect the link, not its host
    menu_.pagePid = pages::Open(Window(), options_, pages::Page::kApp, edge_, box, page.Encode(), label);
    ExpectPage(menu_.pagePid);
}

folder_drag::Destination Pill::DropAt(POINT screen) const {
    if (!there_ || !out_ || sliding_ || editing_ != edit::View::kEnd || !PtInRect(&place_, screen)) return {};
    for (int i = pages_.First(page_); i < pages_.End(page_); ++i) {
        const auto* button = AppAt(i);
        if (!button) continue;
        const auto box = OnScreen(items_[i]);
        if (!PtInRect(&box, screen)) continue;
        if (running::IsRunning(button->app)) return {.id = button->app.id, .box = box};
        if (!button->pinned) return {};
        const float share = Side() ? float(screen.y - box.top) / (box.bottom - box.top)
                                   : float(screen.x - box.left) / (box.right - box.left);
        return {button->app.id, button->app.folder && folder_drag::Middle(share), share > .5f, box};
    }
    return {};
}

// Where an app of `folder` goes that is let go at a point: to a pinned button, or without one beside its folder.
// Nothing where it stays: over that folder itself, and in a folder while the saved list cannot be edited.
std::optional<folder_drag::Destination> Pill::DropFrom(const std::wstring& folder, POINT screen) const {
    auto hit = shown_.dropAt ? shown_.dropAt(screen) : DropAt(screen);
    if (pins::Same(hit.id, folder) || (hit.into && !shown_.editFolder)) return std::nullopt;
    if (pins::Same(hit.id, folder_windows::kRunningId)) return folder_drag::Destination{};
    return hit;
}

// The page draws the app that it carries. The bar tells it what letting go there would do. It lights the folder that
// would take the app in as it does for a button dragged onto one, and over a screen it shows where the window would go.
UINT_PTR Pill::Carried(folder_drag::Held held, UINT_PTR ticket) {
    using namespace folder_drag;
    const int from = ticket && ticket == menu_.ticket && (menu_.flags & app_menu::kFolder) ? AppItem(menu_.id) : -1;
    if (from < 0) return 0;
    carried_ = {ticket, held.at, GetTickCount64()};
    const Button& folder = *AppAt(from);
    const auto member = std::find_if(folder.windows.begin(), folder.windows.end(), [&](const AppWindow& window) {
        return held.window && window.handle == held.window;
    });
    const AppWindow* window = member == folder.windows.end() ? nullptr : &*member;
    const AppWindow* last = window ? HeldOver(held.at, folder, window) : nullptr;
    const bool aimed = Aim(last, held.at);
    // An app without a shortcut to it, and one of a folder that holds other things as well, stay where they are.
    const bool goes = !last && (running::IsRunning(folder.app) ? window && running::MayPin(folder, window->arrival)
                                                               : bool(menu_.flags & app_menu::kPinned));
    const auto hit = goes ? DropFrom(menu_.id, held.at) : std::nullopt;
    const std::wstring into = hit && hit->into ? hit->id : L"";
    shown_.receive ? shown_.receive(into) : Receive(into);
    if (aimed) {
        SetTimer(Window(), pill_detail::kReceiveTimer, kSilentMs, nullptr);
        return Spot{Landing::kScreen, held.at}.Pack();
    }
    const RECT box = hit && !hit->id.empty() ? hit->box : OnScreen(items_[from]);
    POINT at{(box.left + box.right) / 2, (box.top + box.bottom) / 2};
    if (!hit) return Spot{Landing::kBack, at}.Pack();
    if (!into.empty()) return Spot{Landing::kInto, at}.Pack();
    // Between two buttons, or behind its own folder.
    const bool after = hit->id.empty() || hit->after;
    if (Side())
        at.y = after ? box.bottom : box.top;
    else
        at.x = after ? box.right : box.left;
    return Spot{hit->id.empty() ? Landing::kBeside : Landing::kBetween, at}.Pack();
}

// A page asks again and again while it carries an app, and can end without a last word.
void Pill::Receive(const std::wstring& folder) {
    if (folder.empty())
        KillTimer(Window(), pill_detail::kReceiveTimer);
    else
        SetTimer(Window(), pill_detail::kReceiveTimer, kSilentMs, nullptr);
    if (std::exchange(receiving_, folder) != folder) Draw();
}

void Pill::MoveFromFolder(UINT message, WPARAM value, UINT_PTR ticket) {
    using namespace app_menu;
    using folder_book::Action;
    if (!ticket || ticket != menu_.ticket) return;
    const auto request = std::exchange(menu_, {});
    auto view = std::exchange(menuFolder_, {});
    // Where the bar answered late, the page does not know that the app was over a screen.
    if (message == kDrop && (value == kOnScreen || aim_)) {
        PlaceAimed();
        return;
    }
    const auto* button = AppAt(AppItem(request.id));
    if (!button || !button->app.folder || !(request.flags & kFolder) || request.pinGeneration != shown_.pinGeneration)
        return;
    const bool live = running::IsRunning(button->app);
    if (!live && (!(request.flags & kPinned) || !button->pinned || !shown_.editFolder || !view.complete ||
                  view.path != button->app.path))
        return;
    if (message == kReorder) {
        if (live || value > MAXDWORD || LOWORD(value) >= view.links.size() || HIWORD(value) >= view.links.size() ||
            LOWORD(value) == HIWORD(value))
            return;
        shown_.editFolder({Action::kSort, request.id, {}, std::move(view), LOWORD(value), HIWORD(value)});
        return;
    }
    // The app goes where the page has just asked about, which is what the user saw. A page that did not ask, as for a
    // touch, let go where the message was posted. Either way the page can supply neither a target ID nor a path.
    const DWORD where = GetMessagePos();
    const bool asked = carried_.ticket == ticket && GetTickCount64() - carried_.since < kSilentMs;
    const auto hit = DropFrom(request.id, asked ? carried_.at : POINT{short(LOWORD(where)), short(HIWORD(where))});
    shown_.receive ? shown_.receive({}) : Receive({});
    if (!hit) return;
    if (live) {
        if (!running::MayPin(*button, value)) return;
        for (const auto& w : button->windows) {
            DWORD process = 0;
            if (w.arrival != value || !GetWindowThreadProcessId(w.handle, &process) || process != w.process) continue;
            if (shown_.editFolder) {
                shown_.editFolder({hit->into ? Action::kCombine : Action::kKeep,
                                   w.app,
                                   hit->id,
                                   {},
                                   0,
                                   0,
                                   hit->after,
                                   w.handle,
                                   process,
                                   w.arrival});
            } else if (shown_.change && !hit->into) {
                // The first explicit pin can start a local list without promoting unverified hints.
                shown_.change(pins::Action::kPin, w.app, {});
            }
            return;
        }
    } else if (value < view.links.size()) {
        shown_.editFolder({hit->into ? Action::kTransfer : Action::kExtract, request.id, hit->id, std::move(view),
                           value, 0, hit->after});
    }
}

bool Pill::MenuMember(const AppWindow& window) const {
    const auto it = menuWindows_.find(window.handle);
    return it != menuWindows_.end() && it->second.process == window.process && it->second.arrival == window.arrival &&
           windows_list::Current(window);
}

// The page asks again before opening a document. An unchanged group name alone does not
// identify a replacement shortcut or a window that has since reused a handle.
bool Pill::MenuTarget(const app_menu::Request& request) const {
    using namespace app_menu;
    if (!(request.flags & kLaunch) || !options_.launches || !CanInvoke() ||
        request.pinGeneration != shown_.pinGeneration)
        return false;
    const auto* button = AppAt(AppItem(request.id));
    if (!button) return false;
    if (request.flags & (kFolder | kFolderMenu)) return button->app.folder && request.launch == button->app.path;
    if (button->app.folder || button->pinned != bool(request.flags & kPinned) || request.launch.empty() ||
        request.launch != button->app.launch)
        return false;
    if (!request.windows) return button->pinned && button->windows.empty();
    return std::any_of(button->windows.begin(), button->windows.end(),
                       [this](const AppWindow& window) { return MenuMember(window); });
}

void Pill::MenuCommand(app_menu::Command command, UINT_PTR ticket) {
    using namespace app_menu;
    if (!ticket || ticket != menu_.ticket) {
        if (command == Command::kOpen && options_.launches) MessageBeep(MB_ICONWARNING);
        return;
    }
    const auto request = std::exchange(menu_, {});
    const int item = AppItem(request.id);
    const Button* button = AppAt(item);
    if (command == Command::kOpen) {
        if (button && !button->app.folder && request.Owns(request.presented, ticket, shown_.pinGeneration) &&
            MenuTarget(request))
            OpenApp(*button);
        else if (options_.launches)
            MessageBeep(MB_ICONWARNING);
        return;
    }
    if (!button || !shown_.change) return;
    auto refocus = [&] {
        if (!(request.flags & kKeyboard)) return;
        TakeKeyboard();
        focused_ = AppItem(request.id);
        if (Focused() >= 0) access::Focused(Window(), Focused());
        Draw();
    };
    if (request.flags & (kFolder | kFolderMenu)) {
        if (request.pinGeneration != shown_.pinGeneration) return;
        if (running::IsRunning(button->app)) {
            // A running cell has no shortcut. Only a current member can become an explicit local pin.
            if (!(request.flags & kFolder) || WPARAM(command) < TakeOut(0)) return;
            const UINT_PTR arrival = WPARAM(command) - TakeOut(0);
            if (!running::MayPin(*button, arrival)) return;
            for (const auto& w : button->windows) {
                DWORD process = 0;
                if (w.arrival == arrival && GetWindowThreadProcessId(w.handle, &process) && process == w.process) {
                    shown_.change(pins::Action::kPin, w.app, {});
                    return refocus();
                }
            }
            return;
        }
        const auto view = std::exchange(menuFolder_, {});
        if (!(request.flags & kPinned) || !view.complete || !button->pinned || !button->app.folder ||
            view.path != button->app.path)
            return;
        // Unpin is exactly the normal app command. Only the explicit folder menu can send it.
        if (!(request.flags & kFolderMenu) || command != Command::kUnpin) {
            auto edit = folder_pins::Resolve(view, request.flags, command);
            if (edit.links.empty() || !shown_.extract) return;
            // Persist the remaining group just as a drop or the editor would. Hiding a link
            // behind a new pin alone makes it reappear when the app is later unpinned.
            if (shown_.editFolder) {
                using folder_book::Action;
                const bool all = command == Command::kUngroup;
                shown_.editFolder({all ? Action::kDissolve : Action::kExtract,
                                   request.id,
                                   {},
                                   view,
                                   all ? 0 : WPARAM(command) - TakeOut(0)});
                return refocus();
            }
            ReadFolder(view.path, [this, id = request.id, generation = request.pinGeneration, view,
                                   edit = std::move(edit)](Folder now) {
                if (generation == shown_.pinGeneration && view == now && shown_.extract)
                    shown_.extract(id, edit.links, edit.replace);
            });
            return refocus();
        }
    }
    switch (command) {
        case Command::kClose:
            if (button->app.folder || request.pinGeneration != shown_.pinGeneration) return;
            for (const auto& window : button->windows)
                if (MenuMember(window)) windows_list::CloseIt(window.handle);
            return;
        case Command::kPin:
            if ((request.flags & kPinAllowed) && !button->pinned && button->canPin &&
                request.pinGeneration == shown_.pinGeneration &&
                std::any_of(button->windows.begin(), button->windows.end(),
                            [this](const AppWindow& window) { return MenuMember(window); }))
                shown_.change(pins::Action::kPin, request.id, {});
            break;
        case Command::kUnpin:
            if ((request.flags & kPinned) && button->pinned && request.pinGeneration == shown_.pinGeneration)
                shown_.change(pins::Action::kUnpin, request.id, {});
            break;
        case Command::kRestore:
            if ((request.flags & kCustom) && request.pinGeneration == shown_.pinGeneration)
                shown_.change(pins::Action::kRestore, {}, {});
            break;
        default:
            return;
    }
    refocus();
}

bool Pill::AppKey(WPARAM key, LPARAM state) {
    if (press_.from >= 0) {
        if (key == VK_ESCAPE) CancelApp();
        return true;
    }
    if (key == VK_ESCAPE && focused_ >= 0) {
        SetFocus(nullptr);
        return true;
    }
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const bool first = !(state & (LPARAM(1) << 30));
    if (ctrl && shift && key == 'R' && shown_.customPins && shown_.change) {
        if (first) shown_.change(pins::Action::kRestore, {}, {});
        return true;
    }
    const bool menu = key == VK_APPS || (key == VK_F10 && shift);
    if (menu && focused_ >= 0 && items_[focused_].part == Part::kTray) {
        const auto& item = items_[focused_];
        if (first && CanInvoke() && out_ && !sliding_ && !Busy() && !tray_.Window())
            TrayMenu(shown_.tray[item.index], OnScreen(item));
        return true;
    }
    if (menu && focused_ >= 0 && items_[focused_].part == Part::kStart) {
        if (first && options_.launches && CanInvoke() && out_ && !sliding_ && !Busy() && !tray_.Window())
            launcher::Shell(launcher::Action::kStartMenu, monitor_, Window());
        return true;
    }
    if (menu && focused_ >= 0 && (items_[focused_].part == Part::kSign || items_[focused_].part == Part::kClock)) {
        if (first && out_ && !sliding_ && !Busy() && !tray_.Window()) SignAction(focused_, true, false);
        return true;
    }
    const Button* button = AppAt(focused_);
    if (!button) return false;
    if (menu) {
        if (first) AppMenu(focused_, true);
        return true;
    }
    if (!ctrl || !shown_.change) return false;
    if (key == 'P') {
        if (first && (button->pinned || (!button->app.folder && button->canPin &&
                                         std::any_of(button->windows.begin(), button->windows.end(),
                                                     [](const AppWindow& w) { return IsWindow(w.handle); }))))
            shown_.change(button->pinned ? pins::Action::kUnpin : pins::Action::kPin, button->app.id, {});
        return true;
    }
    const int step = key == (Side() ? VK_UP : VK_LEFT) ? -1 : key == (Side() ? VK_DOWN : VK_RIGHT) ? 1 : 0;
    if (!step) return false;
    if (const auto* next = AppAt(focused_ + step);
        next && next->pinned == button->pinned && !running::IsRunning(next->app) && !running::IsRunning(button->app))
        shown_.change(pins::Action::kMove, button->app.id, next->app.id);
    return true;
}

}  // namespace own
