// SPDX-License-Identifier: GPL-3.0-only
#include "settings.h"

#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

#include "../../host/json.h"
#include "bloom_effects.h"
#include "bloom_settings.h"
#include "file.h"
#include "island_position.h"
#include "running_folder.h"

namespace own::settings {

namespace {

using host::json::Value;

// Read only on the bar thread. Keep the last whole preference set across a racing write.
bloom::PrefsFile hostPrefs;
bloom::Prefs lastPrefs;
std::wstring valuesDirectory;
Value lastValues;

constexpr wchar_t kAddon[] = L"\\addons\\pill-taskbar", kUsage[] = L"\\export\\ai-usage.json";

}  // namespace

std::wstring MonitorKey(HMONITOR monitor, std::wstring* name) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return {};
    std::wstring id = info.szDevice;
    if (id.starts_with(L"\\\\.\\")) id = id.substr(4);
    std::wstring model = id;
    DISPLAY_DEVICEW device{.cb = sizeof(device)};
    if (EnumDisplayDevicesW(info.szDevice, 0, &device, EDD_GET_DEVICE_INTERFACE_NAME)) {
        const std::wstring path = device.DeviceID;  // \\?\DISPLAY#<hardware>#<instance>#{class}
        const size_t a = path.find(L'#'), b = a == path.npos ? a : path.find(L'#', a + 1),
                     c = b == path.npos ? b : path.find(L'#', b + 1);
        if (b != path.npos && b > a + 1) {
            model = path.substr(a + 1, b - a - 1);
            id = model + L"_" + path.substr(b + 1, c == path.npos ? c : c - b - 1);
        }
    }
    for (wchar_t& ch : id)
        if (!iswalnum(ch) && ch != L'-') ch = L'_';
    if (name) {
        const RECT& r = info.rcMonitor;
        *name = model + L" " + std::to_wstring(r.right - r.left) + L"\u00D7" + std::to_wstring(r.bottom - r.top);
    }
    return id;
}

namespace {

bool WindowsDark() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return !light;
}

}  // namespace

void Locate(Options& o, std::wstring bloomLocal) {
    if (bloomLocal.empty()) {
        wchar_t local[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
        if (!n || n >= ARRAYSIZE(local)) return;
        bloomLocal = std::wstring(local) + L"\\Bloom";
    }
    o.data = bloomLocal + kAddon;
    o.usageFile = bloomLocal + kUsage;
}

bool HostChanged() {
    return hostPrefs.Changed();
}

// Windows has no value for the default (on). An unreadable preference is not permission to toggle the desktop.
bool DesktopCorner() {
    DWORD on = 0, size = sizeof(on);
    const auto result =
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                     L"TaskbarSd", RRF_RT_REG_DWORD, nullptr, &on, &size);
    return result == ERROR_FILE_NOT_FOUND || (result == ERROR_SUCCESS && on != 0);
}

