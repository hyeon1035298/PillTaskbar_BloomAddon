// SPDX-License-Identifier: GPL-3.0-only
// PillPages.exe: prepares XAML, serves one request and exits when its page closes. own/build-pages.sh compiles
// this file in one unit with the add-on's source, right behind it, so it calls the add-on's own page builders. The
// add-on is not started: no hook, no symbol, nothing in another process.
//
// Usage: PillPages.exe folder|folder-menu|app|usage|song|call bottom|top|left|right <button: left top right bottom>
//                      <data folder> <usage file> <title> <encoded request> <bar window> <bar PID> <popup ticket>
//                      [the windows of a folder, own::folder_windows::FirstView]
//        PillPages.exe --wait <inherited pipe> <data folder> <DPI of the pill> prepares the island and reads the bar's
//                      folders before receiving that command.

#include "../src/popup_island.h"

#include <map>
#include <set>
#include <thread>

#include "../src/folder_drag.h"
#include "../src/folder_windows.h"
#include "../src/folder_mail.h"
#include "../src/folder_timing.h"
#include "../src/shortcut_identity.h"

#include "edge.h"
#include "names.h"
#include "../src/app_menu.h"
#include "../src/chat_request.h"
#include "../src/popups.h"
#include "audio_page.h"
#include "bloom_effects.h"
#include "read_ahead.h"
#include "values.h"

namespace pages {

namespace wux = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;

struct Call {
    std::wstring page, usageFile, title, what;
    own::Edge edge;
    RECT button;
    HWND bar;
    DWORD barPid;
    UINT_PTR ticket;
    std::wstring windows;

    // A page belongs to the exact bar that issued its ticket, not its replacement.
    bool SameBar() const {
        DWORD pid = 0;
        return bar && barPid && GetWindowThreadProcessId(bar, &pid) && pid == barPid;
    }

    bool Attached() const {
        return SameBar() && IsWindowVisible(bar) && ticket && GetPropW(bar, own::popups::kTicket) == HANDLE(ticket) &&
               (page != L"usage" || what.empty() ||
                GetPropW(bar, own::chat_request::kRevealed) == HANDLE(UINT_PTR(GetCurrentProcessId())));
    }

    bool AwaitReveal() const {
        if (page != L"usage" || what.empty()) return true;
        if (what.find_first_not_of(L"0123456789") != what.npos) return false;
        const auto name = own::chat_request::RevealEvent(barPid, what);
        host::Handle ready(OpenEventW(SYNCHRONIZE, FALSE, name.c_str()));
        return ready && WaitForSingleObject(ready.get(), own::chat_request::kRevealMs) == WAIT_OBJECT_0 && Attached();
    }

    bool Menu() const { return page == L"app" || page == L"folder" || page == L"folder-menu"; }

    std::optional<bool> MayPresent(HWND strip) const {
        if (!Menu()) return true;
        own::app_menu::Request request;
        if (!request.Read(what) || request.pill != bar) return false;
        return request.Current(strip);
    }
};

bool g_closing = false;
own::folder_timing::Timing g_timing;
ReadAhead g_ahead;
const Call* g_usage = nullptr;

// Called on the pipe thread. The bar belongs to this page's launch, not whichever bar is current now.
bool ConfirmT3Server(HWND pill, DWORD barPid, DWORD server) {
    auto belongs = [](HWND window, DWORD pid) {
        DWORD actual = 0;
        return window && pid && GetWindowThreadProcessId(window, &actual) && actual == pid;
    };
    auto find = [&](PCWSTR name, DWORD pid) -> HWND {
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, name, nullptr));)
            if (belongs(w, pid)) return w;
        return nullptr;
    };
    if (!server || !belongs(pill, barPid)) return false;
    HWND bar = find(own::kHostClass, barPid);
    wchar_t title[16]{};
    if (!bar || !GetWindowTextW(bar, title, ARRAYSIZE(title))) return false;
    DWORD owner = DWORD(wcstoull(title, nullptr, 10));
    if (!owner || std::to_wstring(owner) != title) return false;
    constexpr PCWSTR kHost = L"Bloom.Addon.pill-taskbar.Host";
    HWND host = find(kHost, owner);
    DWORD_PTR reply = 0;
    if (!host ||
        !SendMessageTimeoutW(host, WM_APP + 86, WPARAM(barPid), 0, SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                             own::chat_request::kConfirmMs, &reply) ||
        reply != server)
        return false;
    return belongs(pill, barPid) && find(own::kHostClass, barPid) == bar && find(kHost, owner) == host &&
           GetWindowTextW(bar, title, ARRAYSIZE(title)) && std::to_wstring(owner) == title;
}

bool ReadyForChat() {
    return !g_closing && g_usage && g_usage->Attached() && !folders::g_unloading && usage_detail::CanChat() &&
           usage_detail::Ours() && usage_detail::g_open->chatColumn && ai_sessions::g_wanted &&
           !folders::g_popup->selfClose && folders::g_popup->flyout && folders::g_popup->flyout.IsOpen();
}

bool RequestChat(HWND window, HWND sender, const COPYDATASTRUCT* packet) {
    if (!packet || !packet->lpData || packet->cbData % sizeof(wchar_t) ||
        packet->cbData > (7 + bloom_link::kMaxIdLength) * sizeof(wchar_t) || !ReadyForChat())
        return false;
    std::wstring key(static_cast<const wchar_t*>(packet->lpData), packet->cbData / sizeof(wchar_t));
    const bool codex = key.starts_with(L"codex:");
    if (!codex && !key.starts_with(L"claude:")) return false;
    const auto id = key.substr(codex ? 6 : 7);
    if (id.empty() || id.size() > bloom_link::kMaxIdLength ||
        !std::ranges::all_of(id, [](wchar_t c) { return c < 128 && (iswalnum(c) || c == L'-' || c == L'_'); }) ||
        !own::chat_request::Confirm(window, sender, packet))
        return false;
    return core::Post([window, codex, id = ai_sessions::Lower(id)] {
        if (!ReadyForChat()) return;
        SetForegroundWindow(window);
        usage_detail::ChatInPanel(codex, id);
    });
}

