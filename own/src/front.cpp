// SPDX-License-Identifier: GPL-3.0-only
#include "front.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>

#include "badge_rules.h"
#include "deadman.h"
#include "names.h"
#include "windows_bar.h"

namespace own::front {

namespace {

// ---- what arrives
// ----------------------------------------------------------------------------------------------------

// COPYDATASTRUCT::dwData
constexpr ULONG_PTR kAppBar = 0, kNotify = 1, kIconPlace = 3;
constexpr DWORD kSignature = 0x34753423;

// Every sender uses this shape, whether it is 32 or 64 bits wide: handles are 32 bits in it.
struct WireIcon {
    DWORD size, owner, id, flags, callback, icon;
    WCHAR tip[128];
    DWORD state, stateMask;
    WCHAR info[256];
    DWORD version;
    WCHAR infoTitle[64];
    DWORD infoFlags;
    GUID guid;
    DWORD balloonIcon;
};
struct WireNotify {
    DWORD signature, message;
    WireIcon icon;
};
struct WirePlace {
    DWORD signature, part, size, pad, owner, id;
    GUID guid;
};
struct WireAppBar {
    DWORD size, owner, callback, edge;
    RECT rect;
    LONGLONG param;
    DWORD message, pad;
    ULONGLONG shared;  // for the messages that answer with a rectangle
    DWORD process, pad2;
};
static_assert(sizeof(WireIcon) == 956 && sizeof(WireAppBar) == 64 && sizeof(WirePlace) == 40);

// To the band.
constexpr UINT kActivateTab = WM_USER + 50, kFullscreen = WM_USER + 60, kProgressValue = WM_USER + 64,
               kProgressState = WM_USER + 65, kAddButtons = WM_USER + 76, kUpdateButtons = WM_USER + 77,
               kImages = WM_USER + 78, kOverlay = WM_USER + 79, kTooltip = WM_USER + 80, kClip = WM_USER + 81,
               kOverlayText = WM_USER + 85;

// What kAddButtons and kUpdateButtons point to in shared memory: how many, and then one of these for each.
struct WireButton {
    DWORD mask, id, bitmap, icon;
    WCHAR tip[260];
    DWORD flags;
};
static_assert(sizeof(WireButton) == 540);
constexpr DWORD kMostButtons = 7;  // ITaskbarList3 takes no more
constexpr size_t kMostText = 260;
constexpr DWORD kImageBytes = 4 * 1024 * 1024;  // bound a serialized thumbnail strip before copying or decoding it

// ---- state
// -----------------------------------------------------------------------------------------------------------

struct IconThread {
    DWORD process, thread;
    // A retained thread distinguishes even recycled IDs. Elevated clients may deny SYNCHRONIZE.
    HANDLE life = OpenThread(SYNCHRONIZE, FALSE, thread);
    ~IconThread() {
        if (life) CloseHandle(life);
    }
    bool Runs() const { return !life || WaitForSingleObject(life, 0) == WAIT_TIMEOUT; }
    bool Owns(HWND window) const {
        DWORD pid = 0;
        return GetWindowThreadProcessId(window, &pid) == thread && pid == process && Runs();
    }
};

struct RegisteredIcon : TrayIcon {
    std::shared_ptr<IconThread> source;
    bool Alive() const { return source->Owns(owner); }
};

using Images = std::shared_ptr<std::remove_pointer_t<HIMAGELIST>>;
struct RegisteredBadge : Badge {
    std::shared_ptr<IconThread> source;
    Images images;  // only the front uses the list; readers hold independent icons
};

std::mutex g_lock;
std::vector<RegisteredIcon> g_icons;
uint64_t g_registration;
// The registration of the regular icon the last press or key went to, while that icon has an address, else 0. A
// program can ask where its icon is without naming it (no window and no GUID). Windows has no answer to that, and the
// program then puts its menu in a corner of the screen. The icon just pressed is the only one such a request can mean.
uint64_t g_pressed;
std::map<HWND, RegisteredBadge> g_badges;
uint64_t g_overlayTurn;
HWND g_host, g_front, g_band;
enum Signal : size_t { kStop, kExplorerEnded, kSignals };
HANDLE g_signals[kSignals];
UINT g_taskbarCreated, g_shellHook;
HWINEVENTHOOK g_order, g_moves;

// A slow window creation can finish after the host gave up. Neither event may be closed under that thread.
struct Events {
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Events() {
        if (ready) CloseHandle(ready);
        if (stop) CloseHandle(stop);
    }
};
struct Startup {
    HWND host;
    std::shared_ptr<Events> events;
};
std::shared_ptr<Events> g_events;  // the host's reference

HWND Handle(DWORD value) {
    return HWND(LONG_PTR(LONG(value)));
}

template <class F>
auto FindIcon(const F& same) {
    return std::find_if(g_icons.begin(), g_icons.end(), same);
}

bool SameIcon(const TrayIcon& i, HWND owner, UINT id, const GUID& guid) {
    if (guid != GUID{}) return i.guid == guid;
    return i.guid == GUID{} && i.owner == owner && i.id == id;
}

auto RegisterIcon(HWND owner, UINT id, const GUID& guid) {
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(owner, &pid);
    if (!tid || !pid) return g_icons.end();
    auto peer = FindIcon([&](const RegisteredIcon& i) {
        return i.source->thread == tid && i.source->process == pid && i.source->Runs();
    });
    RegisteredIcon item{{.owner = owner, .id = id, .guid = guid, .registration = ++g_registration},
                        peer == g_icons.end() ? std::make_shared<IconThread>(pid, tid) : peer->source};
    if (!item.Alive()) return g_icons.end();
    return g_icons.insert(g_icons.end(), std::move(item));
}

// A destroy event can arrive after a replacement ADD. Request a fresh snapshot rather
// than removing an icon just because its numeric handle appeared in an old event.
void CALLBACK OnIconDestroy(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    std::lock_guard hold(g_lock);
    if (FindIcon([&](const TrayIcon& i) { return i.owner == window; }) != g_icons.end())
        PostMessageW(g_host, kMsgIcons, 0, 0);
}

void CALLBACK OnIconExit(void* host, BOOLEAN) {
    PostMessageW(HWND(host), kMsgIcons, 0, 0);
}

// The UI thread owns the hooks. One per client thread, not one per icon. Forced
// termination need not send a window event, so also wait once for the thread itself.
struct IconWatch {
    HWINEVENTHOOK hook;
    HANDLE wait = nullptr;
    explicit IconWatch(const IconThread& source)
        : hook(SetWinEventHook(EVENT_OBJECT_DESTROY,
                               EVENT_OBJECT_DESTROY,
                               nullptr,
                               OnIconDestroy,
                               source.process,
                               source.thread,
                               WINEVENT_OUTOFCONTEXT)) {
        if (source.life)
            RegisterWaitForSingleObject(&wait, source.life, OnIconExit, g_host, INFINITE, WT_EXECUTEONLYONCE);
    }
    ~IconWatch() {
        if (hook) UnhookWinEvent(hook);
        if (wait) UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    }
};
std::map<std::shared_ptr<IconThread>, IconWatch> g_iconWatches;

auto LiveIcon(auto same) {
    auto at = FindIcon(same);
    if (at == g_icons.end() || at->Alive()) return at;
    const uint64_t retired = at->registration;
    std::erase_if(g_icons, [&](const TrayIcon& i) { return i.registration == retired; });
    if (g_host) PostMessageW(g_host, kMsgIcons, 0, 0);
    return g_icons.end();
}

auto VisibleIcon(const TrayIcon& icon) {
    return LiveIcon([&](const TrayIcon& i) {
        return i.registration == icon.registration && i.owner == icon.owner && i.id == icon.id && i.guid == icon.guid &&
               !i.hidden && i.widget == icon.widget;
    });
}

// ---- passing on
// --------------------------------------------------------------------------------------------------------

LRESULT PassOn(HWND to, UINT message, WPARAM w, LPARAM l, bool& answered) {
    DWORD_PTR result = 0;
    answered = to && SendMessageTimeoutW(to, message, w, l, SMTO_ABORTIFHUNG, kForwardMs, &result);
    return LRESULT(result);
}

HWND WindowsBand() {
    HWND bar = windows_bar::Main();
    return bar ? HWND(GetPropW(bar, kBandProp)) : nullptr;
}

// The answer lies in memory shared with the process that owns the taskbar window, this one. Windows' taskbar needs a
// share of its own, whose answer is copied back.
LRESULT PassOnAppBar(HWND from, const COPYDATASTRUCT& data, bool& answered) {
    HWND bar = windows_bar::Main();
    answered = false;
    if (!bar) return 0;
    WireAppBar wire = *static_cast<const WireAppBar*>(data.lpData);
    DWORD explorer = 0;
    if (!GetWindowThreadProcessId(bar, &explorer) || !explorer) return 0;
    constexpr DWORD kShare = offsetof(WireAppBar, message);
    void* ours = wire.shared ? SHLockShared(HANDLE(wire.shared), wire.process) : nullptr;
    if (wire.shared && !ours) return 0;
    HANDLE share = ours ? SHAllocShared(ours, kShare, explorer) : nullptr;
    if (ours && !share) {
        SHUnlockShared(ours);
        return 0;
    }
    wire.shared = ULONGLONG(share);
    wire.process = explorer;
    COPYDATASTRUCT again{kAppBar, sizeof(wire), &wire};
    LRESULT result = PassOn(bar, WM_COPYDATA, WPARAM(from), LPARAM(&again), answered);
    // Only a successful external request changes the user's choice. Our temporary
    // auto-hide always goes directly to the Windows bar, not through this window.
    if (wire.message == ABM_SETSTATE && answered && result)
        windows_bar::UserSetAutoHide(bar, (wire.param & ABS_AUTOHIDE) != 0);
    if (share) {
        if (void* theirs = SHLockShared(share, explorer)) {
            memcpy(ours, theirs, kShare);
            SHUnlockShared(theirs);
        }
        SHFreeShared(share, explorer);
    }
    if (ours) SHUnlockShared(ours);
    // A reply confirms delivery even if this shell returns zero for removing our own strip.
    if (wire.message == ABM_REMOVE && answered && !result) {
        DWORD pid = 0;
        GetWindowThreadProcessId(Handle(wire.owner), &pid);
        if (pid == GetCurrentProcessId()) return TRUE;
    }
    return result;
}

// Take one bounded copy: neither the UI nor the Windows band may rely on the sender's storage after the call.
std::vector<BYTE> BandData(UINT message, HANDLE shared) {
    auto* data = static_cast<BYTE*>(SHLockShared(shared, GetCurrentProcessId()));
    if (!data) return {};
    MEMORY_BASIC_INFORMATION region{};
    size_t available = 0;
    if (VirtualQuery(data, &region, sizeof(region)) && region.State == MEM_COMMIT &&
        !(region.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        available = region.RegionSize - (UINT_PTR(data) - UINT_PTR(region.BaseAddress));
    size_t size = 0;
    DWORD count = 0;
    if (message == kOverlayText || message == kTooltip) {
        const auto* text = reinterpret_cast<const WCHAR*>(data);
        const size_t limit = std::min(available / sizeof(WCHAR), kMostText);
        size_t length = wcsnlen(text, limit);
        if (length && IS_HIGH_SURROGATE(text[length - 1])) --length;
        std::vector<BYTE> copy((length + 1) * sizeof(WCHAR));
        memcpy(copy.data(), data, length * sizeof(WCHAR));
        SHUnlockShared(data);
        return copy;
    } else if (message == kClip) {
        size = sizeof(RECT);
    } else if (available >= sizeof(DWORD)) {
        memcpy(&count, data, sizeof(count));
        if (message == kImages) {
            if (count && count <= kImageBytes) size = sizeof(DWORD) + count;
        } else if (count && count <= kMostButtons) {
            size = sizeof(DWORD) + count * sizeof(WireButton);
        }
    }
    std::vector<BYTE> copy;
    if (size && size <= available) copy.assign(data, data + size);
    SHUnlockShared(data);
    // The shared header may have changed during the copy. Never forward a count larger than the snapshot.
    if (count && !copy.empty()) memcpy(copy.data(), &count, sizeof(count));
    return copy;
}

LRESULT PassOnShared(UINT message, WPARAM w, std::span<const BYTE> data, bool& answered) {
    HWND band = WindowsBand();
    answered = false;
    DWORD explorer = 0;
    if (!band || !GetWindowThreadProcessId(band, &explorer) || !explorer) return 0;
    HANDLE share = SHAllocShared(data.data(), DWORD(data.size()), explorer);
    if (!share) return 0;
    LRESULT result = PassOn(band, message, w, LPARAM(share), answered);
    SHFreeShared(share, explorer);
    return result;
}

// ---- tray icons
// --------------------------------------------------------------------------------------------------------

// Only the companion's own callback and icon numbers use the larger cells. An unrelated tray
// client can share a title, an executable name, or an icon but never opts in by any of those.
Widget Kind(const TrayIcon& i) {
    if (i.version != NOTIFYICON_VERSION_4 || i.callback != WM_APP + 51 || !i.owner) return Widget::kOther;
    wchar_t name[64]{};
    const std::wstring_view type(name, GetClassNameW(i.owner, name, ARRAYSIZE(name)));
    if (i.id == 1 && type == L"Bloom.Addon.Widget.brightness") return Widget::kBrightness;
    if (i.id == 1 && type == L"Bloom.Addon.Widget.keep-awake") return Widget::kCoffee;
    if ((i.id == 1 || i.id == 2) && type == L"Bloom.Addon.Widget.memory-clean") return Widget::kMemory;
    return Widget::kOther;
}

void Classify(TrayIcon& icon) {
    const Widget kind = Kind(icon);
    if (icon.widget != kind) icon.place = {};
    icon.widget = kind;
}

BOOL TakeNotify(const WireNotify& wire) {
    const WireIcon& in = wire.icon;
    const GUID guid = in.flags & NIF_GUID ? in.guid : GUID{};
    HWND owner = Handle(in.owner);
    std::lock_guard hold(g_lock);
    auto same = [&](const TrayIcon& i) { return SameIcon(i, owner, in.id, guid); };
    auto at = LiveIcon(same);
    // GUID-only requests need no HWND. A late packet that does name an old owner
    // must not change the registration that has since reclaimed the GUID.
    if (at != g_icons.end() && owner && at->owner != owner) return FALSE;
    if (wire.message == NIM_DELETE) {
        if (at == g_icons.end()) return FALSE;
        g_icons.erase(at);
        return TRUE;
    }
    if (wire.message == NIM_SETVERSION) {
        if (at == g_icons.end()) return FALSE;
        at->version = in.version;
        at->hasVersion = true;
        Classify(*at);
        return TRUE;
    }
    if (wire.message != NIM_ADD && wire.message != NIM_MODIFY) return TRUE;
    if (wire.message == NIM_ADD && at != g_icons.end()) return FALSE;
    // An icon that was there before this program is learnt from its first change with a picture.
    if (at == g_icons.end()) {
        if (wire.message == NIM_MODIFY && !(in.flags & NIF_ICON)) return FALSE;
        at = RegisterIcon(owner, in.id, guid);
        if (at == g_icons.end()) return FALSE;
        at->learned = wire.message == NIM_MODIFY;
    }
    at->fields |= in.flags & (NIF_MESSAGE | NIF_TIP);
    if (in.flags & NIF_MESSAGE) {
        at->callback = in.callback;
        Classify(*at);
    }
    if (in.flags & NIF_ICON) {
        at->icon.reset(CopyIcon(HICON(Handle(in.icon))), DestroyIcon);
    }
    if (in.flags & NIF_TIP) at->tip.assign(in.tip, wcsnlen(in.tip, ARRAYSIZE(in.tip)));
    if (in.flags & NIF_STATE && in.stateMask & NIS_HIDDEN) {
        at->fields |= NIF_STATE;
        at->hidden = in.state & NIS_HIDDEN;
        if (at->hidden) at->place = {};
    }
    return TRUE;
}

// Shell_NotifyIconGetRect asks for the corner and then for the size.
LRESULT IconPlace(const WirePlace& wire, bool& known) {
    std::lock_guard hold(g_lock);
    const bool nameless = !wire.owner && wire.guid == GUID{};
    auto at = LiveIcon([&](const TrayIcon& i) {
        return nameless ? g_pressed && i.registration == g_pressed
                        : SameIcon(i, Handle(wire.owner), wire.id, wire.guid);
    });
    known = at != g_icons.end() && (!wire.owner || at->owner == Handle(wire.owner)) && !IsRectEmpty(&at->place);
    if (!known) return 0;
    const RECT& r = at->place;
    return wire.part == 1 ? MAKELONG(r.left, r.top) : MAKELONG(r.right - r.left, r.bottom - r.top);
}

LRESULT OnCopyData(HWND from, const COPYDATASTRUCT& data) {
    bool answered = false;
    if (data.dwData == kNotify && data.cbData >= sizeof(WireNotify)) {
        auto& wire = *static_cast<const WireNotify*>(data.lpData);
        if (wire.signature == kSignature) {
            BOOL ours = TakeNotify(wire);
            PostMessageW(g_host, kMsgIcons, 0, 0);
            LRESULT theirs = PassOn(windows_bar::Main(), WM_COPYDATA, WPARAM(from), LPARAM(&data), answered);
            return answered ? theirs : ours;
        }
    }
    if (data.dwData == kIconPlace && data.cbData >= sizeof(WirePlace)) {
        bool known = false;
        LRESULT place = IconPlace(*static_cast<const WirePlace*>(data.lpData), known);
        if (known) return place;
    }
    if (data.dwData == kAppBar && data.cbData == sizeof(WireAppBar)) return PassOnAppBar(from, data, answered);
    return PassOn(windows_bar::Main(), WM_COPYDATA, WPARAM(from), LPARAM(&data), answered);
}

// ---- progress and overlay icons
// ----------------------------------------------------------------------------------------

// The common controls library is only needed for apps that supply a strip instead of individual icons.
struct ImageApi {
    HMODULE module = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&ImageList_Read) read = reinterpret_cast<decltype(read)>(GetProcAddress(module, "ImageList_Read"));
    decltype(&ImageList_GetIcon) icon = reinterpret_cast<decltype(icon)>(GetProcAddress(module, "ImageList_GetIcon"));
    decltype(&ImageList_Destroy) destroy =
        reinterpret_cast<decltype(destroy)>(GetProcAddress(module, "ImageList_Destroy"));
};

const ImageApi& ImageFunctions() {
    static const ImageApi api;
    return api;
}

// ThumbBarSetImageList sends the byte count followed by ImageList_Write's stream. Bound both the list allocation
// and the bitmap planes before asking common controls to decode it. No pointer in this message is an HIMAGELIST.
Images ReadImages(std::span<const BYTE> data) {
    struct Header {
        WORD magic, version, count, capacity, grow, width, height, background[2], flags, overlays[4];
    } header;
    static_assert(sizeof(header) == 28);
    if (data.size() < sizeof(DWORD) + sizeof(header)) return {};
    const auto stream = data.subspan(sizeof(DWORD));
    memcpy(&header, stream.data(), sizeof(header));
    if (header.magic != 0x4C49 || header.version != 0x101 || !header.width || !header.height || !header.capacity ||
        header.count > header.capacity || uint64_t(header.width) * header.height * header.capacity * 4 > kImageBytes)
        return {};
    size_t offset = sizeof(header);
    for (int i = 0; i <= int(header.flags & ILC_MASK); ++i) {
        BITMAPFILEHEADER file;
        BITMAPINFOHEADER info;
        if (stream.size() - offset < sizeof(file) + sizeof(info)) return {};
        memcpy(&file, stream.data() + offset, sizeof(file));
        memcpy(&info, stream.data() + offset + sizeof(file), sizeof(info));
        if (file.bfType != 0x4D42 || file.bfOffBits < sizeof(file) + sizeof(info) ||
            file.bfOffBits > stream.size() - offset || info.biSize != sizeof(info) || info.biWidth <= 0 ||
            info.biHeight <= 0 || info.biPlanes != 1 || info.biCompression != BI_RGB || !info.biBitCount ||
            info.biBitCount > 32 || info.biClrUsed > 256 || (i && info.biBitCount != 1))
            return {};
        const uint64_t pixels = uint64_t(info.biWidth) * info.biHeight;
        const uint64_t stride = (uint64_t(info.biWidth) * info.biBitCount + 31) / 32 * 4;
        offset += file.bfOffBits;
        if (pixels > kImageBytes || stride * info.biHeight > stream.size() - offset ||
            info.biSizeImage > stream.size() - offset)
            return {};
        offset += stride * info.biHeight;
    }
    const auto& api = ImageFunctions();
    if (!api.read || !api.icon || !api.destroy) return {};
    IStream* input = SHCreateMemStream(stream.data(), UINT(stream.size()));
    if (!input) return {};
    HIMAGELIST list = api.read(input);
    input->Release();
    return list ? Images(list, api.destroy) : Images{};
}

void FromList(ThumbButton& button, const Images& list) {
    if (!button.bitmap) return;
    HICON icon = list && *button.bitmap <= INT_MAX
                     ? ImageFunctions().icon(list.get(), int(*button.bitmap), ILD_TRANSPARENT)
                     : nullptr;
    if (icon)
        button.icon.reset(icon, DestroyIcon);
    else
        button.icon.reset();
}

bool Buttons(RegisteredBadge& badge, bool add, std::span<const BYTE> data) {
    if (data.empty()) return false;
    auto next = add ? std::vector<ThumbButton>{} : badge.buttons;
    for (size_t offset = sizeof(DWORD); offset + sizeof(WireButton) <= data.size(); offset += sizeof(WireButton)) {
        WireButton in;
        memcpy(&in, data.data() + offset, sizeof(in));
        auto at = std::find_if(next.begin(), next.end(), [&](const ThumbButton& t) { return t.id == in.id; });
        if (at == next.end()) {
            if (!add) continue;  // a delayed update cannot create a button on a successor
            at = next.insert(at, ThumbButton{.id = in.id, .registration = ++g_registration});
        }
        if (in.mask & THB_ICON) {
            at->bitmap.reset();
            if (HICON icon = in.icon ? CopyIcon(HICON(Handle(in.icon))) : nullptr)
                at->icon.reset(icon, DestroyIcon);
            else
                at->icon.reset();
        } else if (in.mask & THB_BITMAP) {
            at->bitmap = in.bitmap;
            FromList(*at, badge.images);
        }
        if (in.mask & THB_TOOLTIP) at->tip.assign(in.tip, wcsnlen(in.tip, ARRAYSIZE(in.tip)));
        if ((in.mask & THB_FLAGS) && at->flags != in.flags) {
            at->flags = in.flags;
            if (!add) at->registration = ++g_registration;  // a disable/enable pair can precede the next UI frame
        }
    }
    if (next == badge.buttons) return false;
    badge.buttons = std::move(next);
    return true;
}

// Reads a band message; false for one that changes nothing this program shows.
bool TakeBand(UINT message, WPARAM w, LPARAM l, std::span<const BYTE> data = {}) {
    const bool tab = message == g_shellHook;
    if (tab) {
        if (w != HSHELL_WINDOWDESTROYED && w != HSHELL_WINDOWCREATED) return false;
    } else if (message != kProgressValue && message != kProgressState && message != kOverlay &&
               message != kOverlayText && message != kAddButtons && message != kUpdateButtons && message != kImages &&
               message != kTooltip && message != kClip) {
        return false;
    }
    HWND window = tab ? HWND(l) : Handle(DWORD(w));
    std::unique_lock hold(g_lock);
    if (tab && w == HSHELL_WINDOWCREATED && !g_badges.contains(window)) return false;
    DWORD process = 0;
    const DWORD thread = GetWindowThreadProcessId(window, &process);
    if (!thread || !process) return !g_badges.extract(window).empty();
    RegisteredBadge& badge = g_badges[window];
    const bool replaced =
        badge.source && (badge.source->thread != thread || badge.process != process || !badge.source->Runs());
    if (replaced) badge = {};
    if (!badge.source) {
        badge.source = std::make_shared<IconThread>(process, thread);
        badge.process = process;
        if (!badge.source->Owns(window)) return !g_badges.extract(window).empty();
    }
    if (tab) {
        // DeleteTab and AddTab hide and restore one button. Actual lifetime events go to the pill's shell hook.
        badge.noTab = w == HSHELL_WINDOWDESTROYED;
        if (badge.noTab) {
            badge::Clear(badge);
            badge.buttons.clear();
            badge.images.reset();
            badge.thumbnail = {};
        }
        return true;
    }
    if (badge.noTab) return false;
    switch (message) {
        case kProgressValue:
            return badge::TakeValue(badge, l) || replaced;
        case kProgressState:
            return badge::TakeState(badge, UINT(l)) || replaced;
        case kOverlay:
            badge.overlay.reset(l ? CopyIcon(HICON(Handle(DWORD(l)))) : nullptr, DestroyIcon);
            badge.overlayTurn = ++g_overlayTurn;
            break;
        case kTooltip:
        case kOverlayText: {
            auto& text = message == kTooltip ? badge.thumbnail.tip : badge.overlayText;
            const std::wstring_view value =
                data.empty()
                    ? std::wstring_view{}
                    : std::wstring_view(reinterpret_cast<const WCHAR*>(data.data()), data.size() / sizeof(WCHAR) - 1);
            if (text == value) return replaced;
            text = value;
            return true;
        }
        case kClip: {
            RECT clip{};
            if (data.size() == sizeof(clip)) memcpy(&clip, data.data(), sizeof(clip));
            if (EqualRect(&clip, &badge.thumbnail.clip)) return replaced;
            badge.thumbnail.clip = clip;
            return true;
        }
        case kImages: {
            // No DLL loading or image-list decoding while the pill is waiting to read a snapshot.
            const auto source = badge.source;
            hold.unlock();
            Images images = l ? ReadImages(data) : Images{};
            if (l && !images) return replaced;
            hold.lock();
            auto at = g_badges.find(window);
            if (at == g_badges.end() || at->second.source != source || at->second.noTab || !source->Owns(window))
                return false;
            at->second.images = std::move(images);
            bool changed = replaced;
            for (auto& button : at->second.buttons) {
                const auto old = button.icon;
                FromList(button, at->second.images);
                changed |= old != button.icon;
            }
            return changed;
        }
        case kAddButtons:
        case kUpdateButtons:
            return Buttons(badge, message == kAddButtons, data) || replaced;
    }
    return true;
}

LRESULT CALLBACK BandProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == g_shellHook || (message >= WM_USER && message < WM_APP)) {
        std::vector<BYTE> data;
        if (l && (message == kAddButtons || message == kUpdateButtons || message == kImages || message == kClip ||
                  message == kTooltip || message == kOverlayText)) {
            data = BandData(message, HANDLE(l));
            if (data.empty()) return 0;
        }
        if (TakeBand(message, w, l, data)) PostMessageW(g_host, kMsgBadge, 0, 0);
        bool answered;
        if (!data.empty()) return PassOnShared(message, w, data, answered);
        return PassOn(WindowsBand(), message, w, l, answered);
    }
    return DefWindowProcW(window, message, w, l);
}

// ---- the window
// ----------------------------------------------------------------------------------------------------------

// Of two windows of one class FindWindow gives the one in front.
void ComeFirst() {
    if (FindWindowW(kTrayClass, nullptr) == g_front) return;
    SetWindowPos(g_front, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

void Unhook() {
    for (HWINEVENTHOOK* hook : {&g_order, &g_moves})
        if (*hook) UnhookWinEvent(std::exchange(*hook, nullptr));
}

void CALLBACK OnOrder(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    ComeFirst();
}

// Windows brings its taskbar out or lets it in, which it does by moving the window.
void CALLBACK OnMove(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (object == OBJID_WINDOW && child == CHILDID_SELF && window && windows_bar::Is(window)) windows_bar::Keep(window);
}

// Follows Windows' taskbar: its process is waited on, and only events of that process are asked for.
bool Follow() {
    Unhook();
    HANDLE& explorer = g_signals[kExplorerEnded];
    if (explorer) CloseHandle(std::exchange(explorer, nullptr));
    HWND bar = windows_bar::Main();
    DWORD process = 0;
    const DWORD thread = bar ? GetWindowThreadProcessId(bar, &process) : 0;
    bool placed = false;
    if (thread && process) {
        explorer = OpenProcess(SYNCHRONIZE, FALSE, process);
        g_order = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER, nullptr, OnOrder, process, thread,
                                  WINEVENT_OUTOFCONTEXT);
        g_moves = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, OnMove, process,
                                  thread, WINEVENT_OUTOFCONTEXT);
        RECT r{};
        placed = GetWindowRect(bar, &r) && SetWindowPos(g_front, HWND_TOPMOST, r.left, r.top, r.right - r.left,
                                                        r.bottom - r.top, SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    }
    ComeFirst();
    return PostMessageW(g_host, kMsgWindowsBar, bar != nullptr, 0) && placed && explorer && g_order && g_moves &&
           WaitForSingleObject(explorer, 0) == WAIT_TIMEOUT;
}

LRESULT CALLBACK FrontProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    // Never let a half-built forwarding window be mistaken for Explorer.
    if (message == WM_NCCREATE && !SetPropW(window, kOursProp, HANDLE(1))) return FALSE;
    if (message == WM_COPYDATA) return OnCopyData(HWND(w), *reinterpret_cast<COPYDATASTRUCT*>(l));
    if (message == g_taskbarCreated) {
        Follow();
        return 0;
    }
    if (message == WM_ENDSESSION || message == WM_QUERYENDSESSION) return TRUE;
    if (message == WM_DESTROY) {
        RemovePropW(window, kBandProp);
        RemovePropW(window, kOursProp);
        PostQuitMessage(0);
    }
    // Some programs use what is not documented of the taskbar's window; Windows' own answers them.
    if (message >= WM_USER && message < WM_APP) {
        bool answered;
        return PassOn(windows_bar::Main(), message, w, l, answered);
    }
    return DefWindowProcW(window, message, w, l);
}

bool Initialize() {
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    if (!g_taskbarCreated || !g_shellHook) return false;
    WNDCLASSW c{};
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpfnWndProc = FrontProc;
    c.lpszClassName = kTrayClass;
    if (!RegisterClassW(&c)) return false;
    c.lpfnWndProc = BandProc;
    constexpr wchar_t kBandClass[] = L"PillTaskbar.Own.Band";
    c.lpszClassName = kBandClass;
    if (!RegisterClassW(&c)) return false;
    c.lpfnWndProc = DefWindowProcW;
    c.lpszClassName = L"TrayNotifyWnd";
    if (!RegisterClassW(&c)) return false;
    g_front = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, kTrayClass, L"", WS_POPUP, 0, 0, 0,
                              0, nullptr, nullptr, c.hInstance, nullptr);
    if (!g_front) return false;
    g_band = CreateWindowExW(0, kBandClass, L"", WS_CHILD, 0, 0, 0, 0, g_front, nullptr, c.hInstance, nullptr);
    if (!g_band || !SetPropW(g_front, kBandProp, g_band)) return false;
    // Some programs look for the notification area by its name inside the taskbar's window.
    HWND notify =
        CreateWindowExW(0, c.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, g_front, nullptr, c.hInstance, nullptr);
    if (!notify) return false;
    // Apps of a lower integrity level have a tray icon too.
    if (!ChangeWindowMessageFilterEx(g_front, WM_COPYDATA, MSGFLT_ALLOW, nullptr) ||
        !ChangeWindowMessageFilterEx(g_front, g_taskbarCreated, MSGFLT_ALLOW, nullptr))
        return false;
    for (UINT m : {kActivateTab, kFullscreen, kProgressValue, kProgressState, kAddButtons, kUpdateButtons, kOverlay,
                   kTooltip, kClip, kOverlayText, g_shellHook})
        if (!ChangeWindowMessageFilterEx(g_band, m, MSGFLT_ALLOW, nullptr)) return false;
    return Follow() && IsWindow(g_front) && IsWindow(g_band) && IsWindow(notify) && GetPropW(g_front, kOursProp) &&
           GetPropW(g_front, kBandProp) == g_band;
}

