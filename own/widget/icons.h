// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <array>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>

#include "beside_clock.h"
#include "popups.h"
#include "widget_pixels.h"

namespace bloom::widget {

constexpr UINT kTrayCallback = WM_APP + 51;
constexpr UINT kFirstIcon = 1;
using own::widget_pixels::kSide;
inline UINT focusedIcon = 0;

struct Icon {
    UINT id;
    HICON image = nullptr;
    std::wstring tip;
    bool added = false;
    int looks = 10;  // for Windows' entry of this icon, a second apart

    NOTIFYICONDATAW Data() const {
        NOTIFYICONDATAW n{sizeof(n)};
        n.hWnd = window;
        n.uID = id;
        return n;
    }

    bool Publish() {
        if (!image) return false;
        auto n = Data();
        n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        n.uCallbackMessage = kTrayCallback;
        n.hIcon = image;
        wcsncpy_s(n.szTip, tip.c_str(), _TRUNCATE);
        if (added && Shell_NotifyIconW(NIM_MODIFY, &n)) return true;
        added = false;
        // A taskbar handover can keep the old record even after TaskbarCreated.
        if (!Shell_NotifyIconW(NIM_ADD, &n) && !Shell_NotifyIconW(NIM_MODIFY, &n)) return false;
        n.uVersion = NOTIFYICON_VERSION_4;
        if (!Shell_NotifyIconW(NIM_SETVERSION, &n)) {
            Shell_NotifyIconW(NIM_DELETE, &n);
            return false;
        }
        added = true;
        return true;
    }

    void Clear() {
        if (std::exchange(added, false)) {
            auto n = Data();
            Shell_NotifyIconW(NIM_DELETE, &n);
        }
        if (image) DestroyIcon(std::exchange(image, nullptr));
    }

    bool Bounds(RECT& rect) const {
        NOTIFYICONIDENTIFIER key{sizeof(key)};
        key.hWnd = window;
        key.uID = id;
        return added && SUCCEEDED(Shell_NotifyIconGetRect(&key, &rect)) && !IsRectEmpty(&rect);
    }
};

HICON AsIcon(const winrt::Windows::Storage::Streams::IBuffer& buffer, int width, int height) {
    if (width <= 0 || height <= 0 || width > kSide || height > kSide || buffer.Length() != width * height * 4u)
        return nullptr;
    std::array<uint32_t, kSide * kSide> pixels{};
    auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buffer);
    for (int y = 0; y < height; ++y) {
        auto row = pixels.data() + (y + own::widget_pixels::Top(height)) * kSide + (kSide - width) / 2;
        reader.ReadBytes({reinterpret_cast<uint8_t*>(row), unsigned(width * 4)});
        for (int x = 0; x < width; ++x) row[x] = own::widget_pixels::Straight(row[x]);
    }
    if (std::ranges::none_of(pixels, [](uint32_t p) { return p >> 24; })) return nullptr;
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = kSide;
    h.biHeight = -kSide;
    h.biPlanes = 1;
    h.biBitCount = 32;
    void* bits = nullptr;
    ICONINFO icon{TRUE};
    icon.hbmColor = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!icon.hbmColor) return nullptr;
    std::memcpy(bits, pixels.data(), sizeof(pixels));
    constexpr int kMaskPitch = ((kSide + 15) / 16) * 2;  // monochrome rows are WORD aligned
    std::array<BYTE, kMaskPitch * kSide> mask{};
    icon.hbmMask = CreateBitmap(kSide, kSide, 1, 1, mask.data());
    HICON result = icon.hbmMask ? CreateIconIndirect(&icon) : nullptr;
    if (icon.hbmMask) DeleteObject(icon.hbmMask);
    DeleteObject(icon.hbmColor);
    return result;
}

struct Icons {
    std::array<Icon, 2> slots{{{kFirstIcon}, {kFirstIcon + 1}}};
    unsigned painted = 0;
    bool busy = false, closing = false;
    ULONGLONG retry = 0, look = 0;

    static size_t Count() {
#ifdef BLOOM_WIDGET_MEMORY
        return g_widgets.front()->icons.size();
#else
        return 1;
#endif
    }

    static wux::FrameworkElement Drawing(size_t i) {
#ifdef BLOOM_WIDGET_MEMORY
        return g_widgets.front()->icons[i].canvas;
#else
        // Include the level below the drawing, but not the button's hit padding or focus ring.
        return Parent(g_widgets.front()->icon.canvas);
#endif
    }

