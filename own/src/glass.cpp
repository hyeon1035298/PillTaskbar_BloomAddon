// SPDX-License-Identifier: GPL-3.0-only
#include "glass.h"

#include <dispatcherqueue.h>
#include <dwmapi.h>

#include <unknwn.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.h>

#include "bloom_frost.h"

// windows.ui.composition.interop.h of the Windows SDK, of which llvm-mingw has only a part.
#undef INTERFACE
#define INTERFACE ICompositorDesktopInterop
DECLARE_INTERFACE_IID_(ICompositorDesktopInterop, IUnknown, "29E691FA-4567-4DCA-B319-D0F207EB6807") {
    STDMETHOD(CreateDesktopWindowTarget)(HWND window, BOOL topmost, void** target) PURE;
    STDMETHOD(EnsureOnThread)(DWORD thread) PURE;
};
#undef INTERFACE

template <>
inline constexpr winrt::guid winrt::impl::guid_v<ICompositorDesktopInterop>{
    0x29E691FA,
    0x4567,
    0x4DCA,
    {0xB3, 0x19, 0xD0, 0xF2, 0x07, 0xEB, 0x68, 0x07}};

namespace own {

namespace wuc = winrt::Windows::UI::Composition;

namespace {

constexpr DWORD kUseHostBackdrop = 17;  // DWMWA_USE_HOSTBACKDROPBRUSH, Windows 11

wuc::Compositor& TheCompositor() {
    static winrt::Windows::System::DispatcherQueueController queue{nullptr};
    static wuc::Compositor compositor{nullptr};
    if (!compositor) {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        DispatcherQueueOptions options{sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
        winrt::check_hresult(CreateDispatcherQueueController(
            options, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))));
        compositor = wuc::Compositor();
    }
    return compositor;
}

bool TransparencyOn() {
    DWORD on = 1, size = sizeof(on);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &on, &size);
    return on != 0;
}

}  // namespace

struct Glass::Parts {
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    wuc::SpriteVisual visual{nullptr};
    wuc::CompositionRoundedRectangleGeometry shape{nullptr};
};

Glass::Glass() : parts_(std::make_unique<Parts>()) {}
Glass::~Glass() = default;

std::unique_ptr<Glass> Glass::Behind(HWND window, const bloom::Look& look) {
    BOOL on = TRUE;
    if (!TransparencyOn() || FAILED(DwmSetWindowAttribute(window, kUseHostBackdrop, &on, sizeof(on)))) return nullptr;
    try {
        std::unique_ptr<Glass> glass(new Glass);
        Parts& p = *glass->parts_;
        wuc::Compositor& compositor = TheCompositor();
        auto desktop = compositor.as<ICompositorDesktopInterop>();
        winrt::check_hresult(desktop->CreateDesktopWindowTarget(window, FALSE, winrt::put_abi(p.target)));
        p.visual = compositor.CreateSpriteVisual();
        p.visual.RelativeSizeAdjustment({1, 1});
        p.visual.Brush(bloom::frost::MakeBrush(compositor, compositor.CreateHostBackdropBrush(), look.frost));
        p.shape = compositor.CreateRoundedRectangleGeometry();
        p.visual.Clip(compositor.CreateGeometricClip(p.shape));
        p.target.Root(p.visual);
        return glass;
    } catch (const winrt::hresult_error&) {
        return nullptr;
    }
}

void Glass::Shape(int width, int height, float radius) {
    parts_->shape.Size({float(width), float(height)});
    parts_->shape.CornerRadius({radius, radius});
}

}  // namespace own
