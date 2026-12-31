// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <string>

#include "names.h"
#include "process.h"
#include "widget_source.h"

namespace own::popups {

inline constexpr UINT kAppearance = WM_APP + 87;  // refresh the open page's materials from its settings files
inline constexpr UINT kComingHoldMs = 2000;       // An existing widget or a command waiting for the bar.
inline constexpr UINT kPageOpenMs = 5000;         // A folder read, a new XAML island or the first audio snapshot.

// The strip stays shown even when empty. Only a live popup publishes its owner:
// the page itself, or the widget's tray callback window (never a target for close).
inline constexpr wchar_t kOpen[] = L"Bloom.Popup.Open";
inline constexpr wchar_t kMonitor[] = L"Bloom.Popup.Monitor";
inline constexpr wchar_t kSession[] = L"Bloom.Popup.Session";
inline constexpr wchar_t kLeaving[] = L"Bloom.Popup.Leaving";  // on a page that the bar has told to close
inline constexpr wchar_t kTicket[] = L"Bloom.Popup.Ticket";    // on the pill, before the page has a strip

inline void Publish(HWND strip, HWND owner) {
    if (!owner) {
        RemovePropW(strip, kOpen);
        RemovePropW(strip, kMonitor);
        RemovePropW(strip, kSession);
        return;
    }
    // Windows can move the strip before the bar hears that its monitor went away.
    if (GetPropW(strip, kOpen) == owner) return;
    HMONITOR monitor = MonitorFromWindow(strip, MONITOR_DEFAULTTONULL);
    if (!monitor || !SetPropW(strip, kMonitor, monitor)) return;
    // A widget reuses both HWNDs on the same monitor across openings.
    if (owner != strip) {
        static UINT_PTR next = 0;
        SetPropW(strip, kSession, HANDLE(++next));
    }
    if (!SetPropW(strip, kOpen, owner)) Publish(strip, nullptr);
}

inline UINT DismissMessage(bool bySession = false) {
    static const UINT message = RegisterWindowMessageW(L"Bloom.Popup.Dismiss");
    static const UINT session = RegisterWindowMessageW(L"Bloom.Popup.DismissSession");
    return bySession ? session : message;
}

// A posted request can outlive the popup or arrive after the widget moved screens.
inline bool Dismiss(HWND strip, UINT message, WPARAM target, LPARAM monitor) {
    if (message < 0xC000 || !target || !monitor) return false;
    const bool bySession = message == DismissMessage(true);
    if (!bySession && message != DismissMessage()) return false;
    return GetPropW(strip, bySession ? kSession : kOpen) == HANDLE(target) &&
           GetPropW(strip, kMonitor) == HANDLE(monitor);
}

inline void RequestClose(HWND strip, HMONITOR monitor) {
    // Pages and older widgets use the original owner-addressed message.
    HANDLE session = GetPropW(strip, kSession);
    if (GetPropW(strip, kOpen) == strip) SetPropW(strip, kLeaving, HANDLE(1));
    if (UINT message = DismissMessage(session != nullptr))
        PostMessageW(strip, message, WPARAM(session ? session : GetPropW(strip, kOpen)), LPARAM(monitor));
}

// A page's popup is open and nobody has told it to close.
inline bool Stays(HWND strip) {
    return GetPropW(strip, kOpen) == strip && !GetPropW(strip, kLeaving);
}

// The strip of one page's process. It stands before the page has a popup, and before it knows which page it is.
inline HWND StripOf(DWORD process) {
    for (HWND strip = nullptr; (strip = FindWindowExW(nullptr, strip, kPageClass, nullptr));) {
        DWORD pid = 0;
        if (process && GetWindowThreadProcessId(strip, &pid) && pid == process) return strip;
    }
    return nullptr;
}

// For a page that may show by now but has not published its popup, so that no owner can be named yet.
inline void TakeBack(HWND strip) {
    if (GetPropW(strip, kOpen)) return;
    SetPropW(strip, kLeaving, HANDLE(1));
    PostMessageW(strip, WM_CLOSE, 0, 0);
}

inline const std::wstring& PagesProgram() {
    static const auto program = [] {
        const auto self = SelfPath();
        const auto slash = self.rfind(L'\\');
        return slash == self.npos ? std::wstring{} : self.substr(0, slash + 1) + kPagesProgram;
    }();
    return program;
}

inline bool IsHelper(DWORD pid, bool page) {
    return bloom::widget_source::Matches(pid, page ? PagesProgram().c_str() : nullptr);
}

struct Anchor {
    PCWSTR strip;
    PCWSTR widget;
};
inline constexpr Anchor kPage{kPageClass, nullptr};
inline constexpr Anchor kWidgets[] = {
    {L"Bloom.Widget.Anchor.brightness", L"Bloom.Addon.Widget.brightness"},
    {L"Bloom.Widget.Anchor.keep-awake", L"Bloom.Addon.Widget.keep-awake"},
    {L"Bloom.Widget.Anchor.memory-clean", L"Bloom.Addon.Widget.memory-clean"},
};

// A widget's strip lives as long as its tray callback. Queue the cancellation behind
// NIN_SELECT on that same thread, even if XAML hasn't published a session yet.
inline void CancelWidget(HWND owner, HMONITOR monitor) {
    DWORD pid = 0;
    const DWORD thread = GetWindowThreadProcessId(owner, &pid);
    if (!thread || GetPropW(owner, L"Bloom.Widget.Ready") != HANDLE(1) || !IsHelper(pid, false)) return;
    for (auto kind : kWidgets) {
        for (HWND strip = nullptr; (strip = FindWindowExW(nullptr, strip, kind.strip, nullptr));) {
            if (GetWindowThreadProcessId(strip, nullptr) != thread) continue;
            if (!GetPropW(strip, kOpen) || GetPropW(strip, kMonitor) != monitor) {
                if (UINT message = DismissMessage()) PostMessageW(strip, message, WPARAM(owner), LPARAM(monitor));
            }
            return;
        }
    }
}

// Look up only our strip classes, without asking another UI thread to answer a message.
template <class Visit>
bool VisitOpen(Anchor kind, HMONITOR monitor, DWORD thread, Visit visit) {
    for (HWND strip = nullptr; (strip = FindWindowExW(nullptr, strip, kind.strip, nullptr));) {
        HWND owner = HWND(GetPropW(strip, kOpen));
        if (!owner) continue;
        DWORD pid = 0;
        const DWORD ui = GetWindowThreadProcessId(strip, &pid);
        if (!ui || (thread && ui != thread)) continue;
        HMONITOR screen = HMONITOR(GetPropW(strip, kMonitor));
        if (!screen || (monitor && screen != monitor)) continue;
        if (kind.widget) {
            wchar_t name[128];
            if (GetWindowThreadProcessId(owner, nullptr) != ui || GetPropW(owner, L"Bloom.Widget.Ready") != HANDLE(1) ||
                !GetClassNameW(owner, name, ARRAYSIZE(name)) || wcscmp(name, kind.widget))
                continue;
        } else if (owner != strip) {
            continue;
        }
        if (IsHelper(pid, !kind.widget) && GetPropW(strip, kOpen) == owner && visit(strip, screen)) return true;
    }
    return false;
}

template <class Visit>
bool VisitOpen(HMONITOR monitor, DWORD thread, Visit visit) {
    if (VisitOpen(kPage, monitor, thread, visit)) return true;
    for (auto kind : kWidgets)
        if (VisitOpen(kind, monitor, thread, visit)) return true;
    return false;
}

inline bool Open(HMONITOR monitor) {
    return monitor && VisitOpen(monitor, 0, [](HWND, HMONITOR) { return true; });
}

// Leave a widget's own toggle to its owner. An unrelated open panel must not shorten
// the hand-off to a different, still loading panel.
inline bool Close(HMONITOR monitor, HWND except = nullptr) {
    bool kept = false;
    if (monitor)
        VisitOpen(monitor, 0, [&](HWND strip, HMONITOR screen) {
            if (except && GetPropW(strip, kOpen) == except)
                kept = true;
            else
                RequestClose(strip, screen);
            return false;
        });
    return kept;
}

inline bool Foreground() {
    // XAML can put the flyout itself in front instead of the strip. The tray callback and
    // other windows on this same UI thread are not part of the popup.
    HWND front = GetForegroundWindow();
    if (!front) return false;
    HWND root = GetAncestor(front, GA_ROOTOWNER);
    if (!root || !GetPropW(root, kOpen)) {
        wchar_t name[64];
        if (!GetClassNameW(front, name, ARRAYSIZE(name)) || wcscmp(name, L"Xaml_WindowedPopupClass")) return false;
        root = nullptr;
    }
    const DWORD thread = GetWindowThreadProcessId(front, nullptr);
    return thread && VisitOpen(nullptr, thread, [root](HWND strip, HMONITOR) { return !root || strip == root; });
}

}  // namespace own::popups
