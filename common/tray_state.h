// SPDX-License-Identifier: GPL-3.0-only
// The bar, crash guard and host share the same recovery protocol. Never treat an
// unmarked Windows preference as ours or store our temporary changes in the registry.
#pragma once

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "shell_taskbar.h"
#include "deadman.h"
#include "guard.h"
#include "names.h"
#include "tray_region.h"

namespace own::tray {

// The low bit belongs to auto-hide. Never put back other flags from an old snapshot.
inline constexpr wchar_t kUserState[] = L"PillTaskbar.Own.UserState";
inline constexpr wchar_t kKeeper[] = L"PillTaskbar.Own.Keeper";
inline constexpr wchar_t kVeil[] = L"PillTaskbar.Own.Veil";
inline constexpr UINT kStateMs = 400;

inline thread_local Deadman* g_ui;

inline void Progress() {
    if (g_ui) g_ui->Work(kStuckMs);
}

// Explorer can recreate its window with our temporary bit still on. The pill and guard, including their
// replacements, share only the PID that owes a transition back to fixed. The last process closes the section.
struct Session {
    const std::wstring name = L"Local\\PillTaskbar.Own.Shell." + std::to_wstring(UINT_PTR(GetDesktopWindow()));
    HANDLE mutex = CreateMutexW(nullptr, FALSE, (name + L".Lock").c_str());
    HANDLE memory = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(DWORD), name.c_str());
    DWORD* fixedBy = memory ? static_cast<DWORD*>(MapViewOfFile(memory, FILE_MAP_WRITE, 0, 0, sizeof(DWORD))) : nullptr;

    ~Session() {
        if (fixedBy) UnmapViewOfFile(fixedBy);
        if (memory) CloseHandle(memory);
        if (mutex) CloseHandle(mutex);
    }
};

inline Session& Shared() {
    static Session session;
    return session;
}

inline bool HoldState() {
    return Shared().mutex && Shared().fixedBy;
}

// Check ownership and change the shell under the same lock, including --unveil from another process.
struct Claim {
    explicit Claim(DWORD timeout = kStateMs) {
        if (!HoldState()) return;
        const DWORD got = WaitForSingleObject(Shared().mutex, timeout);
        if (got == WAIT_OBJECT_0 || got == WAIT_ABANDONED) fixedBy = Shared().fixedBy;
    }
    ~Claim() {
        if (fixedBy) ReleaseMutex(Shared().mutex);
    }
    Claim(const Claim&) = delete;
    DWORD* fixedBy = nullptr;
};

inline HANDLE Token(DWORD pid) {
    return HANDLE(UINT_PTR(pid));
}

inline bool Is(HWND window, const wchar_t* expected = nullptr) {
    if (GetPropW(window, kOursProp)) return false;
    DWORD pid = 0, tid = 0;
    return bloom::shell_taskbar::Identify(window, expected ? expected : kTrayClass, pid, tid) ||
           (!expected && bloom::shell_taskbar::Identify(window, kSecondTrayClass, pid, tid));
}

// A walk through changing Z order can skip live windows. The UI and forwarding threads
// share the same primary until it is destroyed or ceases to be the shell's taskbar.
inline HWND Main() {
    Progress();
    static std::mutex lock;
    static HWND primary = nullptr;
    std::lock_guard hold(lock);
    if (primary && Is(primary, kTrayClass)) return primary;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, kTrayClass, nullptr));)
        if (Is(w, kTrayClass)) return primary = w;
    return primary = nullptr;
}

inline std::vector<HWND> Find() {
    std::vector<HWND> found;
    if (HWND primary = Main()) found.push_back(primary);
    // A display can gain a secondary bar without losing any of the other bars.
    static std::mutex lock;
    static std::vector<HWND> secondary;
    std::lock_guard hold(lock);
    std::erase_if(secondary, [](HWND w) { return !Is(w, kSecondTrayClass); });
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, kSecondTrayClass, nullptr));)
        if (Is(w, kSecondTrayClass) && std::find(secondary.begin(), secondary.end(), w) == secondary.end())
            secondary.push_back(w);
    found.insert(found.end(), secondary.begin(), secondary.end());
    return found;
}

// SHAppBarMessage finds the first Shell_TrayWnd, which may be our own forwarding window.
// For the two scalar state messages address the real window directly with the same fixed-width
// WM_COPYDATA layout. No shared rectangle is involved. A timed-out read is NOT state zero.
inline bool State(HWND bar, DWORD message, DWORD& flags) {
    struct StateMessage {
        DWORD size, owner, callback, edge;
        RECT rect;
        LONGLONG param;
        DWORD message, pad;
        ULONGLONG shared;
        DWORD process, pad2;
    };
    static_assert(sizeof(StateMessage) == 64 && offsetof(StateMessage, message) == 40);
    if (!bar || bar != Main()) return false;
    StateMessage data{};
    // Match SHAppBarMessage: even scalar requests identify the receiving process.
    if (!GetWindowThreadProcessId(bar, &data.process) || !data.process) return false;
    data.size = offsetof(StateMessage, message);
    data.owner = HandleToULong(bar);
    data.message = message;
    if (message == ABM_SETSTATE) data.param = flags;
    COPYDATASTRUCT packet{0, sizeof(data), &data};
    DWORD_PTR answer = 0;
    Progress();
    if (!SendMessageTimeoutW(bar, WM_COPYDATA, WPARAM(bar), LPARAM(&packet),
                             SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, kStateMs, &answer) ||
        bar != Main())
        return false;
    if (message == ABM_GETSTATE) flags = DWORD(answer);
    return message == ABM_GETSTATE || answer != 0;
}

