// SPDX-License-Identifier: GPL-3.0-only
// Each build selects a single add-on. Its real engine, controls and panel builders are in this translation unit.
#include BLOOM_WIDGET_SOURCE
#include "engine.h"
#include "island.h"
#include "icons.h"

namespace bloom::widget {

constexpr wchar_t kClass[] = L"Bloom.Addon.Widget." WH_MOD_ID;
constexpr wchar_t kReady[] = L"Bloom.Widget.Ready";
constexpr ULONGLONG kPollMs = 5000;

std::wstring ImagePath(HANDLE process) {
    std::wstring path(32768, L'\0');
    DWORD size = DWORD(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size)) return {};
    path.resize(size);
    return path;
}

// A PID alone is not the identity of the host. Retain this exact process handle throughout.
winrt::handle Owner(PCWSTR pid) {
    if (!*pid || wcsspn(pid, L"0123456789") != wcslen(pid)) return {};
    auto id = wcstoull(pid, nullptr, 10);
    if (!id || id >= MAXDWORD || id == GetCurrentProcessId()) return {};
    winrt::handle owner{OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(id))};
    if (!owner) return {};
    auto self = ImagePath(GetCurrentProcess());
    auto slash = self.find_last_of(L'\\');
    if (slash == self.npos) return {};
    auto expected = self.substr(0, slash + 1) + BLOOM_WIDGET_HOST;
    auto host = ImagePath(owner.get());
    if (CompareStringOrdinal(expected.c_str(), -1, host.c_str(), -1, TRUE) != CSTR_EQUAL ||
        WaitForSingleObject(owner.get(), 0) != WAIT_TIMEOUT)
        return {};
    return owner;
}

