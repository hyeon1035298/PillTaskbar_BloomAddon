// SPDX-License-Identifier: GPL-3.0-only
// The mod's settings and tray surface in the standalone process. Only the UI thread changes these.
#pragma once

#include <map>
#include <pill_runtime_api.h>
#include "settings_defaults.h"

#define Wh_Log(...) ((void)0)
#include "taskbar_thread.h"

namespace bloom::widget {

inline std::wstring folder;  // immutable once an engine starts
inline std::map<std::wstring, std::wstring> values;
inline bool allowGlass = true;

inline const PillAddonDefault* Default(PCWSTR key) {
    for (auto& d : kSettingDefaults)
        if (wcscmp(d.name, key) == 0) return &d;
    return nullptr;
}

inline HWND window, strip;
inline winrt::Windows::UI::Xaml::Controls::StackPanel tray{nullptr};
inline unsigned revision;
inline void Invalidate() {
    ++revision;
}

inline std::vector<HWND> Taskbars() {
    return {strip};
}

inline auto TrayPanel(HWND) {
    return tray.as<winrt::Windows::UI::Xaml::Controls::Panel>();
}

#ifdef BLOOM_WIDGET_BRIGHTNESS
inline std::atomic<bool> screenOffRequested;
#endif

}  // namespace bloom::widget

// The keys these mods ask for are literal and their values are borrowed for the duration of the read.
inline PCWSTR Wh_GetStringSetting(PCWSTR key) {
    using namespace bloom::widget;
    if (auto i = values.find(key); i != values.end()) return i->second.c_str();
    auto d = Default(key);
    return d && d->stringValue ? d->stringValue : L"";
}
inline void Wh_FreeStringSetting(PCWSTR) {}

inline int Wh_GetIntSetting(PCWSTR key) {
    using namespace bloom::widget;
    if (!allowGlass && !wcscmp(key, L"pill.glass")) return 0;
    if (auto i = values.find(key); i != values.end()) {
        wchar_t* end;
        long number = wcstol(i->second.c_str(), &end, 10);
        if (end != i->second.c_str() && !*end) return int(number);
    }
    auto d = Default(key);
    return d ? d->intValue : 0;
}

namespace bloom::tray {
// No foreign tray to keep open or subclass. Return focus only if the island still owns it.
void HoldTaskbar(HWND bar);

inline void CheckPrefs(void (*read)()) {
    read();
}
}  // namespace bloom::tray
