// SPDX-License-Identifier: GPL-3.0-only
// Bloom's accent colours for add-ons. Made by tools/make-accent.py from Bloom's
// src/Bloom/Ui/Theme/Palette.cs (Accents): do not edit, run the script after Bloom's accents change.
//
// Bloom keeps the accent in its settings.json ("accent": a preset key, or "custom" with "accentCustom"
// #RRGGBB, the light theme's colour). An add-on reads those two values its own way and passes them to
// ResolveAccent; with no Bloom settings it uses its own fallback or kDefaultAccent.
#pragma once

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <optional>
#include <string>

namespace bloom {

// One accent: the colour for the dark theme and the one for the light theme (0xAARRGGBB).
struct AccentPair {
    uint32_t dark, light;
    bool operator==(const AccentPair&) const = default;
};

struct AccentPreset {
    const wchar_t* key;
    AccentPair pair;
};

// Bloom's presets (설정 > 일반 > 모양 > 색), in Bloom's order.
inline constexpr AccentPreset kAccentPresets[] = {
    {L"gray", {0xFFE4E4E4, 0xFF2E2E2E}},
    {L"rose", {0xFFFF7A9E, 0xFFE04E78}},
    {L"lavender", {0xFFB49CFF, 0xFF7B5BDB}},
    {L"sky", {0xFF72B6FF, 0xFF2F72D6}},
    {L"mint", {0xFF5ED3AE, 0xFF168F6C}},
    {L"tangerine", {0xFFFF9B5E, 0xFFD9652A}},
    {L"lemon", {0xFFEDC94F, 0xFFA87C00}},
};

// Bloom's default accent, the first preset.
inline constexpr AccentPair kDefaultAccent = kAccentPresets[0].pair;

// Keys in Bloom's settings.json.
inline constexpr wchar_t kSettingsAccent[] = L"accent";
inline constexpr wchar_t kSettingsAccentCustom[] = L"accentCustom";
inline constexpr wchar_t kCustomAccentKey[] = L"custom";
inline constexpr wchar_t kSettingsSee[] = L"glassTransparency";  // a number; bloom::GlassAt takes it

// HSL in the same steps as Bloom's Hsl.From and Hsl.To (Palette.cs), so a lifted colour matches Bloom's to the byte.
inline void ToHsl(uint32_t argb, double& h, double& s, double& l) {
    double r = ((argb >> 16) & 0xFF) / 255.0, g = ((argb >> 8) & 0xFF) / 255.0, b = (argb & 0xFF) / 255.0;
    double hi = std::max({r, g, b}), lo = std::min({r, g, b}), d = hi - lo;
    l = (hi + lo) / 2;
    if (d < 1e-9) {
        h = s = 0;
        return;
    }
    s = l > 0.5 ? d / (2 - hi - lo) : d / (hi + lo);
    h = (hi == r ? (g - b) / d + (g < b ? 6 : 0) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4) * 60;
}

inline uint32_t FromHsl(double h, double s, double l) {
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q, hk = h / 360;
    auto ch = [&](double t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        return t < 1.0 / 6 ? p + (q - p) * 6 * t : t < 0.5 ? q : t < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - t) * 6 : p;
    };
    // C#'s Math.Round sends halves to the even number; std::nearbyint does too in the default rounding mode.
    auto byte = [](double v) { return uint32_t(std::nearbyint(std::clamp(v, 0.0, 1.0) * 255)); };
    if (s < 1e-9) return 0xFF000000u | byte(l) * 0x010101u;
    return 0xFF000000u | byte(ch(hk + 1.0 / 3)) << 16 | byte(ch(hk)) << 8 | byte(ch(hk - 1.0 / 3));
}

// A typed colour is the light theme's accent; the dark one is the same hue, 0.18 lighter, up to 0.86.
inline AccentPair CustomAccent(uint32_t light) {
    double h, s, l;
    ToHsl(light, h, s, l);
    return AccentPair{FromHsl(h, s, std::max(l, std::min(0.86, l + 0.18))), 0xFF000000u | light};
}

// The accent Bloom's settings name: a preset key, or "custom" with "#RRGGBB" (spaces around it and the # may be
// left out, as Bloom's Accents.TryParse allows). nullopt when the key is unknown or the custom colour does not parse.
inline std::optional<AccentPair> ResolveAccent(const std::wstring& key, const std::wstring& custom) {
    if (key == kCustomAccentKey) {
        size_t from = custom.find_first_not_of(L" \t\r\n"), to = custom.find_last_not_of(L" \t\r\n");
        std::wstring t = from == std::wstring::npos ? L"" : custom.substr(from, to - from + 1);
        if (!t.empty() && t[0] == L'#') t.erase(0, 1);
        if (t.size() != 6 || t.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos) return std::nullopt;
        return CustomAccent(uint32_t(wcstoul(t.c_str(), nullptr, 16)));
    }
    for (auto& p : kAccentPresets)
        if (key == p.key) return p.pair;
    return std::nullopt;
}

// %APPDATA%\Bloom\settings.json. The folder is asked for once; a failed answer is not kept. Needs -lshell32 -lole32 -luuid.
inline std::wstring SettingsPath() {
    static std::wstring roaming;
    if (roaming.empty()) {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path))) roaming = path;
        CoTaskMemFree(path);
        if (roaming.empty()) return {};
    }
    return roaming + L"\\Bloom\\settings.json";
}

}  // namespace bloom