void ReadAppearance() {
    look::Update();
    auto& pill = settings::g.pill;
    pill.glass = Wh_GetIntSetting(L"pill.glass") && look::g_prefs.Glass() && bloom::SystemAllowsGlass();
    pill.tintOpacity = settings::Clamped(L"pill.tintOpacity", 0, 100);
    bloom::ui::tipLook = folders::LookOf;
    bloom::ui::RefreshTip(pill.glass);
}

void LoadSettings() {
    settings::Load();
    ReadAppearance();
    auto const& f = settings::g.folders;
    folders::g_look = {f.showLabels,   f.iconSize,        f.appSpacing, f.popupGap,
                       f.cornerRadius, f.cornerSmoothing, f.popupScale};
    folders::g_root = folders::ExpandPath(f.path.c_str());
}

// In pixels, as a folder draws it.
int IconSize(double scale) {
    const folders::Look look = folders::CurrentLook();
    return int(look.iconSize * folders::UiScale(look) * scale + 0.5);
}

void Restyle() {
    const auto accent = look::Accent();
    ReadValues(Folder());
    auto& pill = settings::g.pill;
    pill.uiStyle = bloom::StyleOf(settings::Text(L"pill.uiStyle"));
    pill.theme = settings::Theme(settings::Choice(L"pill.theme", {L"system", L"dark", L"light"}));
    ReadAppearance();
    if (g_closing || !folders::g_popup) return;
    auto& p = *folders::g_popup;
    // Folder and menu tiles keep their original brushes. Only change the ground in
    // place if their foreground still matches it.
    if (!sheet::Ours() && !usage_detail::Ours() && p.skin) {
        const auto& old = *p.skin;
        const auto& next = folders::LookOf(settings::Dark());
        if (accent != look::Accent() || old.style != next.style || old.dark != next.dark || old.text != next.text ||
            old.dim != next.dim || old.faint != next.faint || old.tile != next.tile || old.tileOn != next.tileOn ||
            old.tileOnHover != next.tileOnHover) {
            g_closing = true;
            return;
        }
    }
    if (!p.material) return;
    if (sheet::Ours())
        sheet::g_open->look = sheet::Inked(folders::LookOf(true));
    else
        p.skin = &folders::LookOf(!p.light);
    p.material(*p.skin);
    if (usage_detail::Ours()) {
        auto& open = *usage_detail::g_open;
        open.look = p.skin;
        open.tones = bloom::TonesFor(*p.skin, look::Accent());
        open.palette = usage_detail::PaletteOn(p.skin->region.fill, false);
        if (open.chatCard) open.chatCard.Background(bloom::ui::Brush(p.skin->region.fill));
        if (open.popover.card)
            open.popover.card.Background(settings::g.pill.glass ? bloom::ui::Brush(p.skin->region.fill)
                                                                : bloom::ui::Brush(p.skin->menu));
        usage_detail::Refresh();
    }
}

LRESULT CALLBACK StripProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == own::popups::kAppearance) {
        core::Guard(L"Page appearance", Restyle);
        return 0;
    }
    if (message == WM_COPYDATA) {
        try {
            return RequestChat(window, HWND(wp), reinterpret_cast<const COPYDATASTRUCT*>(lp));
        } catch (...) {
            return 0;
        }
    }
    if (message == WM_CLOSE || own::popups::Dismiss(window, message, wp, lp)) {
        // Keep the island and the loop's timer alive until XAML has finished hiding.
        g_closing = true;
        return 0;
    }
    if (message == WM_DESTROY) {
        own::popups::Publish(window, nullptr);
        PostQuitMessage(0);
    }
    return DefWindowProcW(window, message, wp, lp);
}

// Pages find their place from a strip spanning the pill's edge, as from the taskbar.
RECT PlaceStrip(const Call& call) {
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&call.button, MONITOR_DEFAULTTONEAREST), &monitor);
    auto strip = monitor.rcMonitor;
    switch (call.edge) {
        case own::Edge::kTop:
            strip.bottom = call.button.bottom + (call.button.top - strip.top);
            break;
        case own::Edge::kLeft:
            strip.right = call.button.right + (call.button.left - strip.left);
            break;
        case own::Edge::kRight:
            strip.left = call.button.left - (strip.right - call.button.right);
            break;
        default:
            strip.top = call.button.top - (strip.bottom - call.button.bottom);
            break;
    }
    return strip;
}

struct Island : own::popup::Island {
    wuxc::Grid root{nullptr};

    Island() {
        Create(GetModuleHandleW(nullptr), own::kPageClass, StripProc);
        root = wuxc::Grid();
        Show(root);
    }