void Read(Options& o) {
    Value read;
    std::string bytes;
    o.valuesUnread = !island_position::Read(o.data + L"\\values.json", read, bytes);
    if (valuesDirectory != o.data) {
        valuesDirectory = o.data;
        lastValues = {};
    }
    // A partial add-on write must not reset the work area or hold back independent Bloom preferences.
    if (!o.valuesUnread) lastValues = std::move(read);
    const auto& v = lastValues;
    auto flag = [&](defaults::Setting<bool> setting) {
        const Value& x = v.Get(setting.key);
        return x.type == Value::Type::Int ? x.i != 0 : x.AsBool(setting.value);
    };
    auto number = [&](defaults::Setting<int> setting, int low, int high) {
        return int(std::clamp<int64_t>(v.Get(setting.key).AsInt(setting.value), low, high));
    };
    auto word = [&](defaults::Setting<const wchar_t*> setting) { return v.Get(setting.key).AsString(setting.value); };

    bloom::Prefs prefs;
    if (o.roaming) {
        if (hostPrefs.Changed()) {
            if (auto read = hostPrefs.Read()) lastPrefs = *read;
        }
        prefs = lastPrefs;
    } else if (!o.data.empty()) {
        // An isolated profile must never fall through to the installed theme.
        prefs = bloom::PrefsIn(ReadFileText(o.data + L"\\settings.json"));
    }
    bloom::SetAnimation(prefs.animation);
    bloom::g_language = prefs.language;
    o.accent = prefs.accent;

    const std::wstring edge = word(defaults::pill_edge);
    o.windowsEdge = edge == L"windows";
    o.thisMonitor = flag(defaults::taskbar_thisMonitor);
    o.placeWindows = flag(defaults::taskbar_placeWindows);
    o.edge = EdgeNamed(edge);
    o.align = AlignNamed(word(defaults::pill_align));
    const std::wstring theme = word(defaults::pill_theme);
    o.dark = theme == L"dark" || (theme != L"light" && WindowsDark());
    o.style = bloom::StyleOf(std::wstring_view(word(defaults::pill_uiStyle)));
    o.glass = flag(defaults::pill_glass) && prefs.glass && bloom::SystemAllowsGlass();
    o.see = prefs.see;
    o.cards = prefs.cards;
    o.blur = number(defaults::pill_blur, 0, 30);
    o.tint = number(defaults::pill_tintOpacity, 0, 100);
    o.corner = number(defaults::pill_cornerRadius, 0, 30);
    if (flag(defaults::size_enabled)) {
        o.height = number(defaults::size_taskbarHeight, 6, 600);
        o.icon = number(defaults::size_iconSize, 8, 128);
        o.spacing = number(defaults::size_iconSpacing, 0, 128);
    } else {
        constexpr int kWindowsHeight = 48, kWindowsIcon = 24, kWindowsSpacing = 20;
        o.height = kWindowsHeight;
        o.icon = kWindowsIcon;
        o.spacing = kWindowsSpacing;
    }
    o.start = StartNamed(word(defaults::start_mode));
    o.hideSearch = flag(defaults::search_hidden);
    o.clock = ClockNamed(word(defaults::tray_clock));
    o.clock12 = word(defaults::tray_clockFormat) == L"h12";
    o.volume = !flag(defaults::tray_hideVolume);
    o.network = !flag(defaults::tray_hideNetwork);
    o.battery = !flag(defaults::tray_hideBattery);
    o.language = !flag(defaults::tray_hideLanguageBar);
    o.microphone = !flag(defaults::tray_hideMicrophone);
    o.location = !flag(defaults::tray_hideLocation);
    o.languageExtras = !flag(defaults::tray_hideLanguageExtras);
    o.studio = !flag(defaults::tray_hideStudioEffects);
    o.recall = !flag(defaults::tray_hideRecall);
    o.copilot = !flag(defaults::tray_hideCopilot);
    const std::wstring bell = word(defaults::tray_bell);
    o.bellWhenNew = bell == L"whenNew";
    o.bell = bell == L"shown" || o.bellWhenNew;

    // The add-on keeps Windows' auto-hide on while its island is on; here the pill hides by itself then.
    o.followWindowsHide = flag(defaults::autohide_enabled);
    o.island = flag(defaults::island_enabled) && o.followWindowsHide;
    o.hides = o.island;
    o.revealZone = number(defaults::autohide_revealZone, 1, 100);
    o.showDelay = number(defaults::autohide_showDelay, -1, 5000);
    o.hideDelay = number(defaults::autohide_hideDelay, -1, 5000);
    o.slideMs = number(defaults::autohide_animation, 0, 2000);
    o.slides = flag(defaults::autohide_slide);
    o.islandMorph = flag(defaults::island_morph);
    o.staysOnFlash = flag(defaults::autohide_keepHiddenOnFlash);
    o.keepHiddenForBloom = flag(defaults::autohide_keepHiddenForBloom);
    o.islandWhite = word(defaults::island_color) == L"white";
    o.islandClock = flag(defaults::island_showClock);
    o.islandUsage = flag(defaults::island_showUsage);
    o.islandMedia = flag(defaults::island_showMedia);
    o.islandMemory = flag(defaults::island_showMemory);
    o.islandCpu = flag(defaults::island_showCpu);
    o.islandClockAt = SlotNamed(word(defaults::island_clockAt));
    o.islandMediaAt = SlotNamed(word(defaults::island_mediaAt));
    o.islandUsageAt = SlotNamed(word(defaults::island_usageAt));
    o.islandMemoryAt = SlotNamed(word(defaults::island_memoryAt));
    o.islandCpuAt = SlotNamed(word(defaults::island_cpuAt));
    o.islandWidth = number(defaults::island_width, 0, 1200);
    o.islandClick = word(defaults::island_reveal) == L"click";
    o.islandHeight = number(defaults::island_height, 20, 60);
    o.islandSee = number(defaults::island_transparency, 0, 90);
    o.islandHoverSee = number(defaults::island_hoverTransparency, 0, 100);
    o.islandFont = word(defaults::island_font);
    o.islandText = number(defaults::island_textSize, 70, 130);

    o.media = flag(defaults::media_enabled);
    o.discord = flag(defaults::calls_discord);
    o.mediaWidth = number(defaults::media_maxWidth, 40, 600);
    o.gauge = prefs.gauge;
    o.usage = flag(defaults::usage_enabled);
    o.usageBrand = word(defaults::usage_logoColor) != L"mono";
    const std::wstring shape = word(defaults::usage_shape);
    o.usageShape = shape == L"style"                      ? prefs.usageShape
                   : shape == L"number"                   ? bloom::UsageShape::kNumber
                   : shape == L"line" || shape == L"bar"  ? bloom::UsageShape::kLine
                   : shape == L"edge" || shape == L"ring" ? bloom::UsageShape::kEdge
                                                          : bloom::UsageShape::kRuler;
    o.usageBefore = number(defaults::usage_gapBefore, 0, 100);
    o.usageAfter = number(defaults::usage_gapAfter, 0, 100);
    Value own;
    o.prefsUnread = !island_position::Read(o.data + L"\\prefs.json", own, bytes);
    if (!o.prefsUnread) {
        island_position::Observe(own.Get(island_position::kPositions));
        o.usageHidden.clear();
        o.islandPlaces.clear();
        o.monitorEdges.clear();
        // Bloom accepts both a record and a bare number. Keep edge overrides together with
        // the rest of the last complete preference snapshot, including during a racing write.
        for (const auto& [monitor, record] : own.Get(L"taskbarEdges").fields) {
            const auto edge = (record.type == Value::Type::Object ? record.Get(L"edge") : record).AsInt(0);
            constexpr Edge edges[] = {Edge::kTop, Edge::kBottom, Edge::kLeft, Edge::kRight};
            if (edge >= 1 && edge <= 4) o.monitorEdges[monitor] = edges[edge - 1];
        }
        for (const Value& id : own.Get(L"usageHidden").items) o.usageHidden.push_back(id.AsString());
        for (const auto& [monitor, place] : own.Get(island_position::kPositions).fields) {
            o.islandPlaces[monitor] = {island_position::Along(place.Get(L"x")),
                                       island_position::Along(place.Get(L"y"))};
        }
    }
    o.folders = flag(defaults::folders_enabled);
    o.mergeDelay = number(defaults::folders_mergeDelay, 100, 3000);
    o.autoRunning = flag(defaults::folders_autoRunning);
    o.runningName = running::Name(word(defaults::folders_runningName), prefs.language);
    wchar_t folders[MAX_PATH];
    const DWORD n = ExpandEnvironmentStringsW(word(defaults::folders_foldersPath).c_str(), folders, ARRAYSIZE(folders));
    wchar_t full[MAX_PATH];
    const DWORD length = n && n <= ARRAYSIZE(folders) ? GetFullPathNameW(folders, ARRAYSIZE(full), full, nullptr) : 0;
    if (length && length < ARRAYSIZE(full)) {
        PathRemoveBackslashW(full);
        o.foldersPath = full;
    } else {
        o.foldersPath.clear();
    }
}

Edge EdgeOn(const Options& o, HMONITOR monitor, Edge windows) {
    const Edge fallback = o.windowsEdge ? windows : o.edge;
    if (o.monitorEdges.empty()) return fallback;
    const auto it = o.monitorEdges.find(MonitorKey(monitor));
    return it == o.monitorEdges.end() ? fallback : it->second;
}

}  // namespace own::settings
