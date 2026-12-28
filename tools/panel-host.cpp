// SPDX-License-Identifier: GPL-3.0-only
//
// Draws the XAML pages of an add-on outside explorer and saves them as pictures.
// tools/build-panel-host.sh compiles this file, and beside it one unit made of the mod's source
// and the add-on's scenes file (panel-host.h). The mod is not started: a scene fills in made-up
// state and calls the mod's page builder, and this host lays the result over a painted backdrop
// in a XAML island and saves what Windows draws, at twice the size.
//
// Nothing shows on the PC it runs on. The island's window is on a desktop of its own, so it, and
// any popup XAML opens, cannot appear on a monitor, take the focus or reach a window there; it
// lies off every monitor besides. The mod's data folders are ones beside this program, and what
// would touch the PC (kRefused) ends the run.
//
// Usage: panel-host.exe <pictures folder> [options]
//   --style default,glass        Bloom's themes (default: both)
//   --theme dark,light           the themes (default: both)
//   --glass on,opaque,off        on: the glass over the backdrop; opaque: the colour its brush
//                                falls back to where Windows draws no glass; off: the mod's glass
//                                setting off (default: on,off)
//   --scene a,b                  only these scenes
//   --accent rose|...|RRGGBB     Bloom's accent, a preset or a colour (default: gray)
//   --see 15..100                Bloom's transparency for its glass (default: 30)
//   --gauge line|ruler           Bloom's shape for a level (default: line)
//   --backdrop busy|hard|white|black|RRGGBB
//                                hard: white behind the dark theme and black behind the light one,
//                                where words are hardest to read (default: busy)
//   --lang ko|en|ja|zh           the language Windows is shown in (default: ko)
//   --en                         the same as --lang en
//   --log                        what the mod logs
// Pictures: <scene>-<style>-<theme>[-opaque|-noglass].png. Exit code: the scenes that failed.

#include <windows.h>
#include <shlobj.h>
#include <unknwn.h>
#include <wincodec.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <vector>

#undef GetCurrentTime
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>

#define Wh_Log(...) ((void)0)
#include "panel-host.h"
#include "pill_runtime_api.h"

namespace wux = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;
namespace wuxm = winrt::Windows::UI::Xaml::Media;

namespace panel {
// The defaults of the mod's settings block, in the unit with the mod.
const PillAddonDefault* Defaults(size_t& count);
}  // namespace panel

namespace {

constexpr double kScale = 2;    // a picture's pixels to a DIP
constexpr double kMargin = 48;  // DIPs of backdrop round the element

// ============================================================================
// What the mod's calls to Windows get instead
// ============================================================================

bool HasOption(PCWSTR option) {
    const wchar_t* at = wcsstr(GetCommandLineW(), option);
    size_t n = wcslen(option);
    return at && at[-1] == L' ' && (!at[n] || at[n] == L' ');
}

// The mod's data folders, in place of the user's: <this program's folder>\data\...
std::wstring DataFolder(PCWSTR name) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring folder(path, wcsrchr(path, L'\\') - path);
    return folder + L"\\data\\" + name;
}

HRESULT WINAPI KnownFolder(REFKNOWNFOLDERID id, DWORD flags, HANDLE token, PWSTR* path) {
    if (id == FOLDERID_System || id == FOLDERID_Windows || id == FOLDERID_Fonts)
        return SHGetKnownFolderPath(id, flags, token, path);
    std::wstring folder = DataFolder(id == FOLDERID_LocalAppData     ? L"Local"
                                     : id == FOLDERID_RoamingAppData ? L"Roaming"
                                                                     : L"Other");
    size_t bytes = (folder.size() + 1) * sizeof(wchar_t);
    *path = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
    if (!*path) return E_OUTOFMEMORY;
    memcpy(*path, folder.c_str(), bytes);
    return S_OK;
}

LANGID WINAPI Language() {
    // a mod may ask while it loads, before the options are read
    if (HasOption(L"--en") || HasOption(L"--lang en")) return MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    if (HasOption(L"--lang ja")) return MAKELANGID(LANG_JAPANESE, SUBLANG_JAPANESE_JAPAN);
    if (HasOption(L"--lang zh")) return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
    return MAKELANGID(LANG_KOREAN, SUBLANG_KOREAN);
}

