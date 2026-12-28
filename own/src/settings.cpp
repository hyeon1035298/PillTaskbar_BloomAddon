// SPDX-License-Identifier: GPL-3.0-only
#include "settings.h"

#include <algorithm>
#include <cwctype>

#include "../../host/json.h"
#include "bloom_settings.h"
#include "file.h"

namespace own::settings {

namespace {

using host::json::Value;

constexpr wchar_t kAddon[] = L"\\addons\\pill-taskbar", kUsage[] = L"\\export\\ai-usage.json";

Value Json(const std::wstring& file) {
    Value v;
    if (!host::json::Parse(ReadFileText(file), v)) return Value::Obj();
    return v;
}

// A monitor's name in prefs.json, as the add-on makes it: hardware and instance out of its device path.
std::wstring MonitorKey(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return {};
    std::wstring id = info.szDevice;
    if (id.starts_with(L"\\\\.\\")) id = id.substr(4);
    DISPLAY_DEVICEW device{.cb = sizeof(device)};
    if (EnumDisplayDevicesW(info.szDevice, 0, &device, EDD_GET_DEVICE_INTERFACE_NAME)) {
        const std::wstring path = device.DeviceID;  // \\?\DISPLAY#<hardware>#<instance>#{class}
        const size_t a = path.find(L'#'), b = a == path.npos ? a : path.find(L'#', a + 1),
                     c = b == path.npos ? b : path.find(L'#', b + 1);
        if (b != path.npos && b > a + 1)
            id = path.substr(a + 1, b - a - 1) + L"_" + path.substr(b + 1, c == path.npos ? c : c - b - 1);
    }
    for (wchar_t& ch : id)
        if (!iswalnum(ch) && ch != L'-') ch = L'_';
    return id;
}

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

void Read(Options& o) {
    const Value v = Json(o.data + L"\\values.json");
    auto flag = [&](const wchar_t* key, bool fallback) {
        const Value& x = v.Get(key);
        return x.IsNull() ? fallback : x.type == Value::Type::Int ? x.i != 0 : x.AsBool(fallback);
    };
    auto number = [&](const wchar_t* key, int fallback, int low, int high) {
        return int(std::clamp<int64_t>(v.Get(key).AsInt(fallback), low, high));
    };
    auto word = [&](const wchar_t* key, const wchar_t* fallback) { return v.Get(key).AsString(fallback); };

    bloom::Prefs prefs;
    // A folder of its own (drills) has Bloom's file beside the add-on's; the installed add-on has it where Bloom keeps
    // it.
    if (const std::string text = ReadFileText(o.data + L"\\settings.json"); !text.empty())
        prefs = bloom::PrefsIn(text);
    else if (auto read = bloom::PrefsFile().Read())
        prefs = *read;
    bloom::SetAnimation(prefs.animation);
    o.accent = prefs.accent;

    o.edge = EdgeNamed(word(L"pill.edge", L"windows"));
    const std::wstring align = word(L"pill.align", L"center");
    o.align = align == L"left" ? Align::kStart : align == L"right" ? Align::kEnd : Align::kCenter;
    const std::wstring theme = word(L"pill.theme", L"system");
    o.dark = theme == L"dark" || (theme != L"light" && WindowsDark());
    o.style = bloom::StyleOf(std::wstring_view(word(L"pill.uiStyle", L"default")));
    o.glass = flag(L"pill.glass", true);
    o.tint = number(L"pill.tintOpacity", 50, 0, 100);
    o.corner = number(L"pill.cornerRadius", 25, 0, 30);
    if (flag(L"size.enabled", true)) {
        o.height = number(L"size.taskbarHeight", 56, 24, 600);
        o.icon = number(L"size.iconSize", 32, 8, 128);
        o.spacing = number(L"size.iconSpacing", 14, 0, 128);
    } else {
        constexpr int kWindowsHeight = 48, kWindowsIcon = 24, kWindowsSpacing = 20;
        o.height = kWindowsHeight;
        o.icon = kWindowsIcon;
        o.spacing = kWindowsSpacing;
    }
    const std::wstring start = word(L"start.mode", L"bloom");
    o.start = start == L"windows"  ? StartButton::kWindows
              : start == L"hidden" ? StartButton::kHidden
                                   : StartButton::kBloom;
    const std::wstring clock = word(L"tray.clock", L"time");
    o.clock = clock == L"hidden" ? Clock::kHidden : clock == L"timeDate" ? Clock::kTimeDate : Clock::kTime;
    o.clock12 = word(L"tray.clockFormat", L"h24") == L"h12";
    o.volume = !flag(L"tray.hideVolume", true);
    o.network = !flag(L"tray.hideNetwork", true);
    o.battery = !flag(L"tray.hideBattery", true);
    o.language = !flag(L"tray.hideLanguageBar", true);

    // The add-on keeps Windows' auto-hide on while its island is on; here the pill hides by itself then.
    o.island = flag(L"island.enabled", true) && flag(L"autohide.enabled", true);
    o.hides = o.island;
    o.revealZone = number(L"autohide.revealZone", 100, 1, 100);
    o.showDelay = number(L"autohide.showDelay", -1, -1, 5000);
    o.hideDelay = number(L"autohide.hideDelay", -1, -1, 5000);
    o.slideMs = number(L"autohide.animation", 0, 0, 2000);
    o.slides = flag(L"autohide.slide", true);
    o.staysOnFlash = flag(L"autohide.keepHiddenOnFlash", true);
    o.islandWhite = word(L"island.color", L"black") == L"white";
    o.islandClock = flag(L"island.showClock", true);
    o.islandUsage = flag(L"island.showUsage", true);
    o.islandClick = word(L"island.reveal", L"hover") == L"click";
    o.islandHeight = number(L"island.height", 35, 20, 60);
    o.islandSee = number(L"island.transparency", 0, 0, 90);
    o.islandHoverSee = number(L"island.hoverTransparency", 100, 0, 100);
    o.islandText = number(L"island.textSize", 100, 70, 130);

    o.usage = flag(L"usage.enabled", true);
    o.usageBrand = word(L"usage.logoColor", L"brand") != L"mono";
    const std::wstring shape = word(L"usage.shape", L"style");
    o.usageShape = shape == L"style"                      ? prefs.usageShape
                   : shape == L"number"                   ? bloom::UsageShape::kNumber
                   : shape == L"line" || shape == L"bar"  ? bloom::UsageShape::kLine
                   : shape == L"edge" || shape == L"ring" ? bloom::UsageShape::kEdge
                                                          : bloom::UsageShape::kRuler;
    o.usageBefore = number(L"usage.gapBefore", 14, 0, 100);
    o.usageAfter = number(L"usage.gapAfter", 14, 0, 100);
    const Value own = Json(o.data + L"\\prefs.json");
    for (const Value& id : own.Get(L"usageHidden").items) o.usageHidden.push_back(id.AsString());
    o.folders = flag(L"folders.enabled", true);
    wchar_t folders[MAX_PATH];
    const DWORD n = ExpandEnvironmentStringsW(word(L"folders.foldersPath", o.foldersPath.c_str()).c_str(), folders,
                                              ARRAYSIZE(folders));
    o.foldersPath = n && n <= ARRAYSIZE(folders) ? folders : L"";
}

Edge EdgeOn(const Options& o, HMONITOR monitor) {
    if (o.data.empty()) return o.edge;
    const Value prefs = Json(o.data + L"\\prefs.json");
    const Value& record = prefs.Get(L"taskbarEdges").Get(MonitorKey(monitor));
    // The add-on writes a record or the number itself.
    switch ((record.type == Value::Type::Object ? record.Get(L"edge") : record).AsInt(0)) {
        case 1:
            return Edge::kTop;
        case 2:
            return Edge::kBottom;
        case 3:
            return Edge::kLeft;
        case 4:
            return Edge::kRight;
        default:
            return o.edge;
    }
}

}  // namespace own::settings
