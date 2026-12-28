// SPDX-License-Identifier: GPL-3.0-only
#include "launcher.h"

#include <windows.h>
#include <shellapi.h>

#include "process.h"
#include "windows_bar.h"

namespace own::launcher {

namespace {

constexpr wchar_t kShowBloom[] = L"Local\\Bloom.Show";
constexpr wchar_t kBloom[] = L"%LOCALAPPDATA%\\BloomLauncher\\current\\Bloom.exe";

}  // namespace

// Windows' own taskbar opens Start, which has to be let to the front by the program that was pressed.
void ShowStart() {
    HWND bar = windows_bar::Main();
    DWORD process = 0;
    if (bar && GetWindowThreadProcessId(bar, &process)) AllowSetForegroundWindow(process);
    PostMessageW(bar, WM_SYSCOMMAND, SC_TASKLIST, 0);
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