// The clock stands still, so a page that names a time of day comes out the same on each run.
void WINAPI LocalTime(SYSTEMTIME* time) {
    *time = {2026, 1, 4, 15, 12, 11, 20, 0};
}
void WINAPI UtcTime(SYSTEMTIME* time) {
    SYSTEMTIME local;
    LocalTime(&local);
    TzSpecificLocalTimeToSystemTime(nullptr, &local, time);
}
void WINAPI FileTime(FILETIME* time) {
    SYSTEMTIME utc;
    UtcTime(&utc);
    SystemTimeToFileTime(&utc, time);
}

template <size_t N>
struct Name {
    char text[N];
    consteval Name(const char (&from)[N]) { std::copy_n(from, N, text); }
};

template <Name kName>
[[noreturn]] void Refused() {
    printf("REFUSED: a scene reached %s. Fill in the state the page needs instead of starting the mod.\n", kName.text);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 4);
    __builtin_unreachable();
}

struct Import {
    const char* name;
    void* instead;
};
#define REFUSE(function) {#function, reinterpret_cast<void*>(&Refused<#function>)}
const Import kInstead[] = {
    {"SHGetKnownFolderPath", reinterpret_cast<void*>(&KnownFolder)},
    {"GetUserDefaultUILanguage", reinterpret_cast<void*>(&Language)},
    {"GetLocalTime", reinterpret_cast<void*>(&LocalTime)},
    {"GetSystemTime", reinterpret_cast<void*>(&UtcTime)},
    {"GetSystemTimeAsFileTime", reinterpret_cast<void*>(&FileTime)},
    {"GetSystemTimePreciseAsFileTime", reinterpret_cast<void*>(&FileTime)},
};
// Work of its own, hooks, input, other programs, power and the network.
const Import kRefused[] = {
    REFUSE(CreateThread),
    REFUSE(_beginthreadex),
    REFUSE(TrySubmitThreadpoolCallback),
    REFUSE(CreateThreadpoolWork),
    REFUSE(SetWindowsHookExW),
    REFUSE(SetWinEventHook),
    REFUSE(RegisterHotKey),
    REFUSE(SendInput),
    REFUSE(SetForegroundWindow),
    REFUSE(CreateProcessW),
    REFUSE(ShellExecuteW),
    REFUSE(ShellExecuteExW),
    REFUSE(Shell_NotifyIconW),
    REFUSE(OpenProcess),
    REFUSE(EnumProcesses),
    REFUSE(K32EnumProcesses),
    REFUSE(CreateToolhelp32Snapshot),
    REFUSE(NtQuerySystemInformation),
    REFUSE(SetThreadExecutionState),
    REFUSE(PowerCreateRequest),
};
const Import kRefusedLibraries[] = {
    REFUSE(dxva2.dll),   REFUSE(powrprof.dll), REFUSE(taskschd.dll),
    REFUSE(winhttp.dll), REFUSE(wininet.dll),  REFUSE(ws2_32.dll),
};
#undef REFUSE

const Import* Find(const Import* first, const Import* last, const char* name) {
    auto at = std::find_if(first, last, [&](const Import& i) { return !_stricmp(i.name, name); });
    return at == last ? nullptr : at;
}

// Points the entries above in this program's import table elsewhere. The mod is linked into this
// program, so that reaches its calls; Windows' own libraries have tables of their own.
void PatchImports() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* import = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
        base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; import->Name; import++) {
        auto* library = Find(std::begin(kRefusedLibraries), std::end(kRefusedLibraries),
                             reinterpret_cast<const char*>(base + import->Name));
        auto* name = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->OriginalFirstThunk);
        auto* slot = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->FirstThunk);
        for (; name->u1.AddressOfData; name++, slot++) {
            const Import* found = library;
            if (!found && !IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) {
                auto* text = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name;
                found = Find(std::begin(kInstead), std::end(kInstead), reinterpret_cast<const char*>(text));
                if (!found) found = Find(std::begin(kRefused), std::end(kRefused), reinterpret_cast<const char*>(text));
            }
            DWORD old;
            if (!found || !VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) continue;
            slot->u1.Function = reinterpret_cast<ULONG_PTR>(found->instead);
            VirtualProtect(slot, sizeof(*slot), old, &old);
        }
    }
}