DWORD WINAPI Thread(void* argument) {
    std::unique_ptr<Startup> start(static_cast<Startup*>(argument));
    const Events& events = *start->events;
    g_host = start->host;
    g_signals[kStop] = events.stop;
    Deadman deadman(Deadman::kThreads[1]);
    if (WaitForSingleObject(events.stop, 0) == WAIT_TIMEOUT && Initialize() &&
        WaitForSingleObject(events.stop, 0) == WAIT_TIMEOUT && SetEvent(events.ready)) {
        RunMessages(deadman, g_signals, [](size_t which) {
            if (which == kStop)
                PostQuitMessage(0);
            else
                Follow();
        });
    }
    Unhook();
    if (g_signals[kExplorerEnded]) CloseHandle(std::exchange(g_signals[kExplorerEnded], nullptr));
    if (g_front && IsWindow(g_front)) DestroyWindow(g_front);
    return 0;
}

}  // namespace

HANDLE Start(HWND host, HANDLE owner) {
    auto events = std::make_shared<Events>();
    if (!events->ready || !events->stop) return nullptr;
    auto* start = new Startup{host, events};
    HANDLE thread = CreateThread(nullptr, 0, Thread, start, 0, nullptr);
    if (!thread) {
        delete start;
        return nullptr;
    }
    g_events = events;
    HANDLE waits[] = {thread, events->ready, owner};
    const DWORD got = WaitForMultipleObjects(owner ? 3 : 2, waits, FALSE, kStuckMs);
    if (got == WAIT_OBJECT_0 + 1 && WaitForSingleObject(thread, 0) == WAIT_TIMEOUT &&
        (!owner || WaitForSingleObject(owner, 0) == WAIT_TIMEOUT))
        return thread;
    Stop(thread);
    return nullptr;
}

