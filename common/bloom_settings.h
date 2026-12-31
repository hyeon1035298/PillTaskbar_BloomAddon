// SPDX-License-Identifier: GPL-3.0-only
// What an add-on takes from Bloom's own settings.json, which it only reads: the accent, the glass and the cards on it,
// the language, how much moves, and how a level and the usage of the AI accounts are shown.
//
//   bloom::PrefsFile g_file;             // on one thread
//   if (g_file.Changed())                // cheap: asks only for the file's time
//       if (auto prefs = g_file.Read())  // nothing while the file is being written; Changed says so again then
//           Take(*prefs);
//
// Without Bloom, or with a key it does not write, an add-on has what a fresh Bloom has. Needs what bloom_accent.h
// needs.
#pragma once

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

#include "bloom_accent.h"
#include "bloom_language.h"
#include "bloom_look.h"
#include "bloom_motion.h"

namespace bloom {

struct Prefs {
    AccentPair accent = kDefaultAccent;
    int see = kOwnSee;      // "glassTransparency", for GlassAt
    int cards = kOwnCards;  // "cardTransparency", for it too
    bool glass = true;      // "transparency": false where the user turned glass off in Bloom itself
    Language language = LanguageOf({});
    Animation animation = Animation::kSystem;
    UsageShape gauge = UsageShape::kLine;  // "gaugeShape", for g_gauge
    UsageShape usageShape = UsageShape::kLine;
    bool usageLeft = false;  // figures of the usage say what is left, not what is used
    bool operator==(const Prefs&) const = default;
};

namespace settings_impl {

// Calls each(key, value) for the keys of a JSON file's outermost object whose value is a word, a number or a string,
// the strings without their quotes and as they are escaped. The keys and the values asked for here are plain ASCII.
template <class F>
void EachValue(std::string_view json, F&& each) {
    constexpr std::string_view kSpace = " \t\r\n";
    int depth = 0;
    for (size_t i = 0; i < json.size(); i++) {
        char c = json[i];
        if (c == '{' || c == '[') depth++;
        if (c == '}' || c == ']') depth--;
        if (c != '"') continue;
        auto end_of = [&](size_t from) {  // the quote that ends the string after the one at `from`
            size_t end = from + 1;
            while (end < json.size() && json[end] != '"') end += json[end] == '\\' ? 2 : 1;
            return end;
        };
        size_t end = end_of(i);
        if (end >= json.size()) return;
        std::string_view key = json.substr(i + 1, end - i - 1);
        i = end;
        if (depth != 1) continue;
        size_t at = json.find_first_not_of(kSpace, end + 1);
        if (at == json.npos || json[at] != ':') continue;
        at = json.find_first_not_of(kSpace, at + 1);
        if (at == json.npos) return;
        if (json[at] == '{' || json[at] == '[') continue;
        size_t stop = json[at] == '"' ? end_of(at) : std::min(json.find_first_of(",}] \t\r\n", at), json.size());
        if (stop > json.size()) return;
        each(key, json[at] == '"' ? json.substr(at + 1, stop - at - 1) : json.substr(at, stop - at));
        i = json[at] == '"' ? stop : stop - 1;
    }
}

inline std::wstring Wide(std::string_view ascii) {
    return std::wstring(ascii.begin(), ascii.end());
}

}  // namespace settings_impl

// What a settings.json says.
inline Prefs PrefsIn(std::string_view json) {
    using settings_impl::Wide;
    Prefs out;
    std::wstring accent = kAccentPresets[0].key, custom, language;
    std::string_view gauge, usage;
    settings_impl::EachValue(json, [&](std::string_view key, std::string_view value) {
        std::wstring name = Wide(key);
        if (name == kSettingsAccent) accent = Wide(value);
        if (name == kSettingsAccentCustom) custom = Wide(value);
        if (name == kSettingsLanguage) language = Wide(value);
        if (name == kSettingsSee) {
            int see = kOwnSee;
            std::from_chars(value.data(), value.data() + value.size(), see);
            out.see = std::clamp(see, kSeeLeast, kSeeMost);
        }
        if (key == "cardTransparency") {
            int cards = kOwnCards;  // Bloom writes null for none
            if (std::from_chars(value.data(), value.data() + value.size(), cards).ec == std::errc{})
                out.cards = std::clamp(cards, 0, 100);
        }
        if (key == "transparency") out.glass = value != "off";
        if (key == "animation") out.animation = AnimationNamed(value);
        if (key == "gaugeShape") gauge = value;
        if (key == "usageShape") usage = value;
        if (key == "usageLeft") out.usageLeft = value == "true";
    });
    // A Bloom without "gaugeShape" names the ruler as the usage's own.
    if ((gauge.empty() ? usage : gauge) == "ruler") out.gauge = UsageShape::kRuler;
    out.usageShape = usage == "number" ? UsageShape::kNumber : usage == "edge" ? UsageShape::kEdge : out.gauge;
    out.accent = ResolveAccent(accent, custom).value_or(kDefaultAccent);
    out.language = LanguageOf(language);
    return out;
}

// Bloom's settings.json as it was last read. One thread at a time.
class PrefsFile {
public:
    // Whether the file was written since Read last answered, or came or went.
    bool Changed() const {
        if (!read_) return true;
        auto time = Time();
        return time && CompareFileTime(&seen_, &*time) != 0;
    }

    // What it says now, a fresh Bloom's settings when there is none; nothing while it cannot be read, as when Bloom is
    // just writing it.
    std::optional<Prefs> Read() {
        std::optional<FILETIME> time = Time();
        if (!time) return std::nullopt;
        Prefs prefs;
        if (CompareFileTime(&*time, &kNone)) {
            auto text = Bytes();
            if (!text) return std::nullopt;
            prefs = PrefsIn(*text);
        }
        seen_ = *time;
        read_ = true;
        found_ = CompareFileTime(&*time, &kNone) != 0;
        glass_ = prefs.glass;
        return prefs;
    }

    // Whether there was a file when Read last answered: without Bloom an add-on may take Windows' accent instead.
    bool Found() const { return found_; }
    bool Glass() const { return glass_; }

private:
    static constexpr FILETIME kNone{};
    FILETIME seen_{};
    bool read_ = false, found_ = false, glass_ = true;

    // When it was written, zero when there is none, nothing when Windows does not say.
    static std::optional<FILETIME> Time() {
        std::wstring path = SettingsPath();
        if (path.empty()) return std::nullopt;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return data.ftLastWriteTime;
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return kNone;
        return std::nullopt;
    }

    static std::optional<std::string> Bytes() {
        constexpr LONGLONG kLargest = 4 * 1024 * 1024;
        HANDLE file =
            CreateFileW(SettingsPath().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return std::nullopt;
        LARGE_INTEGER size{};
        std::string text;
        DWORD got = 0;
        bool read = GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= kLargest;
        if (read) {
            text.resize(size_t(size.QuadPart));
            read = ReadFile(file, text.data(), DWORD(text.size()), &got, nullptr) && got == text.size();
        }
        CloseHandle(file);
        // a file that Bloom has only begun to write ends before its last brace
        size_t last = text.find_last_not_of(" \t\r\n");
        if (!read || last == text.npos || text[last] != '}') return std::nullopt;
        return text;
    }
};

}  // namespace bloom