// Before the mod's own globals are made, some of which ask Windows for the language.
struct Guard {
    Guard() {
        for (PCWSTR name : {L"LOCALAPPDATA", L"APPDATA", L"USERPROFILE"})
            SetEnvironmentVariableW(name, DataFolder(!wcscmp(name, L"LOCALAPPDATA") ? L"Local"
                                                     : !wcscmp(name, L"APPDATA")    ? L"Roaming"
                                                                                    : L"Other")
                                              .c_str());
        PatchImports();
    }
};
__attribute__((init_priority(101))) Guard g_guard;

// ============================================================================
// Options
// ============================================================================

struct Options {
    std::wstring folder, accent = L"gray", backdrop = L"busy", see = L"30", gauge = L"line";
    std::vector<std::wstring> styles{L"default", L"glass"}, themes{L"dark", L"light"}, glass{L"on", L"off"}, scenes;
};
Options g_options;

std::vector<std::wstring> Split(const std::wstring& list) {
    std::vector<std::wstring> out;
    for (size_t from = 0; from <= list.size();) {
        size_t to = std::min(list.find(L',', from), list.size());
        if (to > from) out.push_back(list.substr(from, to - from));
        from = to + 1;
    }
    return out;
}

std::optional<uint32_t> Rgb(const std::wstring& text) {
    if (text.size() != 6 || text.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos)
        return std::nullopt;
    return 0xFF000000u | uint32_t(wcstoul(text.c_str(), nullptr, 16));
}

bool OneOf(const std::vector<std::wstring>& given, std::initializer_list<PCWSTR> known) {
    return !given.empty() && std::ranges::all_of(given, [&](auto& g) {
        return std::ranges::any_of(known, [&](PCWSTR k) { return g == k; });
    });
}

bool ReadOptions(int argc, wchar_t** argv) {
    auto& o = g_options;
    for (int i = 1; i < argc; i++) {
        std::wstring arg = argv[i];
        if (arg == L"--en" || arg == L"--log") continue;
        if (arg.rfind(L"--", 0) != 0) {
            if (!o.folder.empty()) return false;
            o.folder = arg;
            continue;
        }
        if (++i == argc) return false;
        std::wstring value = argv[i];
        if (arg == L"--style")
            o.styles = Split(value);
        else if (arg == L"--theme")
            o.themes = Split(value);
        else if (arg == L"--glass")
            o.glass = Split(value);
        else if (arg == L"--scene")
            o.scenes = Split(value);
        else if (arg == L"--accent")
            o.accent = value;
        else if (arg == L"--see")
            o.see = value;
        else if (arg == L"--gauge")
            o.gauge = value;
        else if (arg == L"--backdrop")
            o.backdrop = value;
        else if (arg == L"--lang" && OneOf({value}, {L"ko", L"en", L"ja", L"zh"}))
            continue;  // Language()
        else
            return false;
    }
    return !o.folder.empty() && OneOf(o.styles, {L"default", L"glass"}) && OneOf(o.themes, {L"dark", L"light"}) &&
           OneOf(o.glass, {L"on", L"opaque", L"off"}) && OneOf({o.gauge}, {L"line", L"ruler"}) &&
           (OneOf({o.backdrop}, {L"busy", L"hard", L"white", L"black"}) || Rgb(o.backdrop)) &&
           (o.see.size() == 2 || o.see == L"100") && o.see.find_first_not_of(L"0123456789") == std::wstring::npos &&
           (OneOf({o.accent}, {L"rose", L"lavender", L"sky", L"mint", L"tangerine", L"lemon", L"gray"}) ||
            Rgb(o.accent));
}

// Bloom's settings.json, where an add-on reads the accent, the transparency and the gauges' shape, in the mod's own
// data folder.
bool WriteBloomSettings() {
    std::wstring folder = DataFolder(L"Roaming") + L"\\Bloom";
    SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, DataFolder(L"Local").c_str(), nullptr);
    std::wstring text = Rgb(g_options.accent)
                            ? L"{\"accent\":\"custom\",\"accentCustom\":\"#" + g_options.accent + L"\""
                            : L"{\"accent\":\"" + g_options.accent + L"\"";
    text += L",\"glassTransparency\":" + g_options.see + L",\"gaugeShape\":\"" + g_options.gauge + L"\"}";
    FILE* file = _wfopen((folder + L"\\settings.json").c_str(), L"wb");
    if (!file) return false;
    for (wchar_t c : text) fputc(char(c), file);
    return fclose(file) == 0;
}

