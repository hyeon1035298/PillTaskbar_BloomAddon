// SPDX-License-Identifier: GPL-3.0-only
//
// For a scenes file (panel-host.h): opens and closes an add-on's window again and again as a real flyout in the picture
// host, and counts what of it is left in the process. A window that leaves a handle or a GDI object behind each time
// takes the taskbar down with it after some thousand openings.
//
//   panel::Front front;
//   panel::Openings(front, "window", [] { return MakeWindow(); }, [] { LetGo(); });
#pragma once

#include <windows.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include <cstdio>
#include <functional>

#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.h>

namespace panel {

// Runs the messages of this thread until `done` says so, or for `ms`; whether `done` did.
inline bool PumpUntil(DWORD ms, const std::function<bool()>& done) {
    const ULONGLONG end = GetTickCount64() + ms;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (done && done()) return true;
        if (GetTickCount64() >= end) return false;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    }
}

// A window with an element to open flyouts from, on the host's own desktop. It has the keys there, which no window of
// the user's notices.
class Front {
public:
    winrt::Windows::UI::Xaml::Controls::Grid anchor;

    Front() {
        const int beyond = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 4000;
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"Static", L"", WS_POPUP | WS_VISIBLE, beyond, 0, 900, 1200,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        winrt::check_bool(window_ != nullptr);
        auto native = source_.as<IDesktopWindowXamlSourceNative>();
        winrt::check_hresult(native->AttachToWindow(window_));
        winrt::check_hresult(native->get_WindowHandle(&island_));
        SetWindowPos(island_, nullptr, 0, 0, 900, 1200, SWP_NOZORDER | SWP_SHOWWINDOW);
        source_.Content(anchor);
        PumpUntil(3000, [&] { return anchor.IsLoaded(); });
        SetActiveWindow(window_);
        SetFocus(island_);
    }
    ~Front() {
        source_.Close();
        DestroyWindow(window_);
    }
    Front(const Front&) = delete;
    Front& operator=(const Front&) = delete;

private:
    winrt::Windows::UI::Xaml::Hosting::DesktopWindowXamlSource source_;
    HWND window_ = nullptr, island_ = nullptr;
};

// Opens what `make` returns `times` times and closes it again; `closed` lets go of what belonged to it. Prints the
// process's handles, GDI and USER objects before and after, and fails the scene when one of them grew with the
// openings.
inline void Openings(const Front& front,
                     const char* what,
                     const std::function<winrt::Windows::UI::Xaml::Controls::Primitives::FlyoutBase()>& make,
                     const std::function<void()>& closed,
                     int times = 200) {
    struct Count {
        DWORD handles = 0, gdi = 0, user = 0;
    };
    auto count = [] {
        PumpUntil(300, nullptr);
        Count now;
        GetProcessHandleCount(GetCurrentProcess(), &now.handles);
        now.gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        now.user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        return now;
    };
    // XAML makes and keeps some on the first ones
    constexpr int kWarm = 20;
    Count before{}, half{};
    for (int i = -kWarm; i < times; i++) {
        if (i == 0) before = count();
        if (i == times / 2) half = count();
        auto flyout = make();
        flyout.ShowAt(front.anchor);
        if (!PumpUntil(3000, [&] { return flyout.IsOpen(); }))
            throw winrt::hresult_error(E_FAIL, L"the flyout did not open");
        PumpUntil(20, nullptr);
        bool gone = false;
        auto token = flyout.Closed(winrt::auto_revoke, [&](auto&&, auto&&) { gone = true; });
        flyout.Hide();
        if (!PumpUntil(3000, [&] { return gone; })) throw winrt::hresult_error(E_FAIL, L"the flyout did not close");
        closed();
    }
    Count after = count();
    printf("%s, %d openings: handles %lu, %lu, %lu; GDI objects %lu, %lu, %lu; USER objects %lu, %lu, %lu\n", what,
           times, before.handles, half.handles, after.handles, before.gdi, half.gdi, after.gdi, before.user, half.user,
           after.user);
    const long most = times / 5;  // XAML's own come and go by a few
    if (long(after.handles - before.handles) > most || long(after.gdi - before.gdi) > most ||
        long(after.user - before.user) > most)
        throw winrt::hresult_error(E_FAIL, L"each opening leaves something behind");
}

}  // namespace panel