    void Size(RECT box) {
        const int width = box.right - box.left, height = box.bottom - box.top;
        SetWindowPos(strip, nullptr, box.left, box.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(child, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
};

// A single write fits the pipe's buffer. The reader blocks until a press or the loss of
// the bar, while the STA dispatches XAML messages without a timer.
struct Opening {
    HANDLE reader;
    wchar_t line[own::kPageCommandChars];

    static DWORD WINAPI Read(void* state) {
        auto& request = *static_cast<Opening*>(state);
        DWORD bytes = 0;
        return ReadFile(request.reader, request.line, sizeof(request.line), &bytes, nullptr) && bytes &&
               bytes % sizeof(wchar_t) == 0 && request.line[bytes / sizeof(wchar_t) - 1] == 0;
    }

    bool Wait() {
        DWORD flags = 0;
        if (!GetHandleInformation(reader, &flags) || !(flags & HANDLE_FLAG_INHERIT) ||
            !SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0) || GetFileType(reader) != FILE_TYPE_PIPE)
            return false;
        host::Handle pipe(reader);
        host::Handle thread(CreateThread(nullptr, 0, Read, this, 0, nullptr));
        if (!thread) return false;
        HANDLE done = thread.get();
        while (MsgWaitForMultipleObjectsEx(1, &done, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.message == WM_QUIT) g_closing = true;
                if (g_closing) break;
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            // PeekMessage can dispatch a sent WM_CLOSE without finding a queued message.
            // Exit with the blocked reader so the bar sees a broken pipe on the next press.
            if (g_closing) TerminateProcess(GetCurrentProcess(), 0);
        }
        DWORD received = 0;
        return GetExitCodeThread(done, &received) && received == 1;
    }
};

// A window's arrival belongs to this specific bar. Checking just its HWND would allow a
// re-created window in the same process to inherit an open menu.
std::optional<UINT_PTR> FolderStatus(const own::app_menu::Request& request, HWND window, ULONGLONG deadline = 0) {
    return request.Query(own::folder_windows::kQuery, WPARAM(window), deadline);
}

// Both extracted links and links still in a folder must describe the current shortcut.
// Neither the old .appids entry nor a shared host executable identifies a profile's documents.
folders::AppMenuTarget MenuTarget(const own::app_menu::Request& request,
                                  DWORD barPid,
                                  const std::wstring& path,
                                  const std::wstring& id,
                                  HWND window = nullptr,
                                  uint64_t arrival = 0) {
    namespace identity = own::identity;
    if (!(request.flags & own::app_menu::kLaunch) || bool(window) != bool(arrival)) return {};
    auto check = [barPid, strip = folders::g_folderTaskbar,
                  owner = own::app_menu::Request{request.pill, request.ticket}, window, arrival](bool display = false) {
        const auto deadline = display ? 0 : GetTickCount64() + own::popups::kComingHoldMs;
        DWORD actual = 0;
        if (!GetWindowThreadProcessId(owner.pill, &actual) || actual != barPid || !IsWindowVisible(owner.pill))
            return false;
        const auto live = owner.Current(strip, deadline);
        if (!live.value_or(display)) return false;
        if (!window) return true;
        const auto status = FolderStatus(owner, window, deadline);
        return status ? *status / 2 == arrival : display;
    };
    if (!check(true)) return {};
    auto current = [check] {
        if (check()) return true;
        MessageBeep(MB_ICONWARNING);
        return false;
    };
    auto appId = identity::Named(id);
    if (path.empty() || _wcsicmp(PathFindExtensionW(path.c_str()), L".lnk")) return {appId, current};

    // Keep the link itself as the launch address. Comparing its contents also detects a
    // replaced shortcut with the same path, AppID and program but different arguments.
    auto contents = [path] {
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            return std::string{};
        return own::ReadFileText(path);
    };
    auto bytes = std::make_shared<const std::string>(contents());
    if (bytes->empty()) return {};
    own::identity::Shortcut link;
    const bool program = identity::ReadShortcut(path, link);
    if (!id.empty() && (!program || !identity::MatchesPin(link, id))) return {};
    if (!link.appsItem.empty())
        appId = identity::Named(link.appsItem);
    else if (!link.explicitId.empty())
        appId = identity::Named(link.explicitId);
    else if (program && appId.empty() && !link.arguments)
        appId = identity::Named(identity::ResolvedId(path));
    if (!check(true) || contents() != *bytes) return {};
    auto sameShortcut = [bytes, contents] {
        if (contents() == *bytes) return true;
        MessageBeep(MB_ICONWARNING);
        return false;
    };
    auto unchanged = [current, sameShortcut] { return current() && sameShortcut(); };
    return {appId, unchanged, sameShortcut};
}

void PresentApp(const Call& call,
                const wux::FrameworkElement& anchor,
                bool top,
                UINT& closeDelay,
                const own::app_menu::Request& request,
                const folders::AppMenuTarget& target) {
    namespace ui = bloom::ui;
    using namespace own::app_menu;
    // The injected add-on's loose-app action pins through the shell. Only reuse its presentation here.
    auto& popup = folders::NewPopup(folders::kLooseFolder, anchor);
    std::vector<ui::MenuItem> rows;
    auto press = [window = request.pill, ticket = request.ticket](Command command) {
        return folders::MenuPress(
            [=](const std::wstring&) { PostMessageW(window, kCommand, WPARAM(command), LPARAM(ticket)); });
    };
    if (!target.appId.empty()) {
        const double side = popup.skin->size.icon * folders::MenuScale(popup.look);
        const double scale = anchor.XamlRoot().RasterizationScale();
        const auto documents = folders::AppDocuments(target.appId, int(side * scale + 0.5), 8);
        if (!documents.empty()) {
            rows.push_back(ui::MenuCaption(Tr(L"최근 항목", L"Recent")));
            for (const auto& doc : documents)
                rows.push_back({.words = doc.label,
                                .glyph = L"\xE8A5",
                                .icon = folders::MenuPicture(doc.icon, doc.iconSize, side),
                                .action = folders::AppMenuJob(target.current, [doc] { folders::OpenDocument(doc); })});
            rows.push_back(ui::MenuRule());
        }
    }
    rows.push_back({.words = call.title.substr(call.title.find(L' ') + 1),
                    .glyph = L"\xE7AC",
                    .usable = bool(target.current),
                    .action = folders::MenuPress([window = request.pill, ticket = request.ticket,
                                                  same = target.sameShortcut, &closeDelay](const std::wstring&) {
                        // Keep the strip alive for the bar's final validation even after the worker returns.
                        closeDelay = own::popups::kComingHoldMs;
                        auto open = [=] {
                            if (same && !same()) return;
                            if (!PostMessageW(window, kCommand, WPARAM(Command::kOpen), LPARAM(ticket)))
                                MessageBeep(MB_ICONWARNING);
                        };
                        if (same)
                            folders::StartJob(open);
                        else
                            open();
                    })});
    if (request.flags & kPinned)
        rows.push_back({.words = Tr(L"작업표시줄에서 고정 해제", L"Unpin from taskbar"),
                        .glyph = L"\xE77A",
                        .action = press(Command::kUnpin)});
    else if (request.flags & kPinAllowed)
        rows.push_back(
            {.words = Tr(L"작업표시줄에 고정", L"Pin to taskbar"), .glyph = L"\xE718", .action = press(Command::kPin)});
    if (request.windows)
        rows.push_back(
            {.words = request.windows > 1 ? Tr(L"모든 창 닫기", L"Close all windows") : Tr(L"창 닫기", L"Close window"),
             .glyph = L"\xE711",
             .action = press(Command::kClose)});
    if (request.flags & kCustom) {
        const auto restorePins = Tr(L"Windows 작업표시줄 고정 앱 가져오기", L"Use Windows pinned apps");
        rows.push_back(ui::MenuRule());
        rows.push_back(
            {.words = restorePins, .note = L"Ctrl+Shift+R", .glyph = L"\xE777", .action = press(Command::kRestore)});
    }
    folders::FillMenu(popup, rows, folders::MenuKind::kApp, folders::PlaceAt(anchor, top));
    folders::Present(popup, anchor, top, 0);
}

bool CanShowDeferredMenu(const Call& call, DWORD before) {
    return !g_closing && call.Attached() && own::app_menu::KeptForeground(before, GetForegroundWindow(), call.barPid);
}

void ShowApp(const Call& call, const wux::FrameworkElement& anchor, bool top, UINT& closeDelay) {
    using namespace own::app_menu;
    Request request;
    if (!request.Read(call.what) || request.pill != call.bar || (request.flags & (kFolder | kFolderMenu))) return;
    std::wstring id = request.id, path;
    if (const auto split = id.find(L'|'); split != id.npos) {
        path = id.substr(split + 1);
        id.resize(split);
    } else if (own::identity::DrivePath(id) && !_wcsicmp(PathFindExtensionW(id.c_str()), L".lnk")) {
        path = std::exchange(id, {});
    }
    if (path.empty() || _wcsicmp(PathFindExtensionW(path.c_str()), L".lnk"))
        return PresentApp(call, anchor, top, closeDelay, request, MenuTarget(request, call.barPid, path, id));

    // A pinned shortcut can live on a sleeping drive. Read both the initial snapshot and the
    // selection-time comparison on the folder worker; only the live page can build XAML.
    folders::StartJob([request, path, id, call, weak = winrt::make_weak(anchor), top, &closeDelay,
                       before = ProcessOf(GetForegroundWindow())] {
        auto target = MenuTarget(request, call.barPid, path, id);
        folders::RunOnTaskbar([request, call, weak, top, &closeDelay, before, target = std::move(target)] {
            if (!CanShowDeferredMenu(call, before)) return;
            if (auto button = weak.get()) PresentApp(call, button, top, closeDelay, request, target);
        });
    });
}

// PillPages owns no shell hook. Ask the opening pill which of the visible windows belong to this
// folder on this monitor. Re-read only on a membership change, not on every iteration of the timer.
struct FolderView {
    own::app_menu::Request request;
    own::app_menu::Folder folder;
    own::app_menu::FolderOrder order;
    UINT_PTR revision = 0;
    int iconSize = 0;
    std::map<HWND, UINT_PTR> shown;
    std::set<UINT_PTR> pinnable;
    std::optional<own::folder_windows::FirstView> first;  // from the request, for one read

    std::optional<UINT_PTR> Query(HWND window = nullptr) const { return FolderStatus(request, window); }

    bool Current(HWND window) const {
        auto it = shown.find(window);
        return it != shown.end() && Query(window).value_or(0) / 2 == it->second;
    }

    // The folder's windows now, or nothing while the bar gives no complete answer.
    std::optional<own::folder_windows::FirstView> Ask() const {
        own::folder_windows::FirstView view;
        const auto next = Query();
        if (!next) return std::nullopt;
        view.revision = *next;
        if (!view.revision || view.revision == revision) return view;
        for (auto& w : own::windows_list::Read()) {
            const auto status = Query(w.handle);
            if (!status) return std::nullopt;
            if (*status) view.windows.push_back({w.handle, *status, std::move(w.app), std::move(w.path)});
        }
        if (Query() != next) return std::nullopt;  // never mix identities from two different views
        return view;
    }

    bool Read() {
        const auto next = first ? std::exchange(first, std::nullopt) : Ask();
        if (!next) return false;
        if (!next->revision) {
            g_closing = true;
            return false;
        }
        if (next->revision == revision) return false;
        g_ahead.NextView();
        folders::Running state;
        std::map<HWND, UINT_PTR> members;
        std::set<UINT_PTR> canPin;
        const bool loose = folders::IsLoose(folder.path);
        for (const auto& w : next->windows) {
            if (w.app.empty()) continue;
            const UINT_PTR arrival = w.status / 2;
            members.emplace(w.window, arrival);
            if (w.status & own::folder_windows::kPinnable) canPin.insert(arrival);
            const auto key = folders::Upper(own::identity::WindowKey(w.app, w.path));
            if (key.empty()) continue;
            state.windows.emplace(w.window, key);
            if (!loose) continue;
            auto app = g_ahead.App(w.app, w.path, iconSize);
            app.key = key;
            app.order = arrival;
            app.window = w.window;
            state.loose.emplace(w.window, std::move(app));
        }
        AcquireSRWLockExclusive(&folders::g_lock);
        folders::g_running.windows.swap(state.windows);
        folders::g_running.loose.swap(state.loose);
        ReleaseSRWLockExclusive(&folders::g_lock);
        shown.swap(members);
        pinnable.swap(canPin);
        revision = next->revision;
        if (!g_timing.values[own::folder_timing::kMembers]) {
            g_timing.values[own::folder_timing::kWindows] = LONGLONG(next->windows.size());
            g_timing.Stamp(own::folder_timing::kMembers);
        }
        return true;
    }

    folders::PopupModel Model() const {
        auto model = folders::LoadPopupModel(folder.path, iconSize);
        if (!folders::IsLoose(folder.path)) {
            std::erase_if(model.items, [&](const auto& item) {
                return std::binary_search(folder.outside.begin(), folder.outside.end(), item.fileName);
            });
            std::stable_sort(model.items.begin(), model.items.end(),
                             [&](const auto& a, const auto& b) { return order.Index(a.path) < order.Index(b.path); });
        }
        return model;
    }

    void Refresh() {
        if (!revision || g_closing || !folders::g_popup) return;
        const auto current = folders::g_popupShown;
        auto open = [current] {
            const auto& p = folders::g_popup;
            return p && current == folders::g_popupShown && p->flyout && p->flyout.IsOpen() && !p->selfClose &&
                   !p->down;
        };
        if (!open()) return;
        // A context menu keeps the identities it opened with. Never retarget its actions at a new occupant.
        if (!folders::g_popup->canvas && (request.flags & own::app_menu::kFolder)) {
            if (Query() == 0) g_closing = true;
            return;
        }
        if (!Read() || !open()) return;
        auto& popup = *folders::g_popup;
        if (!popup.canvas) {
            if (folders::IsLoose(folder.path) && shown.empty()) g_closing = true;
            return;
        }
        auto model = Model();
        if (!open()) return;
        if (model.items.empty())
            folders::HideSelf(popup);
        else
            folders::FillCells(popup, std::move(model));
    }
};

// Only a page started by this copy of the bar can submit an edit. Keep the process
// alive as an identity, not the popup or its XAML objects, across the worker call.
void EnableEdits(const Call& call,
                 const FolderView& view,
                 folders::LocalFolderActions& actions,
                 const wux::FrameworkElement& anchor,
                 bool top) {
    const auto strip = folders::g_folderTaskbar;
    const auto pid = call.barPid;
    DWORD here = 0, there = 0;
    if (!call.Attached() || !ProcessIdToSessionId(GetCurrentProcessId(), &here) || !ProcessIdToSessionId(pid, &there) ||
        here != there)
        return;
    auto bar = std::make_shared<host::Handle>(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
    wchar_t file[MAX_PATH];
    DWORD size = ARRAYSIZE(file);
    if (!*bar || !QueryFullProcessImageNameW(bar->get(), 0, file, &size) ||
        !host::EqualsNoCase(file, host::JoinPath(host::ExeDir(), own::kPillProgram)) ||
        !own::chat_request::SameUser(bar->get()))
        return;
    const auto live = [bar, pill = call.bar, pid] {
        DWORD owner = 0;
        return WaitForSingleObject(bar->get(), 0) == WAIT_TIMEOUT && GetWindowThreadProcessId(pill, &owner) &&
               owner == pid;
    };
    const auto request = own::app_menu::Request{call.bar, view.request.ticket};
    if (!live() || !request.Current(strip).value_or(true)) return;
    const auto target = own::folder_mail::FindFolder(Folder(), pid, view.folder.path);
    if (!target) return;
    // LostFocus can run after another menu has taken the ticket. The edit is addressed to the
    // original bar and the exact folder revision, independently of the active menu.
    actions.canEdit = live;
    actions.rename = [live, edit = *target, weak = winrt::make_weak(anchor), top, call](const std::wstring& text) {
        if (edit.Rename(text, live)) return;
        if (live() && edit.Refresh() && folders::RunOnTaskbar([weak, top, text, path = edit.path, call] {
                auto button = weak.get();
                if (!button || g_closing || !call.Attached() || !own::app_menu::CanRetryRename(GetForegroundWindow())) {
                    MessageBeep(MB_ICONWARNING);
                    return;
                }
                auto& popup = folders::MakeRenamePopup(path, button);
                popup.name.Text(text);
                folders::Present(popup, button, top, 0);
            }))
            return;
        MessageBeep(MB_ICONWARNING);
    };
    const auto current = [live, request, strip] {
        return live() && request.Current(strip, GetTickCount64() + own::popups::kComingHoldMs).value_or(false);
    };
    const auto& r = call.button;
    const POINT center{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    actions.icon = [current, edit = *target, center] {
        if (!current()) return;
        folders::WithOwnerWindow(
            [&](HWND owner) {
                wchar_t path[MAX_PATH]{};
                int index = 0;
                auto ext = PathFindExtensionW(edit.icon.c_str());
                if (!_wcsicmp(ext, L".ico") || !_wcsicmp(ext, L".dll") || !_wcsicmp(ext, L".exe")) {
                    lstrcpynW(path, edit.icon.c_str(), MAX_PATH);
                    index = edit.index;
                } else {
                    ExpandEnvironmentStringsW(L"%SystemRoot%\\System32\\imageres.dll", path, MAX_PATH);
                }
                if (!PickIconDlg(owner, path, MAX_PATH, &index)) return;
                wchar_t expanded[MAX_PATH];
                const auto count = ExpandEnvironmentStringsW(path, expanded, MAX_PATH);
                if (!count || count > MAX_PATH || !edit.ChangeIcon(expanded, index, current))
                    MessageBeep(MB_ICONWARNING);
            },
            center);
    };
}

// ShowAt can raise Opened before it returns, so the stamp is asked for first.
void PresentTimed(folders::Popup& popup, const wux::FrameworkElement& anchor, bool top) {
    folders::Keep(popup, popup.flyout.Opened(winrt::auto_revoke,
                                             [](auto&&, auto&&) { g_timing.Stamp(own::folder_timing::kOpened); }));
    folders::Present(popup, anchor, top, 0);
    g_timing.Stamp(own::folder_timing::kShown);
}

void ShowFolder(const Call& call,
                const wux::FrameworkElement& anchor,
                bool top,
                double scale,
                folders::LocalFolderActions& actions,
                FolderView& live) {
    using namespace own::app_menu;
    const bool menu = call.page == L"folder-menu";
    Request request;
    auto& view = live.folder;
    if (!request.Read(call.what) || request.pill != call.bar ||
        (request.flags & (kFolder | kFolderMenu)) != (menu ? kFolderMenu : kFolder) || !view.Read(request.id))
        return;
    const bool running = folders::IsLoose(view.path);
    if (running && (request.flags & (kPinned | kUngroupAllowed))) return;
    live.request = request;
    if (own::folder_windows::FirstView given; !call.windows.empty() && given.Read(call.windows))
        live.first = std::move(given);
    if (!menu) live.iconSize = IconSize(scale);
    if (!live.Read()) return;
    actions.current = [&live](HWND window) { return live.Current(window); };
    if (!running && !menu) {
        live.order.Read(view);
        actions.itemKeys = [notes = own::identity::ReadNotes(view.path)](const std::wstring& dir,
                                                                         const std::wstring& name) {
            const auto it = notes.find(name);
            return g_ahead.Keys(dir + L"\\" + name, it == notes.end() ? L"" : it->second);
        };
    }
    const auto send = [window = request.pill, ticket = request.ticket](WPARAM command) {
        PostMessageW(window, kCommand, command, LPARAM(ticket));
    };
    actions.launches = (request.flags & kLaunch) != 0;
    if (actions.launches && !menu) {
        actions.menuTarget = [pid = call.barPid, owner = Request{request.pill, request.ticket, kLaunch}](
                                 const std::wstring& path, const std::wstring& id, HWND window, uint64_t arrival) {
            return MenuTarget(owner, pid, path, id, window, arrival);
        };
    }
    if (running && !menu) {
        actions.canPin = [&live](uint64_t arrival) { return live.pinnable.contains(arrival); };
        actions.pin = [send](uint64_t arrival) { send(TakeOut(arrival)); };
    }
    if (menu) {
        if (running && !actions.launches) return;
        if (!running && (request.flags & kPinned) && (request.flags & kUngroupAllowed))
            EnableEdits(call, live, actions, anchor, top);
        if (request.flags & kPinned) actions.unpin = [send] { send(WPARAM(Command::kUnpin)); };
        if (request.flags & kUngroupAllowed) actions.ungroup = [send] { send(WPARAM(Command::kUngroup)); };
        return PresentTimed(folders::MakeFolderMenu(view.path, anchor, top, folders::PlaceAt(anchor, top)), anchor,
                            top);
    }
    const auto drag = [&call, &live](UINT message, WPARAM value) {
        // Windows can refuse this page the foreground. The press that holds the item is the user's all the same.
        return !g_closing && call.Attached() && live.Query() == live.revision &&
               (folders::HoldsCell() || folders::OnThisThread(GetForegroundWindow())) &&
               PostMessageW(live.request.pill, message, value, LPARAM(live.request.ticket));
    };
    actions.over = [&live](HWND window, POINT at) -> folders::LandingSpot {
        using own::folder_drag::Landing;
        const auto answer = live.request.Query(kCarried, own::folder_drag::Held{at, window}.Pack());
        const auto spot = own::folder_drag::Spot::Read(answer.value_or(0));
        switch (spot.landing) {
            case Landing::kBack:
                return {folders::Landing::Cancel, spot.at};
            case Landing::kInto:
                return {folders::Landing::Into, spot.at};
            case Landing::kBetween:
                return {folders::Landing::Pin, spot.at};
            case Landing::kBeside:
                return {folders::Landing::TakeOut, spot.at};
            case Landing::kScreen:
                return {folders::Landing::Screen};
            default:
                return {};
        }
    };
    actions.place = [drag, pid = call.barPid] {
        AllowSetForegroundWindow(pid);  // the bar brings the window to the front
        return drag(kDrop, kOnScreen);
    };
    if (running) {
        actions.drop = [&live, drag](const std::wstring&, uint64_t arrival) {
            return live.pinnable.contains(arrival) && drag(kDrop, arrival);
        };
    } else if (request.flags & kPinned) {
        actions.canTakeOut = [&live](const std::wstring& path) { return live.order.Index(path) != SIZE_MAX; };
        actions.takeOut = [&live, send](const std::wstring& path) {
            if (auto index = live.order.Index(path); index != SIZE_MAX) send(TakeOut(index));
        };
        actions.drop = [&live, drag](const std::wstring& path, uint64_t) {
            const auto index = live.order.Index(path);
            return index != SIZE_MAX && drag(kDrop, index);
        };
        actions.reorder = [&live, drag](const std::wstring& from, const std::wstring& to) {
            const WPARAM move = live.order.Move(from, to);
            return move && drag(kReorder, move);
        };
    }
    actions.label = [size = live.iconSize](const std::wstring& path) { return g_ahead.File(path, size).label; };
    actions.look = [](const std::wstring& path, int size) { return g_ahead.File(path, size); };
    actions.appLook = [](const folders::LooseWindow& app, int size) { return g_ahead.AppLook(app, size); };
    auto model = live.Model();
    g_timing.Stamp(own::folder_timing::kModel);
    g_timing.values[own::folder_timing::kItems] = LONGLONG(model.items.size());
    g_timing.values[own::folder_timing::kAhead] = g_ahead.Served(model);
    g_timing.values[own::folder_timing::kAheadCpu] = g_ahead.CpuMs();
    if (!model.items.empty()) PresentTimed(folders::MakeFolderPopup(std::move(model), anchor), anchor, top);
}

// A page has no meter of its own. Its file worker also supplies the icons of hidden cards.
struct UsageSnapshot {
    std::shared_ptr<const usage::Model> model;
    std::list<usage::IconFile> icons;

    void Read(std::shared_ptr<const usage::Model> next, HANDLE stop) {
        model = std::move(next);
        if (!model) return;
        for (const auto& a : model->accounts) {
            if (WaitForSingleObject(stop, 0) != WAIT_TIMEOUT) return;
            if (!a.icon.empty() && std::ranges::find(icons, a.icon, &usage::IconFile::path) == icons.end())
                icons.push_back(usage::ReadIconFile(a.icon));
        }
    }

    void Apply() {
        usage::g_icons = std::move(icons);
        usage::OnModel(std::move(model));
    }
};

// The flyout owns the watch, not the helper's message loop (which outlives it).
struct UsageWatch {
    std::shared_ptr<winrt::handle> stop = std::make_shared<winrt::handle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    UsageSnapshot initial;
    std::string last;
    bool started = false;

    // Load before publishing the strip so the flyout never shows an empty card.
    bool Prepare(const Call& call) {
        const auto name = host::FileName(call.usageFile);
        if (!*stop || Folder().empty() || host::DirName(call.usageFile).empty() || name.empty()) return false;
        prefs::g_dir = Folder();
        usage::g_dir = host::DirName(call.usageFile);
        usage::g_bloom = host::DirName(usage::g_dir);
        usage::g_preloadedIcons = true;
        usage::ReadHidden();
        usage::ReadAndPost(last, stop->get(), name.c_str(),
                           [&](auto model) { initial.Read(std::move(model), stop->get()); });
        return bool(initial.model);
    }

    ~UsageWatch() { Stop(); }
    void Stop() const {
        if (*stop) SetEvent(stop->get());
    }

    bool Start(const Call& call, uint32_t opening) {
        if (started || g_closing || !call.Attached() || !usage_detail::Ours() || folders::g_popupShown != opening ||
            folders::g_popup->selfClose || !folders::g_popup->flyout || !folders::g_popup->flyout.IsOpen() ||
            WaitForSingleObject(stop->get(), 0) != WAIT_TIMEOUT)
            return false;
        std::thread([stop = stop, call, opening, last = std::move(last)]() mutable {
            core::Guard(L"Usage file", [&] {
                const auto name = host::FileName(call.usageFile);
                usage::WatchFile(
                    stop->get(), name.c_str(),
                    [&](auto model) {
                        if (WaitForSingleObject(stop->get(), 0) != WAIT_TIMEOUT) return;
                        auto next = std::make_shared<UsageSnapshot>();
                        next->Read(std::move(model), stop->get());
                        core::Post([stop, call, opening, next] {
                            if (g_closing || folders::g_unloading ||
                                WaitForSingleObject(stop->get(), 0) != WAIT_TIMEOUT || !call.Attached() ||
                                !usage_detail::Ours() || folders::g_popupShown != opening ||
                                folders::g_popup->selfClose || !folders::g_popup->flyout ||
                                !folders::g_popup->flyout.IsOpen())
                                return;
                            next->Apply();
                        });
                    },
                    std::move(last));
            });
        }).detach();
        started = true;
        return true;
    }
};

void ShowUsage(const Call& call,
               HWND strip,
               const wux::FrameworkElement& anchor,
               bool top,
               std::shared_ptr<UsageWatch> watch) {
    if (!watch || usage_detail::Ours()) return;
    watch->initial.Apply();
    usage_detail::Toggle(strip, anchor, top);
    if (!usage_detail::Ours() || !folders::g_popup->flyout) return;
    auto& popup = *folders::g_popup;
    auto start = [watch, &call, strip, opening = folders::g_popupShown] {
        if (watch->Start(call, opening) && SetPropW(strip, own::chat_request::kPill, call.bar)) g_usage = &call;
    };
    folders::Keep(
        popup, popup.flyout.Closed(winrt::auto_revoke, [watch, strip, opening = folders::g_popupShown](auto&&, auto&&) {
            watch->Stop();
            if (opening != folders::g_popupShown) return;
            RemovePropW(strip, own::chat_request::kPill);
            g_usage = nullptr;
        }));
    folders::Keep(popup, popup.flyout.Opened(winrt::auto_revoke, [start](auto&&, auto&&) { start(); }));
    if (popup.flyout.IsOpen()) start();
}

bool Open(HWND window, uint32_t& watched) {
    if (!folders::g_popup || !folders::g_popup->flyout) {
        if (std::exchange(watched, 0u)) own::popups::Publish(window, nullptr);
        return false;
    }
    auto& popup = *folders::g_popup;
    const bool open = popup.flyout.IsOpen();
    // A folder can be replaced by an app menu on the same strip. Each flyout owns its revokers.
    if (watched != folders::g_popupShown) {
        watched = folders::g_popupShown;
        folders::Keep(popup, popup.flyout.Opened(winrt::auto_revoke,
                                                 [window](auto&&, auto&&) { own::popups::Publish(window, window); }));
        folders::Keep(popup, popup.flyout.Closed(winrt::auto_revoke,
                                                 [window](auto&&, auto&&) { own::popups::Publish(window, nullptr); }));
        // ShowAt can already have raised Opened. Do not clear the flag on Closing: it can be cancelled.
        own::popups::Publish(window, open ? window : nullptr);
    }
    if (open && g_closing) {
        // XAML can pass over a Hide that reaches a flyout while it still opens.
        constexpr ULONGLONG kAskAgainMs = 250;
        static ULONGLONG asked = 0;
        if (const auto now = GetTickCount64(); !popup.selfClose || now - asked >= kAskAgainMs) {
            asked = now;
            folders::HideSelf(popup);
        }
    }
    return open;
}

int Show(const Call& call, folders::LocalFolderActions& actions, Island& host) {
    namespace timing = own::folder_timing;
    std::shared_ptr<UsageWatch> usagePage;
    if (call.page == L"usage") {
        usagePage = std::make_shared<UsageWatch>();
        if (!call.Attached() || !usagePage->Prepare(call)) return 0;
        actions.confirmT3 = [pill = call.bar, pid = call.barPid](DWORD server) {
            return ConfirmT3Server(pill, pid, server);
        };
    }
    if (!call.Attached()) return 0;
    const HWND window = host.strip;
    auto& root = host.root;
    const RECT strip = PlaceStrip(call);
    SetWindowTextW(window, call.title.c_str());
    host.Size(strip);
    // Open publishes the details only once the flyout exists, after XAML and the first snapshot.

    LoadSettings();
    folders::NoteTaskbarThread();
    core::NoteUiThread();
    folders::g_folderTaskbar = window;

    const double scale = double(GetDpiForWindow(window)) / 96;
    wuxc::Grid anchor;
    anchor.HorizontalAlignment(wux::HorizontalAlignment::Left);
    anchor.VerticalAlignment(wux::VerticalAlignment::Top);
    anchor.Width((call.button.right - call.button.left) / scale);
    anchor.Height((call.button.bottom - call.button.top) / scale);
    anchor.Margin({(call.button.left - strip.left) / scale, (call.button.top - strip.top) / scale, 0, 0});
    root.RequestedTheme(settings::Dark() ? wux::ElementTheme::Dark : wux::ElementTheme::Light);
    FolderView live;
    AudioPage audio;
    wux::XamlRoot::Changed_revoker resized;
    constexpr UINT kLookMs = 100, kOverMs = 700;
    constexpr UINT kRetryMs = USER_TIMER_MINIMUM;  // only until the page shows; each try has its own limit
    UINT closeDelay = kOverMs;
    const ULONGLONG deadline = GetTickCount64() + own::popups::kPageOpenMs;
    ULONGLONG last = 0;
    bool waiting = true, retry = false, shown = false;
    auto present = [&] {
        resized.revoke();
        retry = false;
        if (!g_timing.values[timing::kTried]) g_timing.Stamp(timing::kTried);
        ++g_timing.values[timing::kTries];
        const auto allowed = !g_closing && call.Attached() ? call.MayPresent(window) : false;
        if (!allowed) {
            g_timing.Missed(timing::kBar);
            retry = true;
            return;
        }
        if (!*allowed) {
            g_closing = true;
            own::popups::Publish(window, nullptr);
            return;
        }
        SetForegroundWindow(window);
        SetFocus(host.child);
        const bool top = call.edge == own::Edge::kTop;
        try {
            if (audio.Start(call.page, call.what, call.bar, window)) {
                waiting = false;
                return;
            }
            if (call.page == L"usage") {
                ShowUsage(call, window, anchor, top, std::move(usagePage));
            } else if (call.page == L"app") {
                ShowApp(call, anchor, top, closeDelay);
            } else if (call.page == L"folder-menu" || call.page == L"folder") {
                ShowFolder(call, anchor, top, scale, actions, live);
                if (live.request.ticket && !live.revision && !g_closing) {
                    g_timing.Missed(timing::kView);
                    retry = true;
                    return;
                }
            }
        } catch (...) {
        }
        waiting = false;
    };
    anchor.Loaded([&](auto&&, auto&&) {
        host.WhenReady(anchor.XamlRoot(), resized, present);
        if (resized) g_timing.Missed(timing::kLayout);
    });
    root.Children().Append(anchor);

    // One page may lead to another, and what was picked runs on a worker: over when neither is there for a while.
    if (!SetTimer(window, 1, kRetryMs, nullptr)) return 1;
    bool hurry = true;
    uint32_t watched = 0;
    DWORD openedAt = 0;
    bool report = false;
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        BOOL taken = FALSE;
        if (auto more = host.source.try_as<IDesktopWindowXamlSourceNative2>();
            more && SUCCEEDED(more->PreTranslateMessage(&m, &taken)) && taken)
            continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
        if (m.message == WM_TIMER && m.hwnd == window) {
            // Auto-hide alone must not dismiss a picker, but a retired owner must not strand one.
            if (actions.icon && folders::g_jobs && !call.SameBar()) folders::CloseMenus();
            if (!call.Attached()) g_closing = true;
            // XAML can take on the new size without a Changed event that says so.
            else if (retry || (waiting && resized && Island::Ready(window, anchor.XamlRoot())))
                present();
            else
                live.Refresh();
        }
        if (hurry && !waiting) {
            hurry = false;
            SetTimer(window, 1, kLookMs, nullptr);
        }
        const ULONGLONG now = GetTickCount64();
        // A missing XAML size change must end the wait, but a slow layout cannot consume the idle grace period.
        if (waiting) {
            if (g_closing || now >= deadline) break;
            continue;
        }
        const bool loading = audio.Wait(window, anchor, g_closing);
        const bool open = !loading && Open(window, watched);
        if (open && !shown && live.request.ticket && GetPropW(window, own::popups::kOpen) == window) {
            openedAt = GetTickCount();
            report = true;
        }
        shown |= open;
        // A flyout that closes before it says it has opened is reported without that time.
        if (report && (!open || g_timing.values[timing::kOpened])) {
            report = false;
            g_timing.Publish(window);
            PostMessageW(call.bar, own::app_menu::kOpened, live.request.ticket, openedAt);
        }
        const bool busy = open || folders::g_jobs || folders::g_taskbarWork;
        if (!shown && !busy) {
            if (g_closing || now >= deadline || (!loading && !watched)) break;
            continue;
        }
        if (!last || busy)
            last = now;
        else if (now - last > closeDelay)
            break;
    }
    KillTimer(window, 1);
    g_usage = nullptr;
    if (usagePage) t3_link::Stop();
    RemovePropW(window, own::chat_request::kPill);
    own::popups::Publish(window, nullptr);
    return 0;
}

int Run(folders::LocalFolderActions& actions) {
    int count = 0;
    wchar_t** given = CommandLineToArgvW(GetCommandLineW(), &count);
    constexpr int kArguments = 14;  // and one more for a folder whose windows the bar could name
    const auto complete = [&] { return count == kArguments || count == kArguments + 1; };
    const bool wait = count == 5 && !wcscmp(given[1], L"--wait");
    if (!wait && !complete()) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // The JSON factories cached by the initial read must outlive the session and chat workers.
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    Island island;
    if (wait) {
        Opening request{HANDLE(wcstoull(given[2], nullptr, 10))};
        // Both are read again at the press. Here they only tell how large the pictures will be.
        pages::ReadValues(given[3]);
        LoadSettings();
        g_ahead.Start(given[3], IconSize(wcstoul(given[4], nullptr, 10) / 96.0));
        LocalFree(given);
        if (!request.Wait()) return 0;
        g_ahead.Stop();
        given = CommandLineToArgvW(request.line, &count);
        if (!complete()) return 2;
    }
    g_timing.Stamp(own::folder_timing::kReceived);
    pages::ReadValues(given[7]);
    pages::Call call{.page = given[1],
                     .usageFile = given[8],
                     .title = given[9],
                     .what = given[10],
                     .edge = own::EdgeNamed(given[2]),
                     .button = {_wtol(given[3]), _wtol(given[4]), _wtol(given[5]), _wtol(given[6])},
                     .bar = HWND(wcstoull(given[11], nullptr, 10)),
                     .barPid = wcstoul(given[12], nullptr, 10),
                     .ticket = wcstoull(given[13], nullptr, 10),
                     .windows = count > kArguments ? given[kArguments] : L""};
    LocalFree(given);
    return call.AwaitReveal() ? Show(call, actions, island) : 0;
}

}  // namespace pages

int main() {
    folders::LocalFolderActions actions;
    folders::g_localFolder = &actions;
    int code = 1;
    try {
        code = pages::Run(actions);
    } catch (...) {
    }
    // A page ends before its last lines are due in the file, and why a popup closed is among them.
    core::StopDiag();
    // The add-on's globals still hold XAML objects; they go with the process, not one by one after XAML.
    TerminateProcess(GetCurrentProcess(), code);
}
