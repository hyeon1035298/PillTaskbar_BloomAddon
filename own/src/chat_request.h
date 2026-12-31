// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <string>

#include "../../host/util.h"

namespace own::chat_request {

inline constexpr wchar_t kPill[] = L"Bloom.Usage.Pill";
inline constexpr wchar_t kRevealed[] = L"Bloom.Usage.Revealed";
inline constexpr DWORD kRevealMs = 3000;  // the longest slide (2 s) plus a delayed frame

inline std::wstring RevealEvent(DWORD barPid, const std::wstring& ticket) {
    return L"Local\\Bloom.Usage." + std::to_wstring(barPid) + L"." + ticket;
}

inline constexpr ULONG_PTR kChat = 0x424C4348;
inline constexpr UINT kConfirmMs = 400;

inline bool SameUser(HANDLE process) {
    auto read = [](HANDLE p, void* buffer) {
        HANDLE token = nullptr;
        DWORD size = 0;
        if (!OpenProcessToken(p, TOKEN_QUERY, &token)) return false;
        const bool ok =
            GetTokenInformation(token, TokenUser, buffer, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE, &size);
        CloseHandle(token);
        return ok;
    };
    alignas(TOKEN_USER) BYTE theirs[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE], mine[sizeof(theirs)];
    return read(process, theirs) && read(GetCurrentProcess(), mine) &&
           EqualSid(reinterpret_cast<TOKEN_USER*>(theirs)->User.Sid, reinterpret_cast<TOKEN_USER*>(mine)->User.Sid);
}

// The sender HWND alone can be forged. Ask the live Bloom on this desktop to confirm this
// exact click for this window, with no message pumping while the window is being validated.
inline bool Confirm(HWND target, HWND sender, const COPYDATASTRUCT* packet) {
    DWORD pid = 0, here = 0, there = 0, live = 0;
    wchar_t title[64];
    if (!packet || (packet->dwData >> 32) != kChat || !sender || !GetWindowThreadProcessId(sender, &pid) ||
        !GetWindowTextW(sender, title, ARRAYSIZE(title)) || wcscmp(title, L"Bloom.TaskbarChat") ||
        !GetWindowThreadProcessId(FindWindowExW(HWND_MESSAGE, nullptr, nullptr, L"Bloom.StatusCell"), &live) ||
        live != pid || !ProcessIdToSessionId(GetCurrentProcessId(), &here) || !ProcessIdToSessionId(pid, &there) ||
        here != there)
        return false;
    host::Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wchar_t path[MAX_PATH];
    DWORD n = ARRAYSIZE(path);
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, path, &n) ||
        !host::EqualsNoCase(host::FileName(path), L"Bloom.exe") || !SameUser(process.get()))
        return false;
    DWORD_PTR reply = 0;
    return SendMessageTimeoutW(sender, WM_COPYDATA, WPARAM(target), LPARAM(packet),
                               SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, kConfirmMs, &reply) &&
           reply == 1;
}

}  // namespace own::chat_request