void Stop(HANDLE thread) {
    g_iconWatches.clear();
    SetEvent(g_events->stop);
    WaitForSingleObject(thread, kForwardMs);
    CloseHandle(thread);
    g_events.reset();
}

void AskForIcons() {
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
}

std::vector<TrayIcon> Icons() {
    std::lock_guard hold(g_lock);
    std::erase_if(g_icons, [](const RegisteredIcon& i) { return !i.Alive(); });
    // Only registered icons and this table retain a source. Paint snapshots keep the picture, not the watch.
    std::erase_if(g_iconWatches, [](const auto& pair) { return pair.first.use_count() == 1; });
    for (const auto& i : g_icons) g_iconWatches.try_emplace(i.source, *i.source);
    std::vector<TrayIcon> icons(g_icons.begin(), g_icons.end());
    // A stable group ahead of the other notification icons, independent of launch order.
    std::stable_sort(icons.begin(), icons.end(), [](const TrayIcon& a, const TrayIcon& b) {
        if (a.widget == Widget::kOther) return false;
        if (b.widget == Widget::kOther) return true;
        return a.widget != b.widget ? a.widget < b.widget : a.id < b.id;
    });
    return icons;
}

std::map<HWND, Badge> Badges() {
    std::lock_guard hold(g_lock);
    std::erase_if(g_badges, [](const auto& entry) { return !entry.second.source->Owns(entry.first); });
    return {g_badges.begin(), g_badges.end()};
}

