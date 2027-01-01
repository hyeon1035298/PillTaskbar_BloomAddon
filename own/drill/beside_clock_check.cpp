// SPDX-License-Identifier: GPL-3.0-only
// The entries Windows keeps for tray icons, played by a registry key of this check's own.
#include "../widget/beside_clock.h"

#include <cstdio>

namespace {

int failed = 0;

void Check(bool right, const char* what) {
    if (!right) ++failed;
    std::printf("%s  %s\n", right ? "ok  " : "FAIL", what);
}

constexpr wchar_t kNew[] = L"C:\\Example\\addons\\memory-clean\\0.7.0\\BloomWidget.exe";
constexpr int kNone = -1;

struct Entries {
    HKEY key = nullptr;
    std::wstring name = L"Software\\Bloom.BesideClockCheck." + std::to_wstring(GetCurrentProcessId());

    Entries() {
        RegCreateKeyExW(HKEY_CURRENT_USER, name.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr);
    }
    ~Entries() {
        RegCloseKey(key);
        RegDeleteTreeW(HKEY_CURRENT_USER, name.c_str());
    }

    void Add(PCWSTR entry, const std::wstring& program, DWORD icon, int shown = kNone) {
        RegSetKeyValueW(key, entry, L"ExecutablePath", REG_SZ, program.c_str(), DWORD((program.size() + 1) * 2));
        RegSetKeyValueW(key, entry, L"UID", REG_DWORD, &icon, sizeof(icon));
        if (shown != kNone) RegSetKeyValueW(key, entry, L"IsPromoted", REG_DWORD, &shown, sizeof(shown));
        Sleep(20);  // The time of a key decides which copy came last.
    }

    int Shown(PCWSTR entry) {
        DWORD value = 0, size = sizeof(value);
        return RegGetValueW(key, entry, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &value, &size) ? kNone : int(value);
    }
};

}  // namespace

int main() {
    using bloom::widget::ShowBesideClock;
    {
        Entries e;
        e.Add(L"1", L"C:\\Example\\addons\\brightness\\0.5.0\\BloomWidget.exe", 1, 0);
        Check(!ShowBesideClock(e.key, kNew, 1) && e.Shown(L"1") == 0, "waits while the icon has no entry");
        e.Add(L"2", L"c:\\example\\ADDONS\\memory-clean\\0.7.0\\BloomWidget.exe", 1);
        Check(ShowBesideClock(e.key, kNew, 1) && e.Shown(L"2") == 1, "a first icon goes beside the clock");
    }
    {
        Entries e;
        e.Add(L"1", kNew, 1, 0);
        Check(ShowBesideClock(e.key, kNew, 1) && e.Shown(L"1") == 0, "an icon put away is left there");
    }
    {
        Entries e;
        e.Add(L"1", L"C:\\Example\\addons\\memory-clean\\0.5.0\\BloomWidget.exe", 1, 1);
        e.Add(L"2", L"C:\\Example\\addons\\memory-clean\\0.6.0\\BloomWidget.exe", 1, 0);
        e.Add(L"3", L"C:\\Example\\addons\\memory-clean\\0.6.1\\BloomWidget.exe", 1);
        e.Add(L"4", L"C:\\Example\\addons\\memory-clean\\0.6.1\\BloomWidget.exe", 2, 1);
        e.Add(L"5", L"C:\\Example\\addons\\memory-clean\\0.6.1\\Other.exe", 1, 1);
        e.Add(L"6", kNew, 1);
        e.Add(L"7", kNew, 2);
        Check(ShowBesideClock(e.key, kNew, 1) && e.Shown(L"6") == 0, "an update keeps it put away");
        Check(ShowBesideClock(e.key, kNew, 2) && e.Shown(L"7") == 1, "the second icon has its own choice");
        Check(e.Shown(L"3") == kNone, "older entries stay as they are");
    }
    std::printf("%d failed\n", failed);
    return failed;
}