// ============================================================================
// Pictures
// ============================================================================

struct Picture {
    int width = 0, height = 0;
    std::vector<uint32_t> pixels;  // 0xAARRGGBB, opaque
};

uint32_t Mix(uint32_t under, uint32_t over, double share) {
    uint32_t out = 0xFF000000;
    for (int shift : {0, 8, 16}) {
        double a = under >> shift & 0xFF, b = over >> shift & 0xFF;
        out |= uint32_t(std::lround(a + (b - a) * share)) << shift;
    }
    return out;
}

// What the panel stands over: a colour, or a wallpaper of flat discs with rows of dashes, whose
// blur shows how much of what is behind comes through the glass.
void PaintBackdrop(Picture& p, bool dark) {
    const std::wstring& kind = g_options.backdrop;
    if (kind != L"busy") {
        uint32_t colour = kind == L"white"   ? 0xFFFFFFFF
                          : kind == L"black" ? 0xFF000000
                          : kind == L"hard"  ? dark ? 0xFFFFFFFF : 0xFF000000
                                             : *Rgb(kind);
        std::fill(p.pixels.begin(), p.pixels.end(), colour);
        return;
    }
    struct Disc {
        double x, y, r;  // shares of the width, of the height, and of the width
        uint32_t dark, light;
    };
    constexpr Disc kDiscs[] = {{0.1, 0.0, 0.42, 0xFF485EDE, 0xFF82A2FF},
                               {0.55, 0.3, 0.34, 0xFF96489F, 0xFFE296DE},
                               {0.95, 0.85, 0.5, 0xFFD87452, 0xFFFFAA78}};
    for (int y = 0; y < p.height; y++) {
        for (int x = 0; x < p.width; x++) {
            double v = (y + 0.5) / p.height;
            uint32_t c = dark ? Mix(0xFF1E2030, 0xFF50304E, v) : Mix(0xFFE4E6EE, 0xFFF2D8CE, v);
            for (auto& d : kDiscs) {
                double away = std::hypot(x - d.x * p.width, y - d.y * p.height) - d.r * p.width;
                c = Mix(c, dark ? d.dark : d.light, std::clamp(0.5 - away, 0.0, 1.0));
            }
            double row = std::fmod(y / kScale, 54), dash = std::fmod(x / kScale + 31 * std::floor(y / kScale / 54), 70);
            if (row >= 20 && row < 26 && dash < 48) c = dark ? 0xFFF0F0F2 : 0xFF1C1C20;
            p.pixels[size_t(y) * p.width + x] = c;
        }
    }
}

// The window's shadows over the picture, as the shadows' window lies over the flyout's.
void LayShade(Picture& p, const panel::Shot& shot, LONG width, LONG height) {
    LONG margin = std::lround(kMargin * kScale);
    RECT room = bloom::ShadeRoom(shot.form, shot.shade, kScale);
    if (!room.left && !room.top && !room.right && !room.bottom) return;
    room = {std::min(room.left, margin), std::min(room.top, margin), std::min(room.right, margin),
            std::min(room.bottom, margin)};
    LONG across = width + room.left + room.right, down = height + room.top + room.bottom;
    std::vector<uint32_t> shade(size_t(across) * down);
    bloom::DrawShade(shade.data(), width, height, room, kScale, shot.form, shot.shade);
    for (LONG y = 0; y < down; y++) {
        for (LONG x = 0; x < across; x++) {
            uint32_t s = shade[size_t(y) * across + x], clear = 255 - (s >> 24);
            uint32_t& to = p.pixels[size_t(y + margin - room.top) * p.width + x + margin - room.left];
            uint32_t out = 0xFF000000;
            for (int shift : {0, 8, 16})
                out |= std::min(255u, (s >> shift & 0xFF) + ((to >> shift & 0xFF) * clear + 127) / 255) << shift;
            to = out;
        }
    }
}