void Forget(HWND window) {
    std::lock_guard hold(g_lock);
    if (auto at = g_badges.find(window); at != g_badges.end()) {
        g_badges.erase(at);
    }
}

void Hide(HWND window) {
    std::lock_guard hold(g_lock);
    if (auto at = g_badges.find(window); at != g_badges.end()) badge::Clear(at->second);
}

bool SetPlace(const TrayIcon& icon, RECT place) {
    std::lock_guard hold(g_lock);
    auto entry = VisibleIcon(icon);
    if (entry == g_icons.end()) return false;
    entry->place = place;
    if (IsRectEmpty(&place) && entry->registration == g_pressed) g_pressed = 0;
    return true;
}

void Click(const TrayIcon& icon, UINT message, POINT at) {
    // SETVERSION can arrive after the grid was painted. Take the current wire
    // format without redirecting a stale press to a different target.
    if (message != WM_MOUSEMOVE) {
        DWORD process;
        {
            std::lock_guard hold(g_lock);
            auto entry = VisibleIcon(icon);
            if (entry == g_icons.end() || !entry->callback) return;
            process = entry->source->process;
            // A widget keeps its place on the bar for as long as it shows, so it must not answer for a later program.
            g_pressed = entry->widget == Widget::kOther ? entry->registration : 0;
        }
        AllowSetForegroundWindow(process);
    }
    auto tell = [&](UINT what) -> UINT {
        std::lock_guard hold(g_lock);
        auto entry = VisibleIcon(icon);
        if (entry == g_icons.end() || !entry->callback) return 0;
        const bool four = entry->version >= NOTIFYICON_VERSION_4;
        PostMessageW(entry->owner, entry->callback, four ? MAKEWPARAM(at.x, at.y) : entry->id,
                     four ? MAKELPARAM(what, entry->id) : what);
        return entry->version;
    };
    const UINT version = tell(message);
    if (version >= NOTIFYICON_VERSION && message == WM_LBUTTONUP) tell(NIN_SELECT);
    if (version >= NOTIFYICON_VERSION && message == WM_RBUTTONUP) tell(WM_CONTEXTMENU);
}

