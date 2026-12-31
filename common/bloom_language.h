// SPDX-License-Identifier: GPL-3.0-only
// The language Bloom shows, for the words of an add-on's own windows: Korean, English, Japanese or Simplified Chinese.
//
//   bloom::g_language = bloom::LanguageOf(value);  // `value`: Bloom's settings.json, key kSettingsLanguage
//   t.FontFamily(FontFamily(bloom::FontList(L"Segoe UI")));
//
// An add-on that never sets g_language shows Korean and Bloom's pair of fonts for it.
#pragma once

#include <windows.h>

#include <atomic>
#include <string>
#include <string_view>

namespace bloom {

enum class Language { kKorean, kEnglish, kJapanese, kChinese };

inline constexpr wchar_t kSettingsLanguage[] = L"language";

// What Bloom's setting means: a language, or ("auto", or no Bloom) the one Windows is shown in, English for others.
inline Language LanguageOf(std::wstring_view setting) {
    if (setting == L"ko") return Language::kKorean;
    if (setting == L"en") return Language::kEnglish;
    if (setting == L"ja") return Language::kJapanese;
    if (setting == L"zh") return Language::kChinese;
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_KOREAN:
            return Language::kKorean;
        case LANG_JAPANESE:
            return Language::kJapanese;
        case LANG_CHINESE:
            return Language::kChinese;
        default:
            return Language::kEnglish;
    }
}

// The language shown. Any thread.
inline std::atomic<Language> g_language{Language::kKorean};

struct Phrase {
    const wchar_t *ko, *en, *ja, *zh;
};

inline const wchar_t* Say(const Phrase& words, Language language = g_language.load()) {
    switch (language) {
        case Language::kKorean:
            return words.ko;
        case Language::kJapanese:
            return words.ja;
        case Language::kChinese:
            return words.zh;
        default:
            return words.en;
    }
}

// `latin` (one font, or some separated by commas), then the font the language's own letters are in. Without the
// second, Han characters come from whichever font Windows finds first, and Malgun Gothic's stand in for Japanese and
// Chinese ones with another shape.
inline std::wstring FontList(std::wstring_view latin) {
    std::wstring list(latin);
    switch (g_language.load(std::memory_order_relaxed)) {
        case Language::kJapanese:
            return list += L", Yu Gothic UI, Malgun Gothic";
        case Language::kChinese:
            return list += L", Microsoft YaHei UI, Malgun Gothic";
        default:
            return list += L", Malgun Gothic";
    }
}

}  // namespace bloom