void SavePng(const Picture& p, const std::wstring& path) {
    winrt::com_ptr<IWICImagingFactory> factory;
    winrt::check_hresult(
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put())));
    winrt::com_ptr<IWICStream> stream;
    winrt::check_hresult(factory->CreateStream(stream.put()));
    winrt::check_hresult(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    winrt::com_ptr<IWICBitmapEncoder> encoder;
    winrt::check_hresult(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put()));
    winrt::check_hresult(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    winrt::com_ptr<IWICBitmapFrameEncode> frame;
    winrt::check_hresult(encoder->CreateNewFrame(frame.put(), nullptr));
    winrt::check_hresult(frame->Initialize(nullptr));
    winrt::check_hresult(frame->SetSize(p.width, p.height));
    GUID format = GUID_WICPixelFormat32bppBGRA;
    winrt::check_hresult(frame->SetPixelFormat(&format));
    winrt::check_hresult(frame->WritePixels(p.height, p.width * 4, p.width * p.height * 4,
                                            reinterpret_cast<BYTE*>(const_cast<uint32_t*>(p.pixels.data()))));
    winrt::check_hresult(frame->Commit());
    winrt::check_hresult(encoder->Commit());
}

// ============================================================================
// The island
// ============================================================================

void Pump(DWORD ms) {
    ULONGLONG end = GetTickCount64() + ms;
    do {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    } while (GetTickCount64() < end);
}

winrt::Windows::UI::Color ColorOf(uint32_t c) {
    return {BYTE(c >> 24), BYTE(c >> 16), BYTE(c >> 8), BYTE(c)};
}

// The desktop acrylic shows is not there to photograph. The same brush over what lies behind it
// in its own window is, and the backdrop is painted there.
void ShowThroughGlass(const wux::DependencyObject& e) {
    auto turn = [](const wuxm::Brush& brush) {
        if (auto acrylic = brush.try_as<wuxm::AcrylicBrush>())
            acrylic.BackgroundSource(wuxm::AcrylicBackgroundSource::Backdrop);
    };
    if (auto border = e.try_as<wuxc::Border>()) turn(border.Background());
    if (auto panel = e.try_as<wuxc::Panel>()) turn(panel.Background());
    if (auto control = e.try_as<wuxc::Control>()) turn(control.Background());
    if (auto shape = e.try_as<wux::Shapes::Shape>()) turn(shape.Fill());
    for (int i = 0, n = wuxm::VisualTreeHelper::GetChildrenCount(e); i < n; i++)
        ShowThroughGlass(wuxm::VisualTreeHelper::GetChild(e, i));
}

struct Stage {
    wux::Hosting::WindowsXamlManager manager{nullptr};
    wux::Hosting::DesktopWindowXamlSource source{nullptr};
    HWND window = nullptr, island = nullptr;
    wuxc::Grid root{nullptr};
    wuxc::Image backdrop{nullptr};
    wuxc::Canvas page{nullptr};
    uint32_t mark = 0;

