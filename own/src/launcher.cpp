// SPDX-License-Identifier: GPL-3.0-only
#include "launcher.h"

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include "process.h"
#include "reveal_front.h"
#include "windows_bar.h"

namespace own::launcher {

namespace {

constexpr wchar_t kShowBloom[] = L"Local\\Bloom.Show";

}  // namespace

// Windows' own taskbar opens Start, which has to be let to the front by the program that was pressed.
void ShowStart() {
    HWND bar = windows_bar::Main();
    DWORD process = 0;
    if (!bar || !GetWindowThreadProcessId(bar, &process)) return;
    AllowSetForegroundWindow(process);
    PostMessageW(bar, WM_SYSCOMMAND, SC_TASKLIST, 0);
}

// Prefer the launcher's own marker, including when hidden. For an older Bloom
// ignore notices and the cloaked prewarmed launcher as before.
HWND BloomWindow() {
    HWND legacy = nullptr;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, nullptr, L"Bloom"));) {
        if (GetPropW(w, kBloomPress)) {
            if (reveal::Identify(w, false) == reveal::Kind::kLauncher) return w;
            continue;
        }
        DWORD cloaked = 0;
        if (legacy || !IsWindowVisible(w) || IsIconic(w) || (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_NOACTIVATE) ||
            (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked))
            continue;
        if (reveal::Identify(w, false) == reveal::Kind::kLauncher) legacy = w;
    }
    return legacy;
}

void ShowBloom() {
    AllowSetForegroundWindow(ASFW_ANY);
    if (HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kShowBloom)) {
        SetEvent(event);
        CloseHandle(event);
        return;
    }
    wchar_t path[MAX_PATH];
    const DWORD n = ExpandEnvironmentStringsW(kBloom, path, ARRAYSIZE(path));
    // Without Bloom the button still opens something.
    if (!n || n > ARRAYSIZE(path) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return ShowStart();
    if (HANDLE process = StartProgram(path, L"--show")) CloseHandle(process);
}

void Run(const std::wstring& app) {
    Open(app.find(L":\\") == 1 ? app : L"shell:AppsFolder\\" + app);
}

void Open(const std::wstring& address) {
    ShellExecuteW(nullptr, nullptr, address.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace own::launcher
