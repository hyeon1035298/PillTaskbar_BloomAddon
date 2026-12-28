// SPDX-License-Identifier: GPL-3.0-only
//
// Private to the taskbar host, runtime and mod. The file is replaced only
// after the crash guard covers every provisional table in this generation.

#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace taskbar_recovery {

constexpr DWORD kRequireReady = 4;  // Config.flags, explorer only
constexpr wchar_t kReadyFile[] = L"taskbar-ready.txt";
constexpr DWORD kView = 1;
constexpr DWORD kTray = 2;
constexpr DWORD kRebuild = 4;

enum class HookState { Waiting, Attempted, Applied, Unresolved, Failed };

constexpr bool CanRetry(HookState state, DWORD retry, DWORD group) {
    return state == HookState::Unresolved && (retry & group) != 0;
}

// These two hook groups can load independently after the taskbar itself.
constexpr DWORD Group(std::wstring_view name) {
    return name == L"taskbar.view.dll" ? kView : name == L"systemtray.dll" ? kTray : 0;
}

// First line: target process and generation. Each following line is a
// complete <lower-case module>_<PDB ID>, never an address or a path.
inline bool ForProcess(std::wstring_view notice, DWORD pid) {
    return pid && notice.starts_with(std::to_wstring(pid) + L":");
}

inline bool Permitted(std::wstring_view notice, DWORD pid, const std::wstring& key) {
    return ForProcess(notice, pid) && !key.empty() && notice.find(L"\n" + key + L"\n") != notice.npos;
}

inline bool EmbeddedTray(std::wstring_view notice, DWORD pid, const std::wstring& key) {
    return key.starts_with(L"taskbar.view.dll_") && Permitted(notice, pid, L"embedded:" + key);
}

inline std::wstring_view NoticeKey(std::wstring_view notice, std::wstring_view prefix) {
    auto start = notice.find(prefix);
    if (start == notice.npos) return {};
    ++start;  // skip the line separator
    auto end = notice.find(L'\n', start);
    return end == notice.npos ? std::wstring_view{} : notice.substr(start, end - start);
}

inline std::wstring_view GroupKey(std::wstring_view notice, DWORD group) {
    if (group == kView) return NoticeKey(notice, L"\ntaskbar.view.dll_");
    auto tray = NoticeKey(notice, L"\ntray:taskbar.view.dll_");
    return tray.empty() ? NoticeKey(notice, L"\nsystemtray.dll_") : tray.substr(std::wstring_view(L"tray:").size());
}

inline DWORD NewlyApproved(std::wstring_view previous, std::wstring_view next) {
    DWORD added = 0;
    for (auto group : {kView, kTray}) {
        auto key = GroupKey(next, group);
        if (!key.empty() && key != GroupKey(previous, group)) added |= group;
    }
    return added;
}

inline bool Approved(std::wstring_view notice, DWORD pid, const std::wstring& key, DWORD group) {
    if (group == kTray && key.starts_with(L"taskbar.view.dll_"))
        return EmbeddedTray(notice, pid, key) && Permitted(notice, pid, L"tray:" + key);
    if (group == kTray && !key.starts_with(L"systemtray.dll_")) return false;
    if (group == kView && !key.starts_with(L"taskbar.view.dll_")) return false;
    return Permitted(notice, pid, key);
}

inline DWORD RetryGroup(std::wstring_view notice, const std::wstring& name) {
    if (name == L"systemtray.dll" && notice.find(L"\ntray:taskbar.view.dll_") != notice.npos) return kTray;
    return notice.find(L"\n" + name + L"_") != notice.npos ? Group(name) : 0;
}

inline DWORD RecoveryMask(std::wstring_view notice, DWORD unresolved) {
    DWORD groups = RetryGroup(notice, L"taskbar.view.dll") | RetryGroup(notice, L"systemtray.dll");
    DWORD rebuild = notice.find(L":rebuild\n") == notice.npos ? 0 : kRebuild;
    return rebuild | (groups & unresolved);
}

}  // namespace taskbar_recovery