    void Open() {
        manager = wux::Hosting::WindowsXamlManager::InitializeForCurrentThread();
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"BloomPanelHost";
        RegisterClassW(&wc);
        int beyond = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 4000;
        window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, beyond, 0, 100,
                                 100, nullptr, nullptr, wc.hInstance, nullptr);
        winrt::check_bool(window != nullptr);
        source = wux::Hosting::DesktopWindowXamlSource();
        auto native = source.as<IDesktopWindowXamlSourceNative>();
        winrt::check_hresult(native->AttachToWindow(window));
        winrt::check_hresult(native->get_WindowHandle(&island));
        root = wuxc::Grid();
        backdrop = wuxc::Image();
        backdrop.Stretch(wuxm::Stretch::None);
        backdrop.HorizontalAlignment(wux::HorizontalAlignment::Left);
        backdrop.VerticalAlignment(wux::VerticalAlignment::Top);
        page = wuxc::Canvas();
        wuxm::ScaleTransform scale;
        scale.ScaleX(kScale);
        scale.ScaleY(kScale);
        page.RenderTransform(scale);
        page.HorizontalAlignment(wux::HorizontalAlignment::Left);
        page.VerticalAlignment(wux::VerticalAlignment::Top);
        root.Children().Append(backdrop);
        root.Children().Append(page);
        source.Content(root);
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }

    // What the window shows now, or nothing while it does not show this picture's mark yet.
    std::optional<Picture> Print(int width, int height) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -(height + 1);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        std::optional<Picture> out;
        if (bitmap) {
            HGDIOBJ old = SelectObject(dc, bitmap);
            BOOL printed = PrintWindow(window, dc, PW_RENDERFULLCONTENT);
            GdiFlush();
            auto* from = static_cast<const uint32_t*>(bits);
            if (printed && (from[size_t(width) * height] | 0xFF000000) == mark) {
                out = Picture{width, height, {from, from + size_t(width) * height}};
                for (uint32_t& c : out->pixels) c |= 0xFF000000;
            }
            SelectObject(dc, old);
            DeleteObject(bitmap);
        }
        DeleteDC(dc);
        return out;
    }

    // The shot's element over the backdrop, once it has come to rest.
    // A Path without a line is as large as its shape here, but in explorer its StrokeThickness counts too.
    // One drawn again to the size it is given then grows without end there, and XAML ends explorer for it.
    // On a Canvas it has no part in any size.
    static void ExpectPathsFit(wux::DependencyObject const& e) {
        for (int i = 0, n = wuxm::VisualTreeHelper::GetChildrenCount(e); i < n; i++) {
            auto child = wuxm::VisualTreeHelper::GetChild(e, i);
            auto path = child.try_as<wux::Shapes::Path>();
            if (path && !path.Stroke() && path.StrokeThickness() > 0 && !e.try_as<wuxc::Canvas>())
                throw winrt::hresult_error(E_FAIL,
                                           L"a Path without a Stroke has a StrokeThickness: explorer counts it");
            ExpectPathsFit(child);
        }
    }

    Picture Take(const panel::Shot& shot, bool dark, bool glass, bool& moving) {
        root.RequestedTheme(dark ? wux::ElementTheme::Dark : wux::ElementTheme::Light);
        wuxc::Canvas::SetLeft(shot.element, kMargin);
        wuxc::Canvas::SetTop(shot.element, kMargin);
        page.Children().Append(shot.element);
        auto size = [&] {
            root.UpdateLayout();
            return SIZE{std::lround(shot.element.ActualWidth() * kScale),
                        std::lround(shot.element.ActualHeight() * kScale)};
        };
        for (int i = 0; i < 100 && !shot.element.IsLoaded(); i++) Pump(10);
        Pump(20);  // what the page's own Loaded handlers set
        ExpectPathsFit(shot.element);
        // A page can still change its size as it settles; then the picture is taken again.
        for (int again = 0;; again++) {
            SIZE now = size();
            if (now.cx <= 0 || now.cy <= 0) throw winrt::hresult_error(E_FAIL, L"the element has no size");
            if (glass) ShowThroughGlass(shot.element);
            auto picture = Rest(Ground(now, dark), moving);
            SIZE after = size();
            if (again < 3 && (after.cx != now.cx || after.cy != now.cy)) continue;
            LayShade(picture, shot, now.cx, now.cy);
            return picture;
        }
    }

    // Lays the backdrop for an element of `size` and fits the window to it.
    SIZE Ground(SIZE size, bool dark) {
        LONG margins = std::lround(2 * kMargin * kScale);
        Picture ground{int(size.cx + margins), int(size.cy + margins), {}};
        ground.pixels.resize(size_t(ground.width) * ground.height);
        PaintBackdrop(ground, dark);
        wuxm::Imaging::WriteableBitmap image(ground.width, ground.height);
        memcpy(image.PixelBuffer().data(), ground.pixels.data(), ground.pixels.size() * 4);
        image.Invalidate();
        backdrop.Source(image);
        // The root shows in one more row under the backdrop, in a colour no picture before had.
        mark = 0xFF000000 | (mark + 0x010305) % 0xFFFFFF;
        root.Background(wuxm::SolidColorBrush(ColorOf(mark)));
        SetWindowPos(window, nullptr, 0, 0, ground.width, ground.height + 1,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(island, nullptr, 0, 0, ground.width, ground.height + 1,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return {ground.width, ground.height};
    }

    // Glass fades in from its flat colour and pictures load late, so the picture is what two
    // prints a while apart agree on. One that never comes to rest is taken as it is (`moving`).
    Picture Rest(SIZE size, bool& moving) {
        constexpr DWORD kApart = 120, kLongest = 4000;
        ULONGLONG since = GetTickCount64();
        std::optional<Picture> last;
        for (moving = true; moving && GetTickCount64() - since < kLongest;) {
            Pump(kApart);
            auto now = Print(size.cx, size.cy);
            moving = !(now && last && now->pixels == last->pixels);
            last = std::move(now);
        }
        if (!last) throw winrt::hresult_error(E_FAIL, L"the window did not come to show the page");
        return std::move(*last);
    }

    void Clear() { page.Children().Clear(); }
};

LONG WINAPI Crashed(EXCEPTION_POINTERS* info) {
    HMODULE module = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    auto at = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(at), &module))
        GetModuleFileNameW(module, path, MAX_PATH);
    printf("CRASH %08lX at %ls+0x%llX\n", info->ExceptionRecord->ExceptionCode, path,
           static_cast<unsigned long long>(at - reinterpret_cast<uintptr_t>(module)));
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