bool Wheel(const TrayIcon& icon, int delta, POINT at) {
    if (!delta || icon.hidden || icon.widget != Widget::kBrightness) return false;
    {
        std::lock_guard hold(g_lock);
        auto entry = VisibleIcon(icon);
        if (entry == g_icons.end() || Kind(*entry) != Widget::kBrightness ||
            GetPropW(entry->owner, L"Bloom.Widget.Ready") != HANDLE(1))
            return false;
    }
    static const UINT message = RegisterWindowMessageW(L"Bloom.Widget.Wheel");
    if (!message) return false;
    // All monitors show the same HWND/uID, but the shell knows only one rectangle. Tell
    // the receiver which visible copy the pointer is on before sending the signed delta.
    Click(icon, WM_MOUSEMOVE, at);
    std::lock_guard hold(g_lock);
    auto entry = VisibleIcon(icon);
    return entry != g_icons.end() &&
           PostMessageW(entry->owner, message, WPARAM(LONG(delta)), MAKELPARAM(at.x, at.y)) != FALSE;
}

void KeySelect(const TrayIcon& icon, POINT at) {
    if (icon.widget != Widget::kOther && Kind(icon) == icon.widget) {
        Click(icon, NIN_KEYSELECT, at);
        return;
    }
    Click(icon, WM_LBUTTONDOWN, at);
    Click(icon, WM_LBUTTONUP, at);
}