    bool Ready() const {
        if (!painted || !Count()) return false;
        for (size_t i = 0; i < Count(); ++i)
            if (!slots[i].added) return false;
        return true;
    }

    void Restore() {
        if (closing) return;
        for (auto& icon : slots) {
            icon.added = false;
            if (icon.image) icon.Publish();
        }
    }

    // Serialize renders on the UI apartment. A setting change while XAML was painting
    // invalidates the entire snapshot, including its tooltip and the second memory meter.
    winrt::fire_and_forget Render(unsigned version) {
        busy = true;
        try {
            tray.UpdateLayout();
            const size_t count = Count();
            std::wstring tip = g_widgets.front()->tip;
            auto release = [](HICON icon) { DestroyIcon(icon); };
            std::array<std::unique_ptr<std::remove_pointer_t<HICON>, decltype(release)>, 2> frame;
            for (size_t i = 0; i < count; ++i) {
                auto content = Drawing(i);
                if (!content || content.ActualWidth() <= 0 || content.ActualHeight() <= 0)
                    throw winrt::hresult_error(E_PENDING);
                wuxm::Imaging::RenderTargetBitmap bitmap;
                double scale = 2;
#ifdef BLOOM_WIDGET_COFFEE
                // Match the meter and its rail with the cup alone. The timer extends below it.
                scale *= (kH + ui::kWidgetGap + ui::kWidgetRail) / kH;
#endif
                scale = std::min(scale, kSide / std::max(content.ActualWidth(), content.ActualHeight()));
                int width = int(std::lround(scale * content.ActualWidth()));
                int height = int(std::lround(scale * content.ActualHeight()));
                co_await bitmap.RenderAsync(content, width, height);
                if (closing || revision != version) break;
                auto pixels = co_await bitmap.GetPixelsAsync();
                if (closing || revision != version) break;
                frame[i].reset(AsIcon(pixels, bitmap.PixelWidth(), bitmap.PixelHeight()));
                if (!frame[i]) throw winrt::hresult_error(E_FAIL);
            }
            // A sample or settings change during the second render must not publish half of a pair.
            if (!closing && revision == version) {
                for (size_t i = 0; i < count; ++i) {
                    auto& icon = slots[i];
                    if (auto old = std::exchange(icon.image, frame[i].release())) DestroyIcon(old);
                    icon.tip = tip;
                    icon.Publish();
                }
                painted = version;
            }
        } catch (...) {
            retry = GetTickCount64() + 1000;
        }
        busy = false;
    }

    void Update() {
        if (closing || busy || GetTickCount64() < retry) return;
        if (Count() < slots.size()) slots.back().Clear();
        if (painted != revision) {
            Render(revision);
        } else if (!Ready()) {
            for (size_t i = 0; i < Count(); ++i)
                if (!slots[i].added && !slots[i].Publish()) retry = GetTickCount64() + 1000;
        }
    }

    bool Settling() const {
        return std::ranges::any_of(slots, [](const Icon& icon) { return icon.added && icon.looks; });
    }

    // Windows 10 keeps no such entries, and one that never comes is given up on.
    void Settle(const std::wstring& program) {
        if (!Settling() || GetTickCount64() < look) return;
        look = GetTickCount64() + 1000;
        HKEY choices = nullptr;
        RegOpenKeyExW(HKEY_CURRENT_USER, kIconChoices, 0, KEY_READ | KEY_SET_VALUE, &choices);
        for (auto& icon : slots)
            if (icon.added && icon.looks)
                icon.looks = !choices || ShowBesideClock(choices, program, icon.id) ? 0 : icon.looks - 1;
        if (choices) RegCloseKey(choices);
    }

    void Stop() {
        closing = true;
        for (auto& icon : slots) icon.Clear();
    }
};

}  // namespace bloom::widget

namespace bloom::tray {

inline void HoldTaskbar(HWND bar) {
    if (widget::strip) own::popups::Publish(widget::strip, bar ? widget::window : nullptr);
    if (!bar && widget::focusedIcon && GetForegroundWindow() == widget::strip) {
        NOTIFYICONDATAW n{sizeof(n)};
        n.hWnd = widget::window;
        n.uID = std::exchange(widget::focusedIcon, 0u);
        Shell_NotifyIconW(NIM_SETFOCUS, &n);
    }
}

}  // namespace bloom::tray
