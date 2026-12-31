// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <objbase.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>

namespace own::calls {

inline constexpr UINT kChanged = WM_APP + 21, kMic = WM_APP + 75;

struct State {
    uint64_t start = 0, use = 0;  // the call and the present microphone use can start at different times
    bool speaks = false, muted = false;
    std::shared_ptr<std::remove_pointer_t<HICON>> icon;
    bool operator==(const State&) const = default;
};

// A sheet may ask only for the microphone of the call for which this pill opened it.
// No program name, audio session or device identifier crosses the process boundary.
struct Ticket {
    uint64_t key = 0, start = 0, use = 0;
    DWORD pid = 0;

    static Ticket For(const State& state) {
        GUID id{};
        uint64_t key = 0;
        if (SUCCEEDED(CoCreateGuid(&id))) std::memcpy(&key, &id, sizeof(key));
        return {key & ~1ull, state.start, state.use};
    }
    std::wstring Encode() const {
        return std::to_wstring(key) + L":" + std::to_wstring(start) + L":" + std::to_wstring(use);
    }
    bool Read(const std::wstring& value) {
        wchar_t* end;
        key = wcstoull(value.c_str(), &end, 10);
        if (!key || (key & 1) || *end != L':') return false;
        start = wcstoull(end + 1, &end, 10);
        if (!start || *end != L':') return false;
        use = wcstoull(end + 1, &end, 10);
        return use >= start && value == Encode();
    }
    bool Accept(uint64_t command, DWORD from, const State& state) const {
        return key && (command & ~1ull) == key && pid && from == pid && start == state.start && state.speaks;
    }
};

void Start(HWND host);
void Stop(bool wait = true);
State Current();
void Mute(uint64_t start, bool off);

}  // namespace own::calls