bool Press(HWND window, const ThumbButton& button) {
    // The front can be a whole UI refresh ahead of the preview. Recheck the registration before posting.
    std::lock_guard hold(g_lock);
    const auto at = g_badges.find(window);
    if (at == g_badges.end() || at->second.noTab || !at->second.source->Owns(window) || !IsWindowVisible(window) ||
        (button.flags & (THBF_DISABLED | THBF_HIDDEN | THBF_NONINTERACTIVE)) ||
        std::find(at->second.buttons.begin(), at->second.buttons.end(), button) == at->second.buttons.end())
        return false;
    return PostMessageW(window, WM_COMMAND, MAKEWPARAM(button.id, THBN_CLICKED), 0) != FALSE;
}

// ---- from one instance to the next
// ---------------------------------------------------------------------------------------

namespace {
struct Passed {
    DWORD owner, id, callback, version, icon, hidden;
    GUID guid;
    WCHAR tip[128];
};
}  // namespace

void SendIcons(HWND to) {
    std::vector<Passed> list;
    const auto icons = Icons();  // pin the pictures until the receiver has copied them
    for (const TrayIcon& i : icons) {
        Passed p{DWORD(ULONG_PTR(i.owner)),      i.id,     i.callback, i.version,
                 DWORD(ULONG_PTR(i.icon.get())), i.hidden, i.guid,     {}};
        i.tip.copy(p.tip, ARRAYSIZE(p.tip) - 1);
        list.push_back(p);
    }
    COPYDATASTRUCT data{kCopyIcons, DWORD(list.size() * sizeof(Passed)), list.data()};
    SendMessageTimeoutW(to, WM_COPYDATA, 0, LPARAM(&data), SMTO_ABORTIFHUNG, kForwardMs, nullptr);
}

