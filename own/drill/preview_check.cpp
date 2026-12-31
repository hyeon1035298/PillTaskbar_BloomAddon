// SPDX-License-Identifier: GPL-3.0-only
// Link only preview, tooltip, words, sheet, canvas and glass. On an isolated desktop, use the scratch directory as cwd.
// No shell, taskbar host, hooks, foreground changes or real mouse input.
#include <windows.h>
#include <shellscalingapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "bloom_motion.h"
#include "preview.h"
#include "running_folder.h"

namespace {

using namespace own;

HWND activated = nullptr, closed = nullptr, pressed = nullptr;
UINT command = 0;
int presses = 0, failed = 0, checks = 0;

void Check(bool ok, const char* name) {
    ++checks;
    if (!ok) ++failed;
    std::printf("%s %s\n", ok ? "ok" : "FAIL", name);
}

std::wstring Name(HDESK desktop) {
    wchar_t value[128]{};
    DWORD size;
    return GetUserObjectInformationW(desktop, UOI_NAME, value, sizeof(value), &size) ? value : L"";
}

bool Isolated() {
    const auto here = Name(GetThreadDesktop(GetCurrentThreadId()));
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return false;
    const auto there = Name(input);
    CloseDesktop(input);
    return !here.empty() && !there.empty() && _wcsicmp(here.c_str(), L"Default") &&
           _wcsicmp(here.c_str(), there.c_str());
}

RECT Bounds(HWND window) {
    RECT r{};
    GetWindowRect(window, &r);
    return r;
}

void Click(HWND view, POINT p) {
    SendMessageW(view, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    SendMessageW(view, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
}

void Wheel(HWND view, UINT message, int delta, POINT at) {
    SendMessageW(view, message, MAKEWPARAM(0, delta), MAKELPARAM(at.x, at.y));
}

struct Bitmap {
    BITMAPINFOHEADER info{};
    std::vector<DWORD> pixels;

    Bitmap() {
        std::ifstream file("buttons.preview.bmp", std::ios::binary);
        BITMAPFILEHEADER header{};
        file.read(reinterpret_cast<char*>(&header), sizeof(header));
        file.read(reinterpret_cast<char*>(&info), sizeof(info));
        if (!file || header.bfType != 0x4D42 || info.biBitCount != 32 || info.biWidth <= 0 || info.biHeight >= 0)
            return;
        pixels.resize(size_t(info.biWidth) * -info.biHeight);
        file.seekg(header.bfOffBits);
        if (!file.read(reinterpret_cast<char*>(pixels.data()), pixels.size() * sizeof(DWORD))) pixels.clear();
    }

    // Inclusive bounds of the ink, not the nominal text/icon boxes.
    RECT Ink(RECT area) const {
        RECT ink{area.right, area.bottom, -1, -1};
        if (pixels.empty() || area.right > info.biWidth || area.bottom > -info.biHeight) return ink;
        for (LONG y = area.top; y < area.bottom; ++y)
            for (LONG x = area.left; x < area.right; ++x)
                if ((pixels[y * info.biWidth + x] & 255) > 110) {
                    ink.left = std::min(ink.left, x);
                    ink.top = std::min(ink.top, y);
                    ink.right = std::max(ink.right, x);
                    ink.bottom = std::max(ink.bottom, y);
                }
        return ink;
    }
};

struct Display {
    HMONITOR monitor;
    RECT m;
    UINT dpi;
    int Px(int dips) const { return MulDiv(dips, dpi, 96); }
    RECT Anchor(Edge edge) const {
        const LONG x = (m.left + m.right) / 2, y = (m.top + m.bottom) / 2;
        if (edge == Edge::kLeft) return {m.left + 8, y - 20, m.left + 48, y + 20};
        if (edge == Edge::kRight) return {m.right - 48, y - 20, m.right - 8, y + 20};
        if (edge == Edge::kTop) return {x - 20, m.top + 8, x + 20, m.top + 48};
        return {x - 20, m.bottom - 48, x + 20, m.bottom - 8};
    }
};

using List = std::vector<preview::Shown>;

void Paging(const Display& d, Edge edge, const List& windows) {
    const bool side = edge == Edge::kLeft || edge == Edge::kRight;
    Options options;
    options.glass = false;
    const RECT anchor = d.Anchor(edge);
    preview::Open(options, d.monitor, edge, anchor, windows);
    const HWND view = preview::Window();
    const RECT frame = Bounds(view);
    const int w = frame.right - frame.left, h = frame.bottom - frame.top;
    const int stride = side ? 194 : 208;
    const int slots = int(std::lround((double(side ? h : w) * 96 / d.dpi - 60) / stride));
    const int count = int(windows.size());
    std::printf("edge=%d frame=(%ld,%ld) %dx%d slots=%d windows=%d\n", int(edge), frame.left, frame.top, w, h, slots,
                count);
    Check(view && IsWindowVisible(view) && slots > 0 && slots < count && frame.left >= d.m.left &&
              frame.top >= d.m.top && frame.right <= d.m.right && frame.bottom <= d.m.bottom,
          "overflow on the requested monitor");
    if (slots <= 0 || slots >= count) return preview::Dismiss();

    const POINT back = side ? POINT{w / 2, d.Px(17)} : POINT{d.Px(17), h / 2};
    const POINT next = side ? POINT{w / 2, h - d.Px(17)} : POINT{w - d.Px(17), h / 2};
    const POINT screen{frame.left + w / 2, frame.top + h / 2};
    const auto key = [&](int slot) {
        const int at = 34 + stride * slot;
        return side ? POINT{d.Px(108), d.Px(at + 163)} : POINT{d.Px(at + 100), d.Px(171)};
    };
    const auto hits = [&](int slot, int index) {
        const int before = presses;
        Click(view, key(slot));
        return preview::Window() == view && presses == before + 1 && pressed == windows[index].window.handle &&
               command == windows[index].buttons.front().id;
    };

    Click(view, back);
    Wheel(view, WM_MOUSEWHEEL, -WHEEL_DELTA, {frame.left - 2, frame.top});
    Wheel(view, WM_MOUSEWHEEL, -WHEEL_DELTA / 2, screen);
    Check(hits(0, 0), "first arrow, outside wheel and partial scroll do not advance");
    const POINT p = key(0);
    const int before = presses;
    SendMessageW(view, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    Wheel(view, WM_MOUSEWHEEL, -WHEEL_DELTA / 2, screen);
    SendMessageW(view, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
    Check(presses == before && hits(0, 1), "two half deltas advance once and cancel the old press");
    Wheel(view, WM_MOUSEHWHEEL, -WHEEL_DELTA, screen);
    Check(hits(0, 0), "horizontal wheel returns to the first card");
    bool all = true;
    for (int first = 0;; first = std::min(first + slots, count - slots)) {
        for (int slot = 0; slot < slots; ++slot) all &= hits(slot, first + slot);
        Click(view, next);
        if (first + slots == count) break;
    }
    const RECT after = Bounds(view);
    Check(all && hits(slots - 1, count - 1) && EqualRect(&frame, &after), "every preview reachable, stable last page");
    Click(view, back);
    Check(hits(0, ((count - slots - 1) / slots) * slots), "back from an overlapping tail returns to the prior page");
    Click(view, next);
    const int end = 34 + (slots - 1) * stride;
    const POINT cross = side ? POINT{d.Px(193), d.Px(end + 15)} : POINT{d.Px(end + 185), d.Px(23)};
    closed = nullptr;
    Click(view, cross);
    Check(!preview::Window() && closed == windows.back().window.handle, "last close control targets the last window");
    preview::Dismiss();
}

void Controls(const Display& d, List windows) {
    Options options;
    options.glass = false;
    options.picture = L"buttons";
    windows.resize(1);
    DWORD colour[16 * 16];
    std::fill_n(colour, 16 * 16, 0xffe0e0e0u);
    BYTE mask[32]{};
    std::shared_ptr<std::remove_pointer_t<HICON>> icon(
        CreateIcon(GetModuleHandleW(nullptr), 16, 16, 1, 32, mask, reinterpret_cast<BYTE*>(colour)), DestroyIcon);
    auto& s = windows.front();
    s.buttons = {{11, THBF_HIDDEN, icon}, {12, THBF_DISABLED, icon}, {13, 0, icon}, {14, THBF_NONINTERACTIVE, icon}};
    const RECT anchor = d.Anchor(Edge::kBottom);
    preview::Open(options, d.monitor, Edge::kBottom, anchor, windows);
    const HWND view = preview::Window();
    const RECT rect = Bounds(view);
    const auto point = [&](int x, int y) { return POINT{d.Px(x), d.Px(y)}; };
    const Bitmap bitmap;
    const RECT row = bitmap.Ink({d.Px(10), d.Px(155), d.Px(206), d.Px(188)});
    const RECT title = bitmap.Ink({d.Px(16), d.Px(8), d.Px(176), d.Px(38)});
    const RECT close = bitmap.Ink({d.Px(181), d.Px(11), d.Px(205), d.Px(35)});
    const double dx = .5 * (row.left + row.right + 1 - (rect.right - rect.left));
    const double dy = .5 * (title.top + title.bottom - close.top - close.bottom);
    std::printf("rendered row offset=%.1f px, title/close offset=%.1f px\n", dx, dy);
    Check(icon && !bitmap.pixels.empty() && row.right >= 0 && title.right >= 0 && close.right >= 0 &&
              std::abs(dx) <= 1 && std::abs(dy) <= 2,
          "three visible keys centered; title and close vertically aligned");
    Check(!bitmap.pixels.empty() && (bitmap.pixels[bitmap.pixels.size() / 2 + d.Px(80)] >> 24) == 255,
          "solid fallback when glass is disabled");
    const auto at = [&](const Bitmap& image, int x) {
        const size_t i = size_t(d.Px(171)) * image.info.biWidth + d.Px(x);
        return i < image.pixels.size() ? image.pixels[i] : 0;
    };
    Check(at(bitmap, 80) != at(bitmap, 108) && at(bitmap, 80) != at(bitmap, 155),
          "disabled icon is visible but distinct from the enabled one");

    const int before = presses;
    activated = closed = nullptr;
    Click(view, point(80, 171));
    Click(view, point(136, 171));
    Check(presses == before && !activated && !closed && preview::Window() == view,
          "disabled and noninteractive keys inert");
    Click(view, point(108, 171));
    Check(presses == before + 1 && command == 13 && pressed == s.window.handle, "middle key maps past the hidden key");

    std::vector<Button> model(1);
    model[0].windows.push_back(s.window);
    model[0].badges.resize(1);
    auto& keys = model[0].badges[0].buttons;
    keys = s.buttons;
    model[0].windows.front().title = L"Changed";
    preview::Refresh(d.monitor, model);
    Check(preview::Window() == view && bitmap.pixels != Bitmap().pixels, "title updates in the open preview");
    const POINT p = point(108, 171);
    SendMessageW(view, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    std::fill_n(colour, 16 * 16, 0xff3080d0u);
    keys[2].icon.reset(CreateIcon(GetModuleHandleW(nullptr), 16, 16, 1, 32, mask, reinterpret_cast<BYTE*>(colour)),
                       DestroyIcon);
    preview::Refresh(d.monitor, model);
    SendMessageW(view, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
    Check(keys[2].icon && at(Bitmap(), 108) == colour[0] && presses == before + 1,
          "a new picture paints in place and cancels an old press");
    keys[2].tip = L"Command";
    preview::Refresh(d.monitor, model);
    SendMessageW(view, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
    SendMessageW(view, WM_MOUSEHOVER, 0, MAKELPARAM(p.x, p.y));
    const HWND tip = FindWindowW(L"PillTaskbar.Own.Tooltip", nullptr);
    Check(tip && IsWindowVisible(tip), "dwell shows this command's tip");
    keys[2].tip.clear();
    preview::Refresh(d.monitor, model);
    Check(!IsWindow(tip), "clearing a tip while open dismisses it");
    SendMessageW(view, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    keys[2].flags = THBF_HIDDEN;
    preview::Refresh(d.monitor, model);
    SendMessageW(view, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
    Check(presses == before + 1 && !activated && !closed, "hidden between down and up cancels the command");
    for (auto& key : keys) key.flags = THBF_HIDDEN;
    preview::Refresh(d.monitor, model);
    const RECT smaller = Bounds(view);
    Check(std::abs(rect.bottom - rect.top - (smaller.bottom - smaller.top) - d.Px(32)) <= 1,
          "all hidden removes the button row");
    keys[2].flags = THBF_DISMISSONCLICK;
    preview::Refresh(d.monitor, model);
    Click(view, p);
    Check(presses == before + 2 && command == 13 && !preview::Window(), "dismiss-on-click delivers exactly once");
    preview::Dismiss();
}

void Identity(const Display& d, List windows) {
    Options options;
    options.glass = false;
    windows.resize(2);
    const RECT anchor = d.Anchor(Edge::kBottom);
    const LPARAM at = MAKELPARAM(d.Px(55), d.Px(58));
    activated = closed = nullptr;
    preview::Open(options, d.monitor, Edge::kBottom, anchor, windows);
    const HWND view = preview::Window();
    SendMessageW(view, WM_LBUTTONDOWN, MK_LBUTTON, at);
    std::vector<Button> model(1);
    for (const auto& s : windows) {
        model[0].windows.push_back(s.window);
        model[0].badges.push_back({.buttons = s.buttons});
    }
    model[0].windows[0].arrival += 100;
    preview::Refresh(d.monitor, model);
    SendMessageW(view, WM_LBUTTONUP, 0, at);
    Check(!activated && !closed && preview::Window() == view, "same handle, new arrival discards old down");
    Click(view, {d.Px(260), d.Px(58)});
    Check(activated == windows.back().window.handle && !closed && !preview::Window(),
          "second card activates only its window");
    windows.resize(1);
    preview::Open(options, d.monitor, Edge::kBottom, anchor, windows);
    model[0].windows.resize(1);
    model[0].badges.resize(1);
    preview::Refresh(d.monitor, model);
    Check(!preview::Window(), "no surviving member cannot inherit the preview");
    windows.front().window.process++;
    preview::Open(options, d.monitor, Edge::kBottom, anchor, windows);
    Check(!preview::Window(), "mismatched process rejected before display");
    windows.front().window.process--;
    List child = windows;
    child.front().window.handle =
        CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, windows.front().window.handle, nullptr,
                        GetModuleHandleW(nullptr), nullptr);
    preview::Open(options, d.monitor, Edge::kBottom, anchor, child);
    Check(child.front().window.handle && !preview::Window(), "a child handle never becomes a preview target");
    preview::Open(options, d.monitor, Edge::kBottom, anchor, windows);
    const HWND stale = preview::Window();
    DestroyWindow(windows.front().window.handle);
    Click(stale, {d.Px(193), d.Px(23)});
    Check(stale && !closed && !preview::Window(), "dead handle never receives close");
    preview::Refresh(d.monitor, model);
    Check(!preview::Window(), "refresh cannot reopen a dismissed preview");
}

}  // namespace

namespace own::windows_list {
bool Current(const AppWindow& window, LONGLONG* rank) {
    if (rank) *rank = 0;
    DWORD process = 0;
    return window.arrival && GetWindowThreadProcessId(window.handle, &process) && process == window.process;
}
void Show(HWND window) {
    activated = window;
}
void CloseIt(HWND window) {
    closed = window;
}
}  // namespace own::windows_list

namespace own::front {
bool Press(HWND window, const ThumbButton& button) {
    ++presses;
    pressed = window;
    command = button.id;
    return true;
}
}  // namespace own::front

int main() {
    if (!Isolated()) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bloom::SetAnimation(bloom::Animation::kOff);
    std::vector<Display> displays;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT rect, LPARAM data) -> BOOL {
            UINT x = 96, y = 96;
            GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
            reinterpret_cast<std::vector<Display>*>(data)->push_back({monitor, *rect, x});
            return TRUE;
        },
        LPARAM(&displays));
    if (displays.empty()) return 2;
    for (const Display& d : displays) {
        std::printf("monitor=(%ld,%ld) dpi=%u\n", d.m.left, d.m.top, d.dpi);
        const int count = std::max(d.m.right - d.m.left, d.m.bottom - d.m.top) / d.Px(160) + 5;
        List windows;
        for (int i = 0; i < count; ++i) {
            const auto title = L"Window " + std::to_wstring(i + 1);
            const HWND w =
                CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", title.c_str(), WS_POPUP | WS_VISIBLE,
                                d.m.left, d.m.top, 360, 200, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!w) return 2;
            windows.push_back({{w, {}, {}, title, d.monitor, false, false, GetCurrentProcessId(), UINT_PTR(i + 1)},
                               {{UINT(40 + i), 0}}});
        }
        for (const Edge edge : {Edge::kTop, Edge::kBottom, Edge::kLeft, Edge::kRight}) Paging(d, edge, windows);
        Controls(d, windows);
        Identity(d, windows);
        preview::Dismiss();
        for (size_t i = 1; i < windows.size(); ++i) DestroyWindow(windows[i].window.handle);
    }
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