int Run() {
    Stage stage;
    stage.Open();
    if (!winrt::Windows::UI::ViewManagement::UISettings().AdvancedEffectsEnabled())
        printf("note: transparency effects are off in Windows, so glass shows its flat colour\n");
    auto scenes = panel::Scenes();
    if (!g_options.scenes.empty()) {
        for (auto& name : g_options.scenes)
            if (std::ranges::none_of(scenes, [&](auto& s) { return s.name == name; }))
                printf("no scene %ls\n", name.c_str());
        std::erase_if(scenes,
                      [](auto& s) { return std::ranges::find(g_options.scenes, s.name) == g_options.scenes.end(); });
    }
    int made = 0, failed = 0;
    for (auto& style : g_options.styles) {
        for (auto& theme : g_options.themes) {
            for (auto& glass : g_options.glass) {
                bool dark = theme == L"dark";
                panel::Set(L"pill.uiStyle", style == L"glass" ? L"dew" : L"default");
                panel::Set(L"pill.theme", theme);
                panel::Set(L"pill.glass", glass == L"off" ? L"0" : L"1");
                panel::Restyle();
                for (auto& scene : scenes) {
                    std::wstring name = scene.name + L"-" + style + L"-" + theme +
                                        (glass == L"off"      ? L"-noglass"
                                         : glass == L"opaque" ? L"-opaque"
                                                              : L"") +
                                        L".png";
                    try {
                        bool moving = false;
                        stage.Clear();
                        auto shot = scene.build();
                        auto picture = stage.Take(shot, dark, glass == L"on", moving);
                        SavePng(picture, g_options.folder + L"\\" + name);
                        printf("%ls  %dx%d%s\n", name.c_str(), picture.width, picture.height,
                               moving ? "  still moving" : "");
                        made++;
                    } catch (...) {
                        printf("FAILED %ls: %ls\n", name.c_str(), winrt::to_message().c_str());
                        failed++;
                    }
                    fflush(stdout);
                }
            }
        }
    }
    printf("%d pictures, %d failed\n", made, failed);
    if (!made && !failed) failed = 1;
    return failed;
}

std::map<std::wstring, std::wstring>& Values() {
    static std::map<std::wstring, std::wstring> values;
    return values;
}

const PillAddonDefault* DefaultOf(const std::wstring& name) {
    size_t count;
    auto* first = panel::Defaults(count);
    auto* found = std::find_if(first, first + count, [&](auto& d) { return name == d.name; });
    return found == first + count ? nullptr : found;
}

std::wstring NameOf(PCWSTR format, va_list args) {
    wchar_t name[256];
    _vsnwprintf_s(name, _TRUNCATE, format, args);
    return name;
}

}  // namespace

void panel::Set(const std::wstring& name, const std::wstring& value) {
    Values()[name] = value;
}

// ============================================================================
// The mod's runtime (pill_runtime_api.h): settings and the log work, the rest fails
// ============================================================================