bool SetFolder(PCWSTR path) {
    if (!path[0] || !path[1] || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) return false;
    folder.resize(32768);
    DWORD count = GetFullPathNameW(path, DWORD(folder.size()), folder.data(), nullptr);
    if (!count || count >= folder.size()) return false;
    folder.resize(count);
    DWORD attr = GetFileAttributesW(folder.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

struct Watch {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit Watch(const std::wstring& path) {
        constexpr DWORD flags = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
        if (!path.empty()) handle = FindFirstChangeNotificationW(path.c_str(), FALSE, flags);
    }
    void Close() {
        if (handle != INVALID_HANDLE_VALUE) FindCloseChangeNotification(std::exchange(handle, INVALID_HANDLE_VALUE));
    }
    ~Watch() { Close(); }
    void Rearm() {
        if (!FindNextChangeNotification(handle)) Close();
    }
};

POINT ScreenPoint(LPARAM pair) {
    return {short(LOWORD(pair)), short(HIWORD(pair))};
}

#ifdef BLOOM_WIDGET_BRIGHTNESS
struct Wheel {
    UINT message = RegisterWindowMessageW(L"Bloom.Widget.Wheel");
    HWND over = nullptr;
    POINT last{};
    DWORD when = 0;

    void Hover(POINT point) {
        over = AtPoint(point, own::kPillClass);
        last = point;
        when = DWORD(GetMessageTime());
    }

    void Receive(WPARAM delta, POINT point, const Icon& icon) {
        LONG value = LONG(delta);
        if (!icon.added || !value || value < SHRT_MIN || value > SHRT_MAX || !g_prefs.wheelStep) return;
        HWND pill = AtPoint(point, own::kPillClass);
        RECT bounds{};
        POINT cursor{};
        HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONULL);
        if (!monitor || !pill || MonitorFromWindow(pill, MONITOR_DEFAULTTONULL) != monitor ||
            !GetWindowRect(pill, &bounds) || !PtInRect(&bounds, point) || !GetCursorPos(&cursor) ||
            std::abs(cursor.x - point.x) > 4 || std::abs(cursor.y - point.y) > 4)
            return;
        // A mirrored icon has just one shell rectangle. In that case the pill posts the
        // version-4 hover for this exact icon, on this monitor, immediately before the wheel.
        bool hovered = over == pill && last.x == point.x && last.y == point.y && DWORD(GetMessageTime()) - when < 250;
        over = nullptr;
        if (!hovered && (!icon.Bounds(bounds) || !PtInRect(&bounds, point))) return;
        int steps = Notches(g_widgets.front()->wheel, value);
        if (steps) StepAll(steps * g_prefs.wheelStep);
    }
};
#endif

struct App {
    Island island;
    Icons icons;
    const std::wstring program = ImagePath(GetCurrentProcess());
    UINT created = RegisterWindowMessageW(L"TaskbarCreated");
#ifdef BLOOM_WIDGET_BRIGHTNESS
    Wheel wheel;
#endif
    bool started = false, ready = false, closing = false, lookChanged = false;

    void RequestClose() {
        closing = true;
        if (ready) RemovePropW(window, kReady);
        ready = false;
    }

    void TrayEvent(WPARAM wp, LPARAM lp) {
        unsigned slot = HIWORD(lp) - kFirstIcon;
        if (slot >= icons.slots.size() || !icons.slots[slot].added) return;
        const auto& icon = icons.slots[slot];
        POINT point = ScreenPoint(wp);
        switch (LOWORD(lp)) {
#ifdef BLOOM_WIDGET_BRIGHTNESS
            case WM_MOUSEMOVE:
                wheel.Hover(point);
                break;
#endif
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
                island.ButtonDown(slot, LOWORD(lp) == WM_LBUTTONDBLCLK);
                break;
            case NIN_KEYSELECT:
            case NIN_SELECT: {
                RECT bounds;
                if ((point.x == -1 && point.y == -1) || !MonitorFromPoint(point, MONITOR_DEFAULTTONULL)) {
                    if (!icon.Bounds(bounds)) return;
                    point = {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
                }
                focusedIcon = icon.id;
                RefreshLook(std::exchange(lookChanged, false));
                island.Primary(point, slot, LOWORD(lp) == NIN_KEYSELECT);
                break;
            }
            case WM_CONTEXTMENU:
                Secondary();
                break;
        }
    }

    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!app) return DefWindowProcW(hwnd, message, wp, lp);
        if (message == WM_CLOSE || (message == WM_ENDSESSION && wp)) {
            app->RequestClose();
            return 0;
        }
        if (app->closing) return DefWindowProcW(hwnd, message, wp, lp);
        try {
            if (message == app->created) {
                app->icons.Restore();
                return 0;
            }
            if (message == WM_SETTINGCHANGE || message == WM_THEMECHANGED || message == WM_DWMCOLORIZATIONCOLORCHANGED)
                app->lookChanged = true;
            if (app->ready && message == kTrayCallback) {
                app->TrayEvent(wp, lp);
                return 0;
            }
#ifdef BLOOM_WIDGET_BRIGHTNESS
            if (app->ready && message == app->wheel.message) {
                app->wheel.Receive(wp, ScreenPoint(lp), app->icons.slots.front());
                return 0;
            }
#endif
        } catch (...) {
            ClosePanel();
            return 0;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }

    bool Create(HINSTANCE instance) {
        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpszClassName = kClass;
        wc.lpfnWndProc = Proc;
        if (!created || !RegisterClassW(&wc)) return false;
#ifdef BLOOM_WIDGET_BRIGHTNESS
        if (!wheel.message) return false;
#endif
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                 nullptr, instance, nullptr);
        if (!window) return false;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        island.Create(instance);
        return true;
    }

    bool Pump() {
        MSG m;
        for (int i = 0; i < 64 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); ++i) {
            if (m.message == WM_QUIT) return false;
            island.Dispatch(m);
            if (closing && !icons.closing) break;
        }
        return true;
    }

    int Run(HANDLE owner) {
        Watch data(folder);
        const std::wstring settings = SettingsPath();
        Watch look(settings.substr(0, settings.find_last_of(L'\\')));
        ULONGLONG poll = GetTickCount64() + kPollMs;
        while (!closing) {
            HANDLE waits[4] = {owner};
            DWORD count = 1;
            if (HANDLE worker = WorkerHandle()) waits[count++] = worker;
            if (data.handle != INVALID_HANDLE_VALUE) waits[count++] = data.handle;
            if (look.handle != INVALID_HANDLE_VALUE) waits[count++] = look.handle;
            ULONGLONG now = GetTickCount64();
            DWORD delay = now < poll ? DWORD(poll - now) : 0;
            if (!ready || !icons.Ready() || icons.Settling()) delay = std::min<DWORD>(delay, 250);
            DWORD result = MsgWaitForMultipleObjectsEx(count, waits, delay, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (result == WAIT_FAILED) return 1;
            if (result == WAIT_OBJECT_0) return 0;
            HANDLE signaled = result < WAIT_OBJECT_0 + count ? waits[result - WAIT_OBJECT_0] : nullptr;
            if (signaled && signaled == WorkerHandle()) return 1;
            bool dataChanged = signaled == data.handle;
            if (dataChanged) data.Rearm();
            if (signaled == look.handle) {
                look.Rearm();
                lookChanged = true;
            }
            if (!Pump()) return closing ? 0 : 1;
            if (closing) break;
            bool fallback = GetTickCount64() >= poll;
            if (fallback) poll = GetTickCount64() + kPollMs;
            if (!started) {
                if (!tray.IsLoaded()) continue;
                if (WaitForSingleObject(owner, 0) != WAIT_TIMEOUT) return 0;
                started = true;
                if (!StartEngine()) return 1;
            }
            if (fallback || dataChanged) RefreshSettings();
            if (lookChanged || fallback) RefreshLook(std::exchange(lookChanged, false));
            if (ready && !EngineReady()) return 1;
            if (!g_widgets.front()->root.IsLoaded()) continue;
            icons.Update();
            icons.Settle(program);
            if (!ready && !closing && icons.Ready() && EngineReady()) {
                if (WaitForSingleObject(owner, 0) != WAIT_TIMEOUT) return 0;
                if (!SetPropW(window, kReady, HANDLE(1))) return 1;
                ready = true;
            }
        }
        return 0;
    }

    ~App() {
        RequestClose();
        icons.Stop();
        if (started) BeginStop();
        // Keep the dispatcher alive until the renderer and the last engine job let go.
        // A delayed hardware call must not release the single-instance lock early.
        while (icons.busy || (started && WorkersPending())) {
            MsgWaitForMultipleObjectsEx(0, nullptr, 20, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            Pump();
        }
        if (started) FinishStop();
        Pump();
        if (window) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            DestroyWindow(std::exchange(window, nullptr));
        }
    }
};

}  // namespace bloom::widget

int wmain(int argc, wchar_t** argv) try {
    using namespace bloom::widget;
    if (argc != 5 || wcscmp(argv[1], L"--owner") || wcscmp(argv[3], L"--data")) return 2;
    auto owner = Owner(argv[2]);
    if (!owner || !SetFolder(argv[4])) return 2;
    winrt::handle instance{CreateMutexW(nullptr, FALSE, L"Local\\Bloom.Addon.Widget." WH_MOD_ID)};
    if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) return 3;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int code = 1;
    {
        auto xaml = wux::Hosting::WindowsXamlManager::InitializeForCurrentThread();
        {
            App app;
            if (app.Create(GetModuleHandleW(nullptr))) code = app.Run(owner.get());
        }
        xaml.Close();
    }
    winrt::uninit_apartment();
    return code;
} catch (...) {
    return 1;
}
