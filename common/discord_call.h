// SPDX-License-Identifier: GPL-3.0-only
// Whether a call of Discord's goes on, and since when: Windows writes down which program uses the microphone (what its
// privacy page shows), and Discord uses it for as long as one is in a call or a voice channel. Nothing is asked of
// Discord and nothing of the call itself is known: not who is in it, nor what is said.
//
// A test of the microphone in Discord's settings looks the same as a call.
#pragma once

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bloom::call {

// The key that changes as a program takes the microphone or lets go of it.
inline constexpr PCWSTR kMicrophoneKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone";
inline constexpr PCWSTR kPrograms = L"NonPackaged";

// A program's last use of the microphone, in FILETIMEs (UTC). `stop` 0: it uses it now.
struct MicUse {
    std::wstring program;  // its whole path
    uint64_t start = 0, stop = 0;
};

// Discord's own program, or its Canary or PTB.
inline bool IsDiscord(std::wstring_view program) {
    std::wstring_view name = program.substr(program.rfind(L'\\') + 1);
    for (std::wstring_view known : {L"Discord.exe", L"DiscordCanary.exe", L"DiscordPTB.exe"})
        if (name.size() == known.size() && _wcsnicmp(name.data(), known.data(), name.size()) == 0) return true;
    return false;
}

struct Call {
    std::wstring program;
    uint64_t start = 0;
    bool operator==(const Call&) const = default;
};

inline bool IsOf(DWORD process, const std::wstring& program) {
    HANDLE one = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!one) return false;
    wchar_t path[MAX_PATH];
    DWORD n = ARRAYSIZE(path);
    const bool same = QueryFullProcessImageNameW(one, 0, path, &n) && !_wcsicmp(path, program.c_str());
    CloseHandle(one);
    return same;
}

inline bool Runs(const std::wstring& program) {
    const std::wstring name = program.substr(program.rfind(L'\\') + 1);
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W one{sizeof(one)};
    bool found = false;
    for (BOOL more = Process32FirstW(all, &one); more && !found; more = Process32NextW(all, &one))
        found = _wcsicmp(one.szExeFile, name.c_str()) == 0 && IsOf(one.th32ProcessID, program);
    CloseHandle(all);
    return found;
}

// The call that goes on, the latest where there are several. `runs`: whether a program runs; one that ended without
// Windows writing it down (the PC lost its power) has a use without an end.
inline std::optional<Call> Running(const std::vector<MicUse>& uses,
                                   const std::function<bool(const std::wstring&)>& runs) {
    const MicUse* latest = nullptr;
    for (const MicUse& use : uses)
        if (!use.stop && use.start && IsDiscord(use.program) && (!latest || use.start > latest->start) &&
            runs(use.program))
            latest = &use;
    return latest ? std::optional(Call{latest->program, latest->start}) : std::nullopt;
}

// Follows one call over what is read. Another microphone picked in a call ends the use and begins a new one at once:
// the call goes on, from when it began.
class Follower {
public:
    static constexpr uint64_t kSame = 5 * 10'000'000ull;  // the microphone taken again within this is the same call

    // The call to show, with what is `running` at `now` (FILETIME, UTC). For kSame after an end it still is the one
    // that ended (Ending): look again when that is over.
    std::optional<Call> Next(const std::optional<Call>& running, uint64_t now) {
        if (running) {
            bool same = call_ && (!ended_ || running->start <= ended_ + kSame);
            call_ = Call{running->program, same ? std::min(call_->start, running->start) : running->start};
            ended_ = 0;
        } else if (call_) {
            if (!ended_) ended_ = now;
            if (now >= ended_ + kSame) call_.reset(), ended_ = 0;
        }
        return call_;
    }

    bool Ending() const { return ended_ != 0; }

private:
    std::optional<Call> call_;
    uint64_t ended_ = 0;
};

// The programs' uses as Windows has them written down.
inline std::vector<MicUse> ReadMicUses() {
    std::vector<MicUse> uses;
    HKEY all = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kMicrophoneKey) + L"\\" + kPrograms).c_str(), 0,
                      KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE, &all) != ERROR_SUCCESS)
        return uses;
    wchar_t name[512];
    for (DWORD i = 0;; i++) {
        DWORD length = ARRAYSIZE(name);
        LSTATUS found = RegEnumKeyExW(all, i, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (found == ERROR_MORE_DATA) continue;  // a path this long is not Discord's
        if (found != ERROR_SUCCESS) break;
        MicUse use;
        use.program = name;
        std::ranges::replace(use.program, L'#', L'\\');  // as Windows writes a path in a key's name
        if (!IsDiscord(use.program)) continue;
        auto time = [&](PCWSTR value, uint64_t& into) {
            DWORD size = sizeof(into);
            return RegGetValueW(all, name, value, RRF_RT_REG_QWORD, nullptr, &into, &size) == ERROR_SUCCESS;
        };
        if (time(L"LastUsedTimeStart", use.start) && time(L"LastUsedTimeStop", use.stop)) uses.push_back(use);
    }
    RegCloseKey(all);
    return uses;
}

}  // namespace bloom::call