BOOL PillRt_IsLogEnabled() {
    return HasOption(L"--log");
}
void PillRt_Log(PCWSTR format, va_list args) {
    wchar_t line[1024];
    _vsnwprintf_s(line, _TRUNCATE, format, args);
    printf("  %ls\n", line);
}
int PillRt_GetIntSetting(PCWSTR format, va_list args) {
    auto name = NameOf(format, args);
    if (auto it = Values().find(name); it != Values().end()) return _wtoi(it->second.c_str());
    auto* d = DefaultOf(name);
    return d ? d->intValue : 0;
}
PCWSTR PillRt_GetStringSetting(PCWSTR format, va_list args) {
    auto name = NameOf(format, args);
    if (auto it = Values().find(name); it != Values().end()) return _wcsdup(it->second.c_str());
    auto* d = DefaultOf(name);
    return _wcsdup(d && d->stringValue ? d->stringValue : L"");
}
void PillRt_FreeStringSetting(PCWSTR string) {
    free(const_cast<PWSTR>(string));
}
size_t PillRt_GetModStoragePath(PWSTR buffer, size_t chars) {
    auto path = DataFolder(L"Mod");
    if (path.size() >= chars) return 0;
    wcscpy(buffer, path.c_str());
    return path.size();
}
BOOL PillRt_SetFunctionHook(void*, void*, void**) {
    return FALSE;
}
BOOL PillRt_RemoveFunctionHook(void*) {
    return FALSE;
}
BOOL PillRt_ApplyHookOperations() {
    return FALSE;
}
BOOL PillRt_HookSymbols(HMODULE, const WH_SYMBOL_HOOK*, size_t, const WH_HOOK_SYMBOLS_OPTIONS*) {
    return FALSE;
}
BOOL PillRt_Disasm(void*, WH_DISASM_RESULT*) {
    return FALSE;
}
int PillRt_GetIntValue(PCWSTR, int defaultValue) {
    return defaultValue;
}
BOOL PillRt_SetIntValue(PCWSTR, int) {
    return FALSE;
}
size_t PillRt_GetStringValue(PCWSTR, PWSTR buffer, size_t chars) {
    if (chars) *buffer = 0;
    return 0;
}
BOOL PillRt_SetStringValue(PCWSTR, PCWSTR) {
    return FALSE;
}
size_t PillRt_GetBinaryValue(PCWSTR, void*, size_t) {
    return 0;
}
BOOL PillRt_SetBinaryValue(PCWSTR, const void*, size_t) {
    return FALSE;
}
BOOL PillRt_DeleteValue(PCWSTR) {
    return FALSE;
}
HANDLE PillRt_FindFirstSymbol(HMODULE, const WH_FIND_SYMBOL_OPTIONS*, WH_FIND_SYMBOL*) {
    return nullptr;
}
BOOL PillRt_FindNextSymbol(HANDLE, WH_FIND_SYMBOL*) {
    return FALSE;
}
void PillRt_FindCloseSymbol(HANDLE) {}
const WH_URL_CONTENT* PillRt_GetUrlContent(PCWSTR, const WH_GET_URL_CONTENT_OPTIONS*) {
    return nullptr;
}
void PillRt_FreeUrlContent(const WH_URL_CONTENT*) {}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (!ReadOptions(argc, argv)) {
        fprintf(stderr,
                "usage: panel-host <pictures folder> [--style default,glass] [--theme dark,light]\n"
                "    [--glass on,opaque,off] [--scene a,b] [--accent preset|RRGGBB] [--gauge line|ruler]\n"
                "    [--backdrop busy|hard|white|black|RRGGBB] [--en] [--log]\n");
        return 2;
    }
    wchar_t folder[MAX_PATH];
    GetFullPathNameW(g_options.folder.c_str(), MAX_PATH, folder, nullptr);
    g_options.folder = folder;
    SHCreateDirectoryExW(nullptr, folder, nullptr);
    if (!WriteBloomSettings()) {
        fprintf(stderr, "cannot write the mod's data folder\n");
        return 2;
    }
    SetUnhandledExceptionFilter(Crashed);
    // Before this thread has a window: everything it opens is on that desktop.
    HDESK desktop = CreateDesktopW(L"BloomPanelHost", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        fprintf(stderr, "no desktop of its own: error %lu\n", GetLastError());
        return 2;
    }
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);  // one layout, whatever the monitors' scale
    int code = 1;
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        code = Run();
    } catch (...) {
        printf("FAILED: %ls\n", winrt::to_message().c_str());
    }
    fflush(stdout);
    // The mod's globals still hold XAML objects; they go with the process, not one by one after XAML.
    TerminateProcess(GetCurrentProcess(), code);
}
