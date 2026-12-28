// SPDX-License-Identifier: GPL-3.0-only
//
// An add-on that is only the parts of common/bloom_xaml.h and common/bloom_menu.h, for the picture host: with
// tools/parts-scenes.cpp it draws each part as it is, and tries what a picture does not show.
//
//   tools/build-panel-host.sh tools/parts.wh.cpp tools/parts-scenes.cpp build/parts
//   build/parts/panel-host.exe <pictures folder> [--scene openings]
//
// @compilerOptions -ldwmapi -lgdi32 -lole32 -loleaut32 -lruntimeobject -lshell32 -lshlwapi -luuid

// ==WindhawkModSettings==
/*
- pill:
  - uiStyle: default
  - theme: dark
  - glass: true
*/
// ==/WindhawkModSettings==

#include "bloom_menu.h"
#include "bloom_settings.h"

namespace {

const bloom::Look* g_look;
bloom::Tones g_tones;
bool g_glass;
bloom::ui::Handlers g_keep;

void ReadLook() {
    auto text = [](PCWSTR name) {
        PCWSTR value = Wh_GetStringSetting(name);
        std::wstring out = value;
        Wh_FreeStringSetting(value);
        return out;
    };
    // nothing of the page drawn before listens any more
    g_keep.clear();
    static bloom::Look at;
    bloom::PrefsFile file;
    const bloom::Prefs prefs = file.Read().value_or(bloom::Prefs{});
    const bool dark = text(L"pill.theme") == L"dark";
    at = bloom::GlassAt(bloom::LookFor(bloom::StyleOf(text(L"pill.uiStyle")), dark), prefs.see, prefs.cards);
    g_look = &at;
    g_tones = bloom::TonesFor(at, dark ? prefs.accent.dark : prefs.accent.light);
    g_glass = Wh_GetIntSetting(L"pill.glass");
}

}  // namespace