inline bool SetHide(HWND bar, DWORD now, bool hide) {
    if (bool(now & ABS_AUTOHIDE) == hide) return true;
    DWORD next = hide ? now | ABS_AUTOHIDE : now & ~DWORD(ABS_AUTOHIDE);
    DWORD read = 0;
    return State(bar, ABM_SETSTATE, next) && State(bar, ABM_GETSTATE, read) && bool(read & ABS_AUTOHIDE) == hide;
}

inline bool Veiled(HWND bar) {
    RECT box;
    return GetWindowRgnBox(bar, &box) == NULLREGION;
}

inline bool ForgetVeil(HWND bar, HANDLE keeper) {
    if (GetPropW(bar, kVeil) != keeper) return false;
    region::Forget(bar);
    return RemovePropW(bar, kVeil) == keeper;
}

inline bool Unveil(HWND bar, DWORD pill = 0) {
    const HANDLE keeper = GetPropW(bar, kVeil);
    if (!keeper || (pill && keeper != Token(pill))) return true;
    Progress();
    if (Veiled(bar)) {
        if (!SendMessageTimeoutW(bar, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, kStateMs,
                                 nullptr) ||
            GetPropW(bar, kVeil) != keeper)
            return false;
        // Explorer can replace the empty region itself while answering the message. Its new choice wins.
        if (Veiled(bar) && !region::Restore(bar)) return false;
    }
    return !Veiled(bar) && region::RestoreWorkArea(bar) && ForgetVeil(bar, keeper);
}

// The compatibility host can outlive a tray HWND. Its guard pins the process object,
// but a pinned PID, a recovery listener or a different host is not a live owner.
inline bool LiveIsland(DWORD pid) {
    if (!pid) return false;
    HANDLE island = OpenEventW(SYNCHRONIZE, FALSE, guard::IslandName(pid).c_str());
    if (!island) return false;
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    const bool live = process ? WaitForSingleObject(process, 0) == WAIT_TIMEOUT : GetLastError() == ERROR_ACCESS_DENIED;
    if (process) CloseHandle(process);
    CloseHandle(island);
    return live;
}

inline bool Restore(DWORD pill) {
    Claim claim;
    if (!claim.fixedBy || (!pill && (FindWindowW(kHostClass, nullptr) || LiveIsland(*claim.fixedBy)))) return false;
    HWND bar = Main();
    const HANDLE keeper = bar ? GetPropW(bar, kKeeper) : nullptr;
    if (pill && keeper && keeper != Token(pill)) return *claim.fixedBy != pill;
    if (pill && !keeper && *claim.fixedBy && *claim.fixedBy != pill) return true;
    bool restored = true;
    for (HWND b : Find()) restored &= Unveil(b, pill);
    if (!bar) return restored && !*claim.fixedBy;
    if (bar != Main() || GetPropW(bar, kKeeper) != keeper) return false;
    UINT_PTR kept = UINT_PTR(GetPropW(bar, kUserState));
    if (!kept && *claim.fixedBy) {
        // A stop can win the race with the first PutAway on a new shell. Leave a retryable property there too.
        kept = 1;
        if (!SetPropW(bar, kUserState, HANDLE(kept))) return false;
    }
    if (kept) {
        DWORD now = 0;
        // We only ever turned it on. An off bit seen just before exit is the user's latest choice.
        if (!State(bar, ABM_GETSTATE, now) || GetPropW(bar, kKeeper) != keeper ||
            UINT_PTR(GetPropW(bar, kUserState)) != kept || !SetHide(bar, now, (kept - 1) & now & ABS_AUTOHIDE) ||
            GetPropW(bar, kKeeper) != keeper || UINT_PTR(GetPropW(bar, kUserState)) != kept)
            return false;
        RemovePropW(bar, kUserState);
        if (bar != Main() || GetPropW(bar, kUserState)) return false;
    }
    *claim.fixedBy = 0;
    // If a secondary window is still unresponsive, a successor must also inherit its outstanding veil.
    if (!restored) return false;
    if (keeper && GetPropW(bar, kKeeper) == keeper) RemovePropW(bar, kKeeper);
    return !GetPropW(bar, kKeeper);
}

// A missing process does not guarantee that the Windows bar is visible.
inline bool Pending() {
    Claim claim;
    if (!claim.fixedBy || *claim.fixedBy) return true;
    for (HWND bar : Find())
        if (GetPropW(bar, kKeeper) || GetPropW(bar, kUserState) || GetPropW(bar, kVeil)) return true;
    return false;
}

}  // namespace own::tray