void Adopt(const COPYDATASTRUCT& icons) {
    auto* list = static_cast<const Passed*>(icons.lpData);
    std::lock_guard hold(g_lock);
    for (size_t n = 0; n < icons.cbData / sizeof(Passed); n++) {
        const Passed& p = list[n];
        HWND owner = Handle(p.owner);
        auto item = LiveIcon([&](const TrayIcon& i) { return SameIcon(i, owner, p.id, p.guid); });
        if (item == g_icons.end()) {
            item = RegisterIcon(owner, p.id, p.guid);
            if (item == g_icons.end()) continue;
            item->icon.reset(CopyIcon(HICON(Handle(p.icon))), DestroyIcon);
        } else if (!item->learned || item->owner != owner || item->id != p.id || item->guid != p.guid) {
            continue;
        }
        // A MODIFY without ADD may have supplied just a newer picture. Merge
        // registration data without overwriting anything received here.
        if (!(item->fields & NIF_MESSAGE)) item->callback = p.callback;
        if (!(item->fields & NIF_TIP)) item->tip.assign(p.tip, wcsnlen(p.tip, ARRAYSIZE(p.tip)));
        if (!(item->fields & NIF_STATE)) item->hidden = p.hidden != 0;
        if (!item->hasVersion) item->version = p.version;
        if (item->hidden) item->place = {};
        item->learned = false;
        Classify(*item);
    }
}

}  // namespace own::front
