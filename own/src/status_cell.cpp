// SPDX-License-Identifier: GPL-3.0-only
#include "status_cell.h"

namespace own::status_cell {

namespace {

// The title of Bloom's message-only window, and its property while the system panel is on.
constexpr wchar_t kWindow[] = L"Bloom.StatusCell", kProgram[] = L"Bloom.exe";
constexpr UINT kAnswerMs = 200;

// The bytes that go with Word::kSystem.
struct Click {
    INT32 left, top, right, bottom;
    UINT32 pressed;
    UINT32 until;  // the tick Windows' own panel opens at; Bloom leaves a later one alone
};
static_assert(sizeof(Click) == 24);

bool IsBloom(DWORD process) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!p) return false;
    wchar_t path[MAX_PATH];
    DWORD size = ARRAYSIZE(path);
    const bool read = QueryFullProcessImageNameW(p, 0, path, &size);
    CloseHandle(p);
    const wchar_t* name = read ? wcsrchr(path, L'\\') : nullptr;
    return name && !_wcsicmp(name + 1, kProgram);
}

}  // namespace

bool Ask(const wchar_t* on, Word word, void* bytes, DWORD size) {
    HWND bloom = FindWindowExW(HWND_MESSAGE, nullptr, nullptr, kWindow);
    DWORD process = 0;
    if (!bloom || !GetPropW(bloom, on) || IsHungAppWindow(bloom) || !GetWindowThreadProcessId(bloom, &process) ||
        !IsBloom(process))
        return false;
    AllowSetForegroundWindow(process);
    COPYDATASTRUCT data{ULONG_PTR(word), size, bytes};
    DWORD_PTR taken = 0;
    return SendMessageTimeoutW(bloom, WM_COPYDATA, 0, LPARAM(&data), SMTO_ABORTIFHUNG, kAnswerMs, &taken) && taken;
}

bool Open(RECT cells, DWORD pressed) {
    Click click{cells.left, cells.top, cells.right, cells.bottom, pressed, GetTickCount() + kAnswerMs};
    return Ask(kWindow, Word::kSystem, &click, sizeof(click));
}

}  // namespace own::status_cell
