// SPDX-License-Identifier: GPL-3.0-only
#include "compositor.h"

#include <dwmapi.h>

#include <winrt/Windows.System.h>

// CoreMessaging's CreateDispatcherQueueController, declared here: <dispatcherqueue.h> brings in windows.system.h, which
// llvm-mingw's headers fail to compile.
enum DISPATCHERQUEUE_THREAD_APARTMENTTYPE { DQTAT_COM_NONE = 0, DQTAT_COM_ASTA = 1, DQTAT_COM_STA = 2 };
enum DISPATCHERQUEUE_THREAD_TYPE { DQTYPE_THREAD_DEDICATED = 1, DQTYPE_THREAD_CURRENT = 2 };
struct DispatcherQueueOptions {
    DWORD dwSize;
    DISPATCHERQUEUE_THREAD_TYPE threadType;
    DISPATCHERQUEUE_THREAD_APARTMENTTYPE apartmentType;
};
extern "C" HRESULT WINAPI CreateDispatcherQueueController(DispatcherQueueOptions options, void** controller);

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

wuc::Compositor& TheCompositor() {
    static winrt::Windows::System::DispatcherQueueController queue{nullptr};
    static wuc::Compositor compositor{nullptr};
    if (!compositor) {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        DispatcherQueueOptions options{sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
        winrt::check_hresult(CreateDispatcherQueueController(options, winrt::put_abi(queue)));
        compositor = wuc::Compositor();
    }
    return compositor;
}

wuc::Desktop::DesktopWindowTarget TargetOf(HWND window) {
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    auto desktop = TheCompositor().as<ICompositorDesktopInterop>();
    winrt::check_hresult(desktop->CreateDesktopWindowTarget(window, FALSE, winrt::put_abi(target)));
    return target;
}

bool AllowBackdrop(HWND window) {
    constexpr DWORD kUseHostBackdrop = 17;  // DWMWA_USE_HOSTBACKDROPBRUSH, Windows 11
    BOOL on = TRUE;
    return SUCCEEDED(DwmSetWindowAttribute(window, kUseHostBackdrop, &on, sizeof(on)));
}

}  // namespace own
