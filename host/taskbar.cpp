// SPDX-License-Identifier: GPL-3.0-only

#include "taskbar.h"

#include <psapi.h>

#include <algorithm>

#include "util.h"

namespace host {

bool ExplorerImage(const std::wstring& image) {
#ifdef DRILL_SHELL  // own/drill/host.sh: the program that plays explorer on the drill's desktop
    if (EqualsNoCase(image.substr(image.rfind(L'\\') + 1), DRILL_SHELL)) return true;
#endif
    wchar_t windows[MAX_PATH];
    UINT n = GetWindowsDirectoryW(windows, ARRAYSIZE(windows));
    return n && n < ARRAYSIZE(windows) && EqualsNoCase(image, JoinPath(windows, L"explorer.exe"));
}

static HWND Island(HWND tray) {
    return FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
}

bool FindTaskbar(Taskbar& out) {
    // A shell replacement can use the same window class. Its presence
    // must not displace a live explorer or turn it into the target.
    HWND tray = nullptr;
    while ((tray = FindWindowExW(nullptr, tray, L"Shell_TrayWnd", nullptr))) {
        DWORD pid = 0;
        DWORD tid = GetWindowThreadProcessId(tray, &pid);
        if (!tid || !pid) continue;
        Handle p(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!p || !ExplorerImage(ProcessImagePath(p.get()))) continue;
        out = {tray, pid, tid, Island(tray)};
        return true;
    }
    return false;
}

bool ExplorerReady(bool hasIsland, uint64_t ageMs) {
    return ageMs >= kExplorerReadyMaxMs || (hasIsland && ageMs >= kExplorerSettleMs);
}

bool TaskbarHasIsland(HWND tray) {
    return Island(tray) != nullptr;
}

uint64_t ProcessAgeMs(DWORD pid) {
    uint64_t created = ProcessCreationTime(pid), now = NowTicks();
    if (!created) return UINT64_MAX;
    return now > created ? (now - created) / kTicksPerMs : 0;
}

std::vector<std::wstring> ProcessModules(DWORD pid) {
    std::vector<std::wstring> out;
    Handle p(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid));
    if (!p) return out;
    std::vector<HMODULE> mods(512);
    DWORD needed = 0;
    for (int tries = 0; tries < 4; tries++) {
        if (!EnumProcessModulesEx(p.get(), mods.data(), (DWORD)(mods.size() * sizeof(HMODULE)), &needed,
                                  LIST_MODULES_ALL))
            return out;
        if (needed <= mods.size() * sizeof(HMODULE)) break;
        mods.resize(needed / sizeof(HMODULE) + 64);
    }
    mods.resize(std::min<size_t>(mods.size(), needed / sizeof(HMODULE)));
    wchar_t path[MAX_PATH * 2];
    for (HMODULE m : mods) {
        DWORD n = GetModuleFileNameExW(p.get(), m, path, ARRAYSIZE(path));
        if (n) out.emplace_back(path, n);
    }
    return out;
}

uint64_t ProcessCreationTime(HANDLE process) {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    return ToTicks(created);
}

uint64_t ProcessCreationTime(DWORD pid) {
    Handle p(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    return p ? ProcessCreationTime(p.get()) : 0;
}

std::wstring ProcessImagePath(HANDLE process) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = ARRAYSIZE(buf);
    if (!QueryFullProcessImageNameW(process, 0, buf, &n)) return {};
    return std::wstring(buf, n);
}

bool ProcessAlive(DWORD pid, uint64_t created) {
    Handle p(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
    if (!p || WaitForSingleObject(p.get(), 0) != WAIT_TIMEOUT) return false;
    return created == 0 || ProcessCreationTime(p.get()) == created;
}

}  // namespace host
