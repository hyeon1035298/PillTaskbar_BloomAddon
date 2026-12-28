// SPDX-License-Identifier: GPL-3.0-only
// PillPages.exe: shows one page of the add-on over the pill and ends when it is closed. own/build-pages.sh compiles
// this file in one unit with the add-on's source, right behind it, so it calls the add-on's own page builders. The
// add-on is not started: no hook, no symbol, nothing in another process.
//
// Usage: PillPages.exe folder|folder-menu|app|usage bottom|top|left|right <button: left top right bottom>
//                      <data folder> <usage file> <title> <folder or app ID>

#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>

#include "../src/edge.h"
#include "../src/file.h"
#include "../src/names.h"
#include "../src/windows_list.h"
#include "values.h"

namespace pages {

namespace wux = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;

struct Call {
    std::wstring page, usageFile, title, what;
    own::Edge edge;
    RECT button;
};

// The strip of the screen the pill stands on, as a window of its full length: the pages find their place from it as
// from the taskbar's. Its region is empty, so it is not seen and takes no click.
HWND MakeStrip(const Call& call, RECT& strip) {
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&call.button, MONITOR_DEFAULTTONEAREST), &monitor);
    strip = monitor.rcMonitor;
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
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = own::kPageClass;
    RegisterClassW(&c);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, own::kPageClass, call.title.c_str(), WS_POPUP,
                                  strip.left, strip.top, strip.right - strip.left, strip.bottom - strip.top, nullptr,
                                  nullptr, c.hInstance, nullptr);
    SetWindowRgn(window, CreateRectRgn(0, 0, 0, 0), FALSE);
    ShowWindow(window, SW_SHOWNA);
    return window;
}

void ShowApp(const Call& call, const wux::FrameworkElement& anchor, bool top) {
    folders::AppMenuModel model;
    model.folder = folders::kLooseFolder;
    model.app.label = call.title.substr(call.title.find(L' ') + 1);  // after the page's number
    model.app.loose = {.key = call.what, .appId = call.what};
    for (const own::AppWindow& w : own::windows_list::Read())
        if (w.app == call.what) {
            model.windows.push_back(w.handle);
            model.app.loose.path = w.path;
        }
    const double scale = anchor.XamlRoot().RasterizationScale();
    model.documents =
        folders::AppDocuments(call.what, int(bloom::LookFor(bloom::Style::kDefault, true).size.icon * scale + 0.5), 8);
    folders::ShowAppMenu(model, anchor, top);
}

void ShowUsage(const Call& call, HWND strip, const wux::FrameworkElement& anchor, bool top) {
    auto model = std::make_shared<usage::Model>();
    if (!usage::Parse(usage::Widen(own::ReadFileText(call.usageFile)), *model)) return;
    usage::OnModel(model);
    usage_detail::Toggle(strip, anchor, top);
}

bool Open() {
    return folders::g_popup && folders::g_popup->flyout && folders::g_popup->flyout.IsOpen();
}

int Show(const Call& call) {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    RECT strip;
    HWND window = MakeStrip(call, strip);
    wux::Hosting::DesktopWindowXamlSource source;
    auto native = source.as<IDesktopWindowXamlSourceNative>();
    HWND island = nullptr;
    winrt::check_hresult(native->AttachToWindow(window));
    winrt::check_hresult(native->get_WindowHandle(&island));
    SetWindowPos(island, nullptr, 0, 0, strip.right - strip.left, strip.bottom - strip.top,
                 SWP_NOZORDER | SWP_SHOWWINDOW);

    settings::Load();
    look::Update();
    auto const& f = settings::g.folders;
    folders::g_look = {f.showLabels,   f.iconSize,        f.appSpacing, f.popupGap,
                       f.cornerRadius, f.cornerSmoothing, f.popupScale};
    folders::g_root = folders::ExpandPath(settings::g.folders.path.c_str());
    folders::NoteTaskbarThread();
    folders::g_folderTaskbar = window;

    const double scale = double(GetDpiForWindow(window)) / 96;
    wuxc::Grid root;
    wuxc::Grid anchor;
    anchor.HorizontalAlignment(wux::HorizontalAlignment::Left);
    anchor.VerticalAlignment(wux::VerticalAlignment::Top);
    anchor.Width((call.button.right - call.button.left) / scale);
    anchor.Height((call.button.bottom - call.button.top) / scale);
    anchor.Margin({(call.button.left - strip.left) / scale, (call.button.top - strip.top) / scale, 0, 0});
    root.Children().Append(anchor);
    root.RequestedTheme(settings::Dark() ? wux::ElementTheme::Dark : wux::ElementTheme::Light);
    anchor.Loaded([&](auto&&, auto&&) {
        SetForegroundWindow(window);
        SetFocus(island);
        const bool top = call.edge == own::Edge::kTop;
        try {
            if (call.page == L"usage") {
                ShowUsage(call, window, anchor, top);
            } else if (call.page == L"app") {
                ShowApp(call, anchor, top);
            } else if (call.page == L"folder-menu") {
                folders::ShowFolderMenu(call.what, anchor, top);
            } else {
                const folders::Look look = folders::CurrentLook();
                folders::ShowFolderPopup(
                    folders::LoadPopupModel(call.what, int(look.iconSize * folders::UiScale(look) * scale + 0.5)),
                    anchor, top);
            }
        } catch (...) {
        }
    });
    source.Content(root);

    // One page may lead to another, and what was picked runs on a worker: over when neither is there for a while.
    constexpr UINT kLookMs = 100, kOverMs = 700;
    SetTimer(window, 1, kLookMs, nullptr);
    ULONGLONG last = GetTickCount64();
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        BOOL taken = FALSE;
        if (auto more = source.try_as<IDesktopWindowXamlSourceNative2>();
            more && SUCCEEDED(more->PreTranslateMessage(&m, &taken)) && taken)
            continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
        const ULONGLONG now = GetTickCount64();
        if (Open() || folders::g_jobs || folders::g_taskbarWork)
            last = now;
        else if (now - last > kOverMs)
            break;
    }
    return 0;
}

}  // namespace pages

int main() {
    int count = 0;
    wchar_t** given = CommandLineToArgvW(GetCommandLineW(), &count);
    constexpr int kArguments = 11;
    if (count != kArguments) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    pages::ReadValues(given[7]);
    pages::Call call{.page = given[1],
                     .usageFile = given[8],
                     .title = given[9],
                     .what = given[10],
                     .edge = own::EdgeNamed(given[2]),
                     .button = {_wtol(given[3]), _wtol(given[4]), _wtol(given[5]), _wtol(given[6])}};
    int code = 1;
    try {
        code = pages::Show(call);
    } catch (...) {
    }
    // The add-on's globals still hold XAML objects; they go with the process, not one by one after XAML.
    TerminateProcess(GetCurrentProcess(), code);
}
