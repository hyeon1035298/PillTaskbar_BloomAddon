// SPDX-License-Identifier: GPL-3.0-only
//
// A stand-in for Windows' taskbar, for PillTaskbar's picture host (panel-host.cpp): the elements
// the mod looks for, by the class and the name it looks for them with, with made-up apps, tray
// icons and usage in them. The mod's own functions put the pill, the planes, the meter and the
// Bloom button on them, find the taskbar by the window of FakeWindow and cut that window to the
// pill, so a picture shows what they do to a tree of this shape. What only Windows' own tree can
// show (its sizes on another build, its states' timing) it does not.
//
// Every scene prints the pieces of the window left by the mod's region: where a click on the
// taskbar goes to the taskbar.

#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include "song-mock.h"

namespace {
namespace mock {

namespace wuxc = winrt::Windows::UI::Xaml::Controls;
namespace wuxm = winrt::Windows::UI::Xaml::Media;

// ---- elements that answer to the class names of the taskbar's own ------------------------

struct FakeGrid : wuxc::GridT<FakeGrid> {
    std::wstring name;
    explicit FakeGrid(PCWSTR of) : name(of) {}
    winrt::hstring GetRuntimeClassName() const { return winrt::hstring(name); }
};

struct FakeControl : wuxc::ContentControlT<FakeControl> {
    std::wstring name;
    explicit FakeControl(PCWSTR of) : name(of) {}
    winrt::hstring GetRuntimeClassName() const { return winrt::hstring(name); }
};

wuxc::ContentControl Control(PCWSTR of, PCWSTR name = L"") {
    wuxc::ContentControl control = winrt::make<FakeControl>(of);
    control.Name(name);
    return control;
}

wuxc::ControlTemplate Template(std::wstring const& body) {
    return Markup::XamlReader::Load(
               L"<ControlTemplate xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/"
               L"presentation\" xmlns:x=\"http://schemas.microsoft.com/winfx/2006/xaml\" "
               L"TargetType=\"ContentControl\">" +
               body + L"</ControlTemplate>")
        .as<wuxc::ControlTemplate>();
}

winrt::Windows::UI::Color Rgb(uint32_t rgb) {
    return look::ToColor(0xFF000000 | rgb);
}

wuxc::TextBlock Glyph(PCWSTR text, double size) {
    wuxc::TextBlock glyph;
    glyph.Text(text);
    glyph.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
    glyph.FontSize(size);
    glyph.HorizontalAlignment(HorizontalAlignment::Center);
    glyph.VerticalAlignment(VerticalAlignment::Center);
    return glyph;
}

wuxc::StackPanel Stack(PCWSTR name, bool upright) {
    wuxc::StackPanel stack;
    stack.Name(name);
    stack.Orientation(upright ? wuxc::Orientation::Vertical : wuxc::Orientation::Horizontal);
    return stack;
}

// ---- apps ------------------------------------------------------------------------------------

struct App {
    uint32_t colour;
    PCWSTR glyph;
    double radius = 7;  // of its icon's own shape
    // The states Windows puts its button in.
    PCWSTR state = L"InactiveNormal";
    PCWSTR line = L"NoRunningIndicator";
    double progress = 0;
    PCWSTR label = nullptr;
};

constexpr PCWSTR kRuns = L"InactiveRunningIndicator", kInUse = L"ActiveRunningIndicator";

// Windows' button for an app: its plates, the line under a running app and a task's progress,
// with the states that fill them. The colours stand in for Windows' own.
std::wstring TaskButton(bool upright, bool labelled) {
    auto fill = [](PCWSTR state, PCWSTR colour, bool two) {
        std::wstring xaml = std::wstring(L"<VisualState x:Name=\"") + state + L"\"><VisualState.Setters>";
        if (*colour)
            xaml += std::wstring(L"<Setter Target=\"BackgroundElement.Background\" Value=\"") + colour + L"\"/>";
        if (two) {
            xaml +=
                L"<Setter Target=\"MultiWindowElement.Visibility\" Value=\"Visible\"/>"
                L"<Setter Target=\"BackgroundElement.Margin\" Value=\"2,4,5,4\"/>";
        }
        return xaml + L"</VisualState.Setters></VisualState>";
    };
    auto line = [](PCWSTR state, PCWSTR colour, PCWSTR width) {
        return std::wstring(L"<VisualState x:Name=\"") + state +
               L"\"><VisualState.Setters><Setter Target=\"RunningIndicator.Fill\" Value=\"" + colour +
               L"\"/><Setter Target=\"RunningIndicator.Width\" Value=\"" + width +
               L"\"/></VisualState.Setters></VisualState>";
    };
    PCWSTR margin = upright ? L"4,2,4,2" : L"2,4,2,4";
    PCWSTR lineAt = upright ? L"HorizontalAlignment=\"Left\" VerticalAlignment=\"Center\" Margin=\"1,0,0,0\""
                            : L"HorizontalAlignment=\"Center\" VerticalAlignment=\"Bottom\" Margin=\"0,0,0,1\"";
    return std::wstring(
               L"<Grid x:Name=\"IconPanel\"><VisualStateManager.VisualStateGroups>"
               L"<VisualStateGroup x:Name=\"CommonStates\">") +
           fill(L"InactiveNormal", L"", false) + fill(L"InactivePointerOver", L"#22888888", false) +
           fill(L"ActiveNormal", L"#44888888", false) + fill(L"MultiWindowNormal", L"", true) +
           fill(L"MultiWindowActive", L"#44888888", true) + fill(L"RequestingAttentionNormal", L"#33C42B1C", false) +
           L"</VisualStateGroup><VisualStateGroup x:Name=\"RunningIndicatorStates\">"
           L"<VisualState x:Name=\"NoRunningIndicator\"><VisualState.Setters>"
           L"<Setter Target=\"RunningIndicator.Visibility\" Value=\"Collapsed\"/></VisualState.Setters></VisualState>" +
           line(kRuns, L"#888888", L"6") + line(kInUse, L"#4CC2FF", L"16") +
           line(L"RequestingAttentionRunningIndicator", L"#FFB900", L"6") +
           line(L"TaskPausedRunningIndicator", L"#FFB900", L"16") +
           L"</VisualStateGroup></VisualStateManager.VisualStateGroups>"
           L"<Border x:Name=\"MultiWindowElement\" Visibility=\"Collapsed\" Margin=\"5,4,2,4\""
           L" CornerRadius=\"{TemplateBinding CornerRadius}\"/>"
           L"<Border x:Name=\"BackgroundElement\" Background=\"Transparent\" Margin=\"" +
           margin +
           L"\" CornerRadius=\"{TemplateBinding CornerRadius}\"/>"
           L"<Rectangle x:Name=\"RunningIndicator\" Height=\"3\" RadiusX=\"1.5\" RadiusY=\"1.5\" " +
           lineAt + L"/>" +
           (labelled
                ? L"<StackPanel Orientation=\"Horizontal\" Margin=\"10,0,14,0\">"
                  L"<ContentPresenter x:Name=\"Icon\" VerticalAlignment=\"Center\"/>"
                  L"<TextBlock x:Name=\"LabelControl\" Text=\"{TemplateBinding Tag}\" FontSize=\"12\""
                  L" Margin=\"8,0,0,0\" VerticalAlignment=\"Center\"/></StackPanel>"
                : L"<ContentPresenter x:Name=\"Icon\" HorizontalAlignment=\"Center\" VerticalAlignment=\"Center\"/>") +
           L"<Grid x:Name=\"ProgressIndicator\" Width=\"20\" Height=\"3\" Tag=\"0\" Background=\"#66888888\""
           L" Visibility=\"Collapsed\" CornerRadius=\"1.5\" " +
           lineAt +
           L"><Border Background=\"#4CC2FF\" HorizontalAlignment=\"Left\" CornerRadius=\"1.5\"/></Grid></Grid>";
}

wuxc::ContentControl Button(App const& app, bool upright) {
    double cell = settings::g.size.iconSize + settings::g.size.iconSpacing;
    auto button = Control(L"Taskbar.TaskListButton");
    button.Template(Template(TaskButton(upright, app.label)));
    if (upright) {
        button.Height(cell);
    } else if (!app.label) {
        button.Width(cell);
    }
    button.HorizontalContentAlignment(HorizontalAlignment::Stretch);
    button.VerticalContentAlignment(VerticalAlignment::Stretch);
    double size = settings::g.size.iconSize;
    wuxc::Border icon;
    icon.Width(size);
    icon.Height(size);
    icon.CornerRadius(CornerRadiusHelper::FromUniformRadius(app.radius));
    icon.Background(wuxm::SolidColorBrush(Rgb(app.colour)));
    auto glyph = Glyph(app.glyph, 16);
    glyph.Foreground(wuxm::SolidColorBrush(Rgb(0xFAFAFA)));
    icon.Child(glyph);
    button.Content(icon);
    if (app.label) {
        button.Tag(winrt::box_value(app.label));
    }
    return button;
}

void PutInState(wuxc::ContentControl const& button, App const& app) {
    VisualStateManager::GoToState(button, app.state, false);
    VisualStateManager::GoToState(button, app.line, false);
    if (app.progress > 0) {
        auto bar = core::ChildNamed(core::ChildNamed(button, L"IconPanel"), L"ProgressIndicator").as<wuxc::Grid>();
        bar.Visibility(Visibility::Visible);
        bar.Children().GetAt(0).as<wuxc::Border>().Width(app.progress * bar.Width());
    }
}

std::vector<App> const kApps = {
    {0x2F6FE4, L"\uE8B7"},
    {0xE9A23B, L"\uE774", 16, L"InactiveNormal", kRuns},
    {0x2FA37C, L"\uE943", 7, L"ActiveNormal", kInUse},
    {0x8A5BD6, L"\uE8BD", 16, L"MultiWindowNormal", kRuns},
    {0xD64B6A, L"\uE8D6"},
    {0x3A3F4B, L"\uE756", 7, L"InactiveNormal", kRuns},
};
std::vector<App> const kStates = {
    {0x2F6FE4, L"\uE8B7"},
    {0xE9A23B, L"\uE774", 7, L"InactivePointerOver"},
    {0x2FA37C, L"\uE943", 7, L"InactiveNormal", kRuns},
    {0x8A5BD6, L"\uE8BD", 7, L"ActiveNormal", kInUse},
    {0xD64B6A, L"\uE8D6", 7, L"MultiWindowNormal", kRuns},
    {0x3A3F4B, L"\uE756", 7, L"MultiWindowActive", kInUse},
    {0x2B88D8, L"\uE715", 7, L"RequestingAttentionNormal", L"RequestingAttentionRunningIndicator"},
    {0x107C41, L"\uE896", 7, L"InactiveNormal", kRuns, 0.6},
    {0x5B6472, L"\uE896", 7, L"InactiveNormal", L"TaskPausedRunningIndicator"},
};
std::vector<App> const kLabels = {
    {0x2F6FE4, L"\uE8B7", 7, L"InactiveNormal", L"NoRunningIndicator", 0, L"탐색기"},
    {0xE9A23B, L"\uE774", 7, L"InactiveNormal", kRuns, 0, L"브라우저"},
    {0x2FA37C, L"\uE943", 7, L"ActiveNormal", kInUse, 0, L"편집기"},
    {0x8A5BD6, L"\uE8BD", 7, L"MultiWindowNormal", kRuns, 0, L"대화"},
    {0x2B88D8, L"\uE715", 7, L"RequestingAttentionNormal", L"RequestingAttentionRunningIndicator", 0, L"메일"},
};

std::vector<App> Many() {
    auto apps = kApps;
    apps.insert(apps.end(), kApps.begin(), kApps.end());
    apps[8].state = L"InactiveNormal";  // one app is in use
    apps[8].line = kRuns;
    return apps;
}

wuxc::ContentControl StartButton(bool upright) {
    auto button = Control(L"Taskbar.ExperienceToggleButton", L"");
    Automation::AutomationProperties::SetAutomationId(button, L"StartButton");
    button.Template(Template(std::wstring(L"<Grid x:Name=\"ExperienceToggleButtonRootPanel\"><Grid>"
                                          L"<Border x:Name=\"BackgroundElement\" CornerRadius=\"4\" Margin=\"") +
                             (upright ? L"4,2,4,2" : L"2,4,2,4") + L"\"/><ContentPresenter/></Grid></Grid>"));
    button.HorizontalContentAlignment(HorizontalAlignment::Center);
    double cell = settings::g.size.iconSize + settings::g.size.iconSpacing;
    upright ? button.Height(cell) : button.Width(cell);
    wuxc::Grid holder;
    holder.VerticalAlignment(VerticalAlignment::Center);
    holder.HorizontalAlignment(HorizontalAlignment::Center);
    wuxc::Grid stock = winrt::make<FakeGrid>(L"Microsoft.UI.Xaml.Controls.AnimatedVisualPlayer");
    stock.Name(L"Icon");
    stock.Width(24);
    stock.Height(24);
    holder.Children().Append(stock);
    button.Content(holder);
    return button;
}

// ---- the tray ----------------------------------------------------------------------------------

wuxc::ContentControl GlyphIcon(PCWSTR glyph) {
    auto icon = Control(L"SystemTray.IconView", L"SystemTrayIcon");
    icon.Template(Template(L"<Grid x:Name=\"ContainerGrid\"><ContentPresenter x:Name=\"ContentPresenter\"/></Grid>"));
    wuxc::Grid content, padded;
    content.Name(L"ContentGrid");
    padded.Name(L"ContainerGrid");
    padded.VerticalAlignment(VerticalAlignment::Center);
    padded.Children().Append(Glyph(glyph, 16));
    wuxc::Grid text = winrt::make<FakeGrid>(L"SystemTray.TextIconContent");
    text.Children().Append(padded);
    content.Children().Append(text);
    icon.Content(content);
    return icon;
}

wuxc::ContentControl TrayButton(PCWSTR of, PCWSTR name, winrt::Windows::UI::Xaml::UIElement const& content) {
    auto button = Control(of, name);
    button.Template(
        Template(L"<Grid Background=\"Transparent\" CornerRadius=\"{TemplateBinding CornerRadius}\""
                 L" Padding=\"{TemplateBinding Padding}\"><ContentPresenter VerticalAlignment=\"Center\"/></Grid>"));
    button.VerticalAlignment(VerticalAlignment::Stretch);
    button.Content(content);
    return button;
}

wuxc::StackPanel Clock(bool upright) {
    auto lines = Stack(L"", true);
    wuxc::TextBlock time;
    time.Name(L"TimeInnerTextBlock");
    time.Text(upright ? L"15\n12" : L"15:12");
    time.HorizontalAlignment(upright ? HorizontalAlignment::Center : HorizontalAlignment::Right);
    lines.Children().Append(time);
    if (settings::g.tray.clock == settings::Clock::kTimeDate && !upright) {
        wuxc::TextBlock date;
        date.Name(L"DateInnerTextBlock");
        date.Text(L"2026-01-04");
        date.FontSize(12);
        lines.Children().Append(date);
    }
    lines.VerticalAlignment(VerticalAlignment::Center);
    return lines;
}

wuxc::Grid Tray(bool isGrid, bool upright) {
    std::vector<FrameworkElement> parts;
    parts.push_back(TrayButton(L"SystemTray.ChevronIconView", L"", Glyph(L"\uE70E", 12)));
    auto quick = Stack(L"", upright);
    quick.Children().Append(GlyphIcon(L"\uE701"));
    quick.Children().Append(GlyphIcon(L"\uE767"));
    parts.push_back(TrayButton(L"SystemTray.OmniButton", L"ControlCenterButton", quick));
    auto clock = Control(L"SystemTray.IconView", L"DateTimeIcon");
    clock.HorizontalContentAlignment(HorizontalAlignment::Stretch);
    clock.Content(Clock(upright));
    parts.push_back(TrayButton(L"SystemTray.OmniButton", L"NotificationCenterButton", clock));

    wuxc::Panel panel{nullptr};
    if (isGrid) {
        wuxc::Grid grid;
        for (int i = 0; i < (int)parts.size(); i++) {
            if (upright) {
                wuxc::RowDefinition row;
                row.Height(GridLengthHelper::Auto());
                grid.RowDefinitions().Append(row);
                wuxc::Grid::SetRow(parts[i], i);
            } else {
                wuxc::ColumnDefinition column;
                column.Width(GridLengthHelper::Auto());
                grid.ColumnDefinitions().Append(column);
                wuxc::Grid::SetColumn(parts[i], i);
            }
        }
        panel = grid;
    } else {
        panel = Stack(L"", upright);
    }
    panel.Name(L"SystemTrayFrameGrid");
    for (auto const& part : parts) {
        panel.Children().Append(part);
    }
    wuxc::Grid tray = winrt::make<FakeGrid>(L"SystemTray.SystemTrayFrame");
    tray.Children().Append(panel);
    return tray;
}

// ---- usage ---------------------------------------------------------------------------------------

// Made-up logos in the file kind the real ones come in; the real ones from the folder PANEL_LOGOS names.
std::wstring LogoFile(PCWSTR name, char const* drawing) {
    if (auto* real = _wgetenv(L"PANEL_LOGOS")) return std::wstring(real) + L"\\official-" + name + L".svg";
    std::wstring path = std::wstring(_wgetenv(L"LOCALAPPDATA")) + L"\\mock-" + name + L".svg";
    if (FILE* file = _wfopen(path.c_str(), L"wb")) {
        fprintf(file, "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\">%s</svg>", drawing);
        fclose(file);
    }
    return path;
}

std::shared_ptr<const usage::Model> MadeUpUsage(bool logos, bool noWeek = false) {
    auto model = std::make_shared<usage::Model>();
    model->writtenAt = usage::Now();
    auto add = [&](PCWSTR kind, PCWSTR name, double used, std::wstring icon) {
        usage::Account a;
        a.id = a.kind = kind;
        a.name = name;
        a.hasIcon = logos;
        a.icon = logos ? std::move(icon) : L"";
        a.fetchedAt = model->writtenAt;
        a.limits.push_back({.mins = 10080, .used = used, .key = L"week", .name = L"주간"});
        model->accounts.push_back(std::move(a));
    };
    add(L"claude", L"Claude", 53,
        LogoFile(L"claude",
                 "<g stroke=\"#D97757\" stroke-width=\"2.8\" stroke-linecap=\"round\">"
                 "<path d=\"M12 2.5V21.5M2.5 12H21.5M5.3 5.3L18.7 18.7M5.3 18.7L18.7 5.3\"/></g>"));
    add(L"chatgpt", L"ChatGPT", 85,
        LogoFile(L"chatgpt",
                 "<path fill=\"none\" stroke=\"#000000\" stroke-width=\"2.6\""
                 " d=\"M12 2.6L20.1 7.3V16.7L12 21.4L3.9 16.7V7.3Z\"/>"));
    add(L"gemini", L"Gemini", 95,
        LogoFile(L"gemini",
                 "<path fill=\"#4285F4\" d=\"M12 1C12 8 16 12 23 12C16 12 12 16 12 23C12 16 8 12 1 12"
                 "C8 12 12 8 12 1Z\"/>"));
    if (noWeek) {
        model->accounts[0].limits = {{.mins = 300, .used = 42, .key = L"session", .name = L"5시간"},
                                     {.mins = 10080, .used = 7, .key = L"week-fable", .name = L"Fable 주간"}};
    }
    return model;
}

// ---- the taskbar's window --------------------------------------------------------------------------

// What the mod goes through from a taskbar's window to its XAML (core::TaskbarElement): the task
// band's window, the site it keeps and the host that site gives.
struct FakeHost {
    void* other = nullptr;
    void* element = nullptr;
};
FakeHost g_host;
void* g_siteTable;
void* g_site = &g_siteTable;

void* WINAPI HostOf(void*, void** host) {
    host[0] = &g_host;
    host[1] = nullptr;
    return host;
}
void WINAPI NoRelease(void*) {}

HWND g_window;

// A taskbar window that is never shown, on the desktop of the picture host's own.
HWND FakeWindow(FrameworkElement const& content, bool upright) {
    static HWND band = [] {
        // The element's place in the host is read off this function's first instructions.
        static const BYTE kFrameHeight[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x83, 0xC1, offsetof(FakeHost, element)};
        core::TaskbarHost_FrameHeight_Original =
            reinterpret_cast<decltype(core::TaskbarHost_FrameHeight_Original)>(const_cast<BYTE*>(kFrameHeight));
        core::CTaskBand_ITaskListWndSite_vftable = &g_siteTable;
        core::CTaskBand_GetTaskbarHost_Original =
            reinterpret_cast<decltype(core::CTaskBand_GetTaskbarHost_Original)>(&HostOf);
        core::std__Ref_count_base__Decref_Original =
            reinterpret_cast<decltype(core::std__Ref_count_base__Decref_Original)>(&NoRelease);
        g_siteTable = &g_siteTable;
        for (PCWSTR name : {L"Shell_TrayWnd", L"MockTaskBand"}) {
            WNDCLASSW wc{.lpfnWndProc = DefWindowProcW,
                         .cbWndExtra = sizeof(void*),
                         .hInstance = GetModuleHandleW(nullptr),
                         .lpszClassName = name};
            RegisterClassW(&wc);
        }
        HWND made = CreateWindowExW(0, L"MockTaskBand", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(made, 0, reinterpret_cast<LONG_PTR>(&g_site));
        return made;
    }();
    if (g_window) {
        DestroyWindow(g_window);
    }
    g_window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"Shell_TrayWnd", L"", WS_POPUP, 0, 0,
                               upright ? 400 : 8000, upright ? 8000 : 400, nullptr, nullptr, GetModuleHandleW(nullptr),
                               nullptr);
    SetPropW(g_window, L"TaskbandHWND", band);
    // As the memory add-on writes them: 62 and 38 %, its filled icon, running.
    SetPropW(g_window, island::kFiguresProp, reinterpret_cast<HANDLE>(ULONG_PTR(62 | 38 << 8 | 1 << 16 | 1 << 24)));
    g_host.element = winrt::get_abi(content);
    core::NoteSide(g_window);
    return g_window;
}

// The taskbar's own window with `frame` as all of its content.
void PutInWindow(FrameworkElement const& frame) {
    static Hosting::DesktopWindowXamlSource source{nullptr};  // until the program ends
    source = Hosting::DesktopWindowXamlSource();
    auto native = source.as<IDesktopWindowXamlSourceNative>();
    HWND island = nullptr;
    SetWindowPos(g_window, nullptr, 0, 0, 2560, (int)settings::g.size.taskbarHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    winrt::check_hresult(native->AttachToWindow(g_window));
    winrt::check_hresult(native->get_WindowHandle(&island));
    source.Content(frame);
    RECT room;
    GetClientRect(g_window, &room);
    SetWindowPos(island, nullptr, 0, 0, room.right, room.bottom, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    ShowWindow(g_window, SW_SHOWNOACTIVATE);
}

void PrintRegion() {
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (GetWindowRgn(g_window, region) != ERROR) {
        std::vector<BYTE> bytes(GetRegionData(region, 0, nullptr));
        auto* data = reinterpret_cast<RGNDATA*>(bytes.data());
        GetRegionData(region, (DWORD)bytes.size(), data);
        printf("  the window's pieces:");
        for (DWORD i = 0; i < data->rdh.nCount; i++) {
            RECT r = reinterpret_cast<RECT*>(data->Buffer)[i];
            printf(" %ld,%ld-%ld,%ld", r.left, r.top, r.right, r.bottom);
        }
        printf("\n");
    }
    DeleteObject(region);
}

// The visuals of the mod's own on the elements under `e`: none once it has gone.
int LayersUnder(DependencyObject const& e) {
    auto element = e.try_as<FrameworkElement>();
    int count = element && core::LayerOn(element, false) ? 1 : 0;
    for (int i = 0; i < wuxm::VisualTreeHelper::GetChildrenCount(e); i++) {
        count += LayersUnder(wuxm::VisualTreeHelper::GetChild(e, i));
    }
    return count;
}

// ---- a taskbar -------------------------------------------------------------------------------------

enum class TrayKind { kGrid, kStack, kNone, kInList, kGridInList };

bool InList(TrayKind tray) {
    return tray == TrayKind::kInList || tray == TrayKind::kGridInList;
}

struct Plan {
    std::vector<App> apps = kApps;
    TrayKind tray = TrayKind::kGrid;
    bool upright = false;  // at the left edge
    double length = 0;     // of the taskbar's window along its edge, in DIPs; 0: as the pill needs
    bool usage = true, logos = true;
    bool noWeek = false;  // the first account has a 5-hour limit and a model's week alone
    // What is changed once it stands: another style and accent before, the other theme, or
    // another length; or the mod takes all of it off again.
    bool restyled = false, rethemed = false, restored = false;
    double lengthBefore = 0;
    std::optional<SongPlan> song;
    bool keys = false;         // the pointer is on the song
    std::optional<bool> call;  // with the microphone off
    bool late = false;         // the tray comes into the list once the pill stands
    bool plain = false;        // as Windows has it, the mod not at work
    // The frame is the whole content of the taskbar's own window, as with its tray in the list on
    // Windows. The picture shows none of it: its scene is there for the window's pieces.
    bool own = false;
};

void After(int ms, std::function<void()> work) {
    DispatcherTimer timer;
    timer.Interval(std::chrono::milliseconds(ms));
    timer.Tick([timer, work](auto&&, auto&&) {
        timer.Stop();
        core::Guard(L"Mock", work);
    });
    timer.Start();
}

panel::Shot Taskbar(Plan const& plan) {
    bool upright = plan.upright;
    auto want = settings::g.pill.uiStyle;
    auto accent = look::Accent();
    if (plan.restyled) {
        settings::g.pill.uiStyle = want == look::Style::kGlass ? look::Style::kDefault : look::Style::kGlass;
        std::lock_guard guard(look::g_accentLock);
        look::g_accent = {0xFFFF9EC6, 0xFFC2185B};
    }

    wuxc::Grid container;
    double thick = settings::g.size.taskbarHeight;
    double length = plan.length > 0 ? plan.length : upright ? 760 : 960;
    double first = plan.lengthBefore > 0 ? plan.lengthBefore : length;
    upright ? container.Width(thick) : container.Height(thick);
    upright ? container.Height(first) : container.Width(first);

    wuxc::Grid frame = winrt::make<FakeGrid>(L"Taskbar.TaskbarFrame");
    wuxc::Grid root;
    root.Name(L"RootGrid");
    auto list = Stack(L"TaskbarFrameRepeater", upright);
    auto start = StartButton(upright);
    list.Children().Append(start);
    std::vector<wuxc::ContentControl> buttons;
    for (auto const& app : plan.apps) {
        buttons.push_back(Button(app, upright));
        list.Children().Append(buttons.back());
    }
    root.Children().Append(list);
    frame.Children().Append(root);
    if (!plan.own) {
        container.Children().Append(frame);
    }
    auto trayItem = Control(L"Taskbar.TaskbarExtensionElement");
    if (plan.tray != TrayKind::kNone) {
        auto tray = Tray(plan.tray == TrayKind::kGrid || plan.tray == TrayKind::kGridInList, upright);
        if (InList(plan.tray)) {
            tray.Height(thick);
            trayItem.Content(tray);
            // As wide as Windows keeps it off the apps.
            upright ? trayItem.Margin({0, 58, 0, 0}) : trayItem.Margin({58, 0, 0, 0});
            if (!plan.late) {
                list.Children().Append(trayItem);
            }
        } else {
            container.Children().Append(tray);
        }
    }

    HWND hwnd = FakeWindow(plan.own ? frame : container, upright);
    core::NoteUiThread();
    hooks::g_features.pill = hooks::g_features.usage = hooks::g_features.start = true;
    usage::g_uis.clear();
    usage::g_model = plan.usage ? MadeUpUsage(plan.logos, plan.noWeek) : nullptr;
    media::g_uis.clear();
    media::g_now = {};
    media::g_taskbars = {hwnd};
    call::g_uis.clear();
    call::g_shown = {};
    call::g_taskbars = {hwnd};
    if (plan.song) Song(*plan.song);
    if (plan.call) Call(*plan.call);

    if (plan.rethemed) {
        bool dark = settings::Dark();
        container.RequestedTheme(dark ? ElementTheme::Light : ElementTheme::Dark);
    }
    (plan.own ? frame : container).Loaded([=](auto&&, auto&&) {
        for (size_t i = 0; i < plan.apps.size(); i++) {
            PutInState(buttons[i], plan.apps[i]);
        }
        if (plan.plain) {
            return;
        }
        core::Guard(L"Mock", [&] {
            if (InList(plan.tray) && !plan.own) {
                // A frame that is the whole content fills the window, its pill in the middle.
                core::Set(root, FrameworkElement::HorizontalAlignmentProperty(),
                          winrt::box_value(HorizontalAlignment::Center));
                core::Set(root, FrameworkElement::MaxWidthProperty(), winrt::box_value(first - 20));
                pill::StylePieces(frame, nullptr, upright, true);
                pill::TrackTrayFit(frame);
            } else if (upright) {
                pill::StyleSideFrame(frame, hwnd);
            } else {
                pill::StyleFrame(frame, hwnd);
            }
            for (auto const& button : buttons) {
                pill::StyleTaskButton(button);
            }
            core::FindDescendant(
                container,
                [](FrameworkElement const& e) {
                    auto cls = winrt::get_class_name(e);
                    if (std::wstring_view(cls).starts_with(L"SystemTray.") &&
                        std::wstring_view(cls).ends_with(L"IconView")) {
                        pill::StyleIcon(e);
                    }
                    return false;
                },
                40);
            usage::RenderOn(hwnd);
            call::ShowOn(hwnd);
            media::ShowOn(hwnd, true);
            if (auto* song = plan.keys ? media::UiOf(hwnd) : nullptr) {
                song->pointed = true;
                media::ShowKeys(*song);
            }
            start::OnButton(start);
        });
        if (plan.restored) {
            After(60, [=] {
                int before = LayersUnder(container);
                entry::RestoreAll();
                printf("  the mod's visuals: %d, then %d\n", before, LayersUnder(container));
            });
        }
        if (plan.rethemed) {
            After(60, [=] { container.RequestedTheme(ElementTheme::Default); });
        }
        if (plan.restyled) {
            After(60, [=] {
                settings::g.pill.uiStyle = want;
                {
                    std::lock_guard guard(look::g_accentLock);
                    look::g_accent = accent;
                }
                entry::Restyle();
            });
        }
        if (first != length) {
            After(60, [=] {
                upright ? container.Height(length) : container.Width(length);
                if (InList(plan.tray)) {
                    core::Set(root, FrameworkElement::MaxWidthProperty(), winrt::box_value(length - 20));
                }
            });
        }
        if (plan.late) {
            After(60, [=] { list.Children().Append(trayItem); });
        }
        After(260, PrintRegion);
    });
    if (plan.own) {
        PutInWindow(frame);
        container.Background(wuxm::SolidColorBrush(Rgb(0x808080)));
    }
    return {container};
}

// ---- the island ------------------------------------------------------------------------------------

// What an island at `edge` holds, drawn as it draws it, on its own colour.
wuxc::Border IslandPicture(int edge, bool white) {
    constexpr float kPixels = 2;  // to a DIP, as in the pictures
    auto& set = settings::g.island;
    set.white = white;
    set.showClock = set.showUsage = set.showMemory = set.showCpu = true;
    set.showMedia = false;
    set.clockAt = set.usageAt = set.memoryAt = set.cpuAt = settings::Slot::kCenter;
    island::g_clock = L"15:12";

    static std::list<island::Island> islands;  // until the program ends: the pictures' surfaces are theirs
    auto& g = islands.emplace_back();
    g.edge = edge;
    g.dpi = UINT(96 * kPixels);
    g.taskbar = g_window;
    D2D1_FACTORY_OPTIONS options{};
    winrt::check_hresult(
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options, g.d2d.put_void()));
    winrt::check_hresult(
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (::IUnknown**)g.dwrite.put_void()));
    island::PickFonts(g);
    island::CreateDevice(g);

    wuxc::Border body;
    body.Background(wuxm::SolidColorBrush(island::IslandFill()));
    body.CornerRadius(CornerRadiusHelper::FromUniformRadius(14));
    g.compositor = Hosting::ElementCompositionPreview::GetElementVisual(body).Compositor();
    winrt::check_hresult(g.compositor.as<island::ICompositorInterop>()->CreateGraphicsDevice(
        g.device.get(), winrt::put_abi(g.graphics)));

    float height = std::round((float)set.height * kPixels);
    auto content = island::Measure(g, height, 0, settings::Slot::kCenter);
    island::Shape shape{.width = std::ceil(content.width + 2 * height * (float)settings::theme::kIslandPadding),
                        .height = height};
    bool side = core::IsSideEdge(edge);
    float width = side ? shape.height : shape.width, tall = side ? shape.width : shape.height;
    auto surface = g.graphics.CreateDrawingSurface(
        {width, tall}, winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
        winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
    island::DrawContent(g, content, surface, shape);

    auto brush = g.compositor.CreateSurfaceBrush(surface);
    brush.Stretch(winrt::Windows::UI::Composition::CompositionStretch::Fill);
    auto sprite = g.compositor.CreateSpriteVisual();
    sprite.Brush(brush);
    sprite.Size({width / kPixels, tall / kPixels});
    body.Width(width / kPixels);
    body.Height(tall / kPixels);
    Hosting::ElementCompositionPreview::SetElementChildVisual(body, sprite);
    return body;
}

panel::Shot Islands() {
    wuxc::Grid none;
    FakeWindow(none, false);
    usage::g_model = MadeUpUsage(true);
    auto page = Stack(L"", false);
    page.Spacing(20);
    auto rows = Stack(L"", true);
    rows.Spacing(20);
    for (bool white : {false, true}) {
        rows.Children().Append(IslandPicture(ABE_TOP, white));
    }
    page.Children().Append(rows);
    for (bool white : {false, true}) {
        page.Children().Append(IslandPicture(ABE_LEFT, white));
    }
    return {page};
}

panel::Scene Scene(PCWSTR name, Plan plan, std::function<void()> set = nullptr) {
    return {name, [plan, set] {
                settings::Load();
                if (set) {
                    set();
                }
                return Taskbar(plan);
            }};
}

}  // namespace mock
}  // namespace

void panel::Restyle() {
    settings::Load();
    look::Update();
    auto chosen = look::g_shape.load();
    using enum bloom::UsageShape;
    for (auto [key, want] : {std::pair{L"bar", kLine},
                             {L"ring", kEdge},
                             {L"line", kLine},
                             {L"edge", kEdge},
                             {L"number", kNumber},
                             {L"ruler", kRuler},
                             {L"style", kNumber},
                             {L"unknown", kNumber}}) {
        look::g_shape = kNumber;
        panel::Set(L"usage.shape", key);
        settings::Load();
        if (usage::ShapeNow() != want) throw winrt::hresult_error(E_FAIL, L"usage shape");
    }
    look::g_shape = chosen;
    panel::Set(L"usage.shape", L"style");
    settings::Load();
}

std::vector<panel::Scene> panel::Scenes() {
    using mock::Scene;
    using mock::TrayKind;
    auto usageAt = [](auto... set) { return [=] { (set(), ...); }; };
    auto mono = [] { settings::g.usage.logoColor = settings::LogoColor::kMono; };
    auto date = [] { settings::g.tray.clock = settings::Clock::kTimeDate; };
    auto island = [](PCWSTR name, std::function<void()> set = nullptr) {
        return panel::Scene{name, [set] {
                                settings::Load();
                                if (set) {
                                    set();
                                }
                                return mock::Islands();
                            }};
    };
    using enum settings::UsageShape;
    auto shape = [](settings::UsageShape s) { return [s] { settings::g.usage.shape = s; }; };
    return {
        Scene(L"bar-grid", {}),
        Scene(L"bar-stack", {.tray = TrayKind::kStack}),
        Scene(L"states", {.apps = mock::kStates, .usage = false}),
        Scene(L"labels", {.apps = mock::kLabels, .usage = false}),
        // A pill as long as the taskbar.
        Scene(L"full", {.apps = mock::Many(), .length = 1130}),
        // The same pictures as those they are named after, come to by changes while it stands.
        Scene(L"full-later", {.apps = mock::Many(), .length = 1130, .lengthBefore = 1900}),
        Scene(L"bar-later", {.lengthBefore = 700}),
        Scene(L"bar-restyled", {.restyled = true}),
        Scene(L"stack-restyled", {.tray = TrayKind::kStack, .restyled = true}),
        Scene(L"bar-rethemed", {.rethemed = true}),
        Scene(L"plain-grid", {.plain = true}),
        Scene(L"bar-restored", {.restored = true}),
        Scene(L"plain-stack", {.tray = TrayKind::kStack, .plain = true}),
        Scene(L"stack-restored", {.tray = TrayKind::kStack, .restored = true}),
        Scene(L"plain-side", {.upright = true, .length = 900, .plain = true}),
        Scene(L"side-restored", {.upright = true, .length = 900, .restored = true}),
        // The tray as an item of the frame's own list, and a taskbar without a tray.
        Scene(L"in-list", {.tray = TrayKind::kInList, .usage = false}),
        Scene(L"in-list-usage", {.tray = TrayKind::kInList}),
        Scene(L"in-list-grid", {.tray = TrayKind::kGridInList}),
        Scene(L"in-list-own", {.tray = TrayKind::kInList, .own = true}),
        Scene(L"in-list-full", {.apps = mock::Many(), .tray = TrayKind::kInList, .length = 1130}),
        Scene(L"in-list-later", {.tray = TrayKind::kInList, .lengthBefore = 700}),
        Scene(L"in-list-late", {.tray = TrayKind::kInList, .late = true}),
        Scene(L"in-list-restyled", {.tray = TrayKind::kInList, .restyled = true}),
        Scene(L"plain-in-list", {.tray = TrayKind::kInList, .plain = true}),
        Scene(L"in-list-restored", {.tray = TrayKind::kInList, .restored = true}),
        Scene(L"second", {.tray = TrayKind::kNone, .usage = false}),
        Scene(L"side-grid", {.upright = true, .length = 900}),
        Scene(L"side-stack", {.tray = TrayKind::kStack, .upright = true, .length = 900}),
        Scene(L"side-full", {.upright = true, .length = 770}),
        Scene(L"no-usage", {.usage = false}),
        Scene(L"mono-date", {}, usageAt(mono, date)),
        Scene(L"letters", {.logos = false}),
        Scene(L"no-week", {.noWeek = true}),
        island(L"island"),
        // The four explicit choices, independent of the theme.
        Scene(L"bar-as-ruler", {}, shape(kRuler)),
        Scene(L"bar-as-line", {}, shape(kLine)),
        Scene(L"bar-as-edge", {}, shape(kEdge)),
        Scene(L"bar-as-number", {}, shape(kNumber)),
        Scene(L"side-as-ruler", {.upright = true, .length = 900}, shape(kRuler)),
        Scene(L"side-as-line", {.upright = true, .length = 900}, shape(kLine)),
        Scene(L"side-as-edge", {.upright = true, .length = 900}, shape(kEdge)),
        Scene(L"side-as-number", {.upright = true, .length = 900}, shape(kNumber)),
        island(L"island-as-edge", shape(kEdge)),
        Scene(L"song", {.song = {{}}}),
        Scene(L"song-keys", {.song = {{}}, .keys = true}),
        Scene(L"song-rest",
              {.song = {{.playing = false, .cover = false, .title = L"The Long Way Back From the Harbor"}}}),
        Scene(L"song-call", {.length = 1180, .song = {{}}, .call = false}),
        Scene(L"song-call-off", {.length = 1180, .song = {{}}, .call = true}),
        Scene(L"side-song", {.upright = true, .length = 1000, .song = {{}}, .call = false}),
    };
}
