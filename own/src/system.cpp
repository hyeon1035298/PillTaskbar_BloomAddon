// SPDX-License-Identifier: GPL-3.0-only
#include "system.h"

#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <netlistmgr.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace own::system_signs {

namespace {

using Microsoft::WRL::ComPtr;

Sign Network() {
    ComPtr<INetworkListManager> list;
    VARIANT_BOOL online = VARIANT_FALSE;
    if (SUCCEEDED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&list))))
        list->IsConnectedToInternet(&online);
    return online ? Sign{Kind::kNetwork, L"\xE774", {}, L"Network, connected"}
                  : Sign{Kind::kNetwork, L"\xF384", {}, L"Network, no internet"};
}

// Only reads: the pill never changes the volume.
Sign Volume() {
    ComPtr<IMMDeviceEnumerator> all;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    float level = 0;
    BOOL mute = TRUE;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) ||
        FAILED(all->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) ||
        FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume)) ||
        FAILED(volume->GetMasterVolumeLevelScalar(&level)) || FAILED(volume->GetMute(&mute)))
        return {Kind::kVolume, L"\xE74F", {}, L"Volume, no device"};
    const int percent = int(std::lround(level * 100));
    const wchar_t* glyph = mute || !percent ? L"\xE74F"
                           : percent < 34   ? L"\xE993"
                           : percent < 67   ? L"\xE994"
                                            : L"\xE995";
    return {Kind::kVolume, glyph, {}, mute ? L"Volume, muted" : L"Volume, " + std::to_wstring(percent) + L" %"};
}

bool Battery(Sign& sign) {
    constexpr BYTE kNone = 128, kUnknown = 255;
    SYSTEM_POWER_STATUS power{};
    if (!GetSystemPowerStatus(&power) || power.BatteryFlag & kNone || power.BatteryLifePercent == kUnknown)
        return false;
    const wchar_t full = power.ACLineStatus == 1 ? L'\xEBAB' : L'\xEBA0';  // charging and not, 0 to 10
    sign = {Kind::kBattery,
            std::wstring(1, wchar_t(full + std::min(power.BatteryLifePercent / 10, 10))),
            {},
            L"Battery, " + std::to_wstring(power.BatteryLifePercent) + L" %"};
    return true;
}

Sign Language() {
    const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
    wchar_t shortName[16] = L"", name[128] = L"", locale[LOCALE_NAME_MAX_LENGTH] = L"";
    LCIDToLocaleName(MAKELCID(LOWORD(ULONG_PTR(layout)), SORT_DEFAULT), locale, ARRAYSIZE(locale), 0);
    GetLocaleInfoEx(locale, LOCALE_SISO639LANGNAME, shortName, ARRAYSIZE(shortName));
    GetLocaleInfoEx(locale, LOCALE_SLOCALIZEDDISPLAYNAME, name, ARRAYSIZE(name));
    CharUpperW(shortName);
    return {Kind::kLanguage, {}, shortName, name};
}

}  // namespace

std::vector<Sign> Read(const Options& o) {
    std::vector<Sign> signs;
    if (o.network) signs.push_back(Network());
    if (o.volume) signs.push_back(Volume());
    if (Sign battery; o.battery && Battery(battery)) signs.push_back(battery);
    if (o.language) signs.push_back(Language());
    return signs;
}

const wchar_t* Opens(Kind kind) {
    switch (kind) {
        case Kind::kNetwork:
            return L"ms-availablenetworks:";
        case Kind::kVolume:
            return L"ms-settings:sound";
        case Kind::kBattery:
            return L"ms-settings:batterysaver";
        default:
            return L"ms-settings:regionlanguage";
    }
}

}  // namespace own::system_signs
