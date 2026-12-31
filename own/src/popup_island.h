// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>

#include <cmath>

namespace own::popup {

namespace wux = winrt::Windows::UI::Xaml;

// The visible empty region gives XAML an unconstrained root without painting a window
// or accepting input. The first press supplies the actual monitor and dimensions.
struct Island {
    static constexpr int kWidth = 256, kHeight = 96;
    HWND strip = nullptr, child = nullptr;
    wux::Hosting::DesktopWindowXamlSource source{nullptr};

    void Create(HINSTANCE app, PCWSTR name, WNDPROC proc) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = app;
        wc.lpszClassName = name;
        winrt::check_bool(RegisterClassW(&wc));
        strip = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"", WS_POPUP, 0, 0, kWidth,
                                kHeight, nullptr, nullptr, app, nullptr);
        winrt::check_bool(strip);
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        winrt::check_bool(region);
        if (!SetWindowRgn(strip, region, FALSE)) {
            DeleteObject(region);
            throw winrt::hresult_error(E_FAIL);
        }
        source = wux::Hosting::DesktopWindowXamlSource();
        auto native = source.as<IDesktopWindowXamlSourceNative>();
        winrt::check_hresult(native->AttachToWindow(strip));
        winrt::check_hresult(native->get_WindowHandle(&child));
        winrt::check_bool(
            SetWindowPos(child, nullptr, 0, 0, kWidth, kHeight, SWP_NOZORDER | SWP_SHOWWINDOW | SWP_NOACTIVATE));
    }

    void Show(const wux::UIElement& root) {
        source.Content(root);
        ShowWindow(strip, SW_SHOWNA);
    }

    static bool Ready(HWND strip, const wux::XamlRoot& root) {
        RECT r{};
        if (!root || !GetClientRect(strip, &r)) return false;
        const auto size = root.Size();
        const double scale = root.RasterizationScale();
        return std::lround(96 * scale) == GetDpiForWindow(strip) && std::lround(size.Width * scale) == r.right &&
               std::lround(size.Height * scale) == r.bottom;
    }

    // A synchronous HWND move can leave XAML measuring the previous screen for a frame.
    template <typename Show>
    void WhenReady(const wux::XamlRoot& root, wux::XamlRoot::Changed_revoker& resized, Show show) const {
        if (Ready(strip, root)) return show();
        resized = root.Changed(winrt::auto_revoke, [window = strip, show](const wux::XamlRoot& sender, auto&&) {
            if (Ready(window, sender)) show();
        });
    }
};

}  // namespace own::popup
