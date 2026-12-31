// SPDX-License-Identifier: GPL-3.0-only
#include "edit_layout.h"

#include <cmath>

#include "pill.h"

namespace own::edit {

namespace {

const wchar_t* SignId(system_signs::Kind kind) {
    using system_signs::Kind;
    switch (kind) {
        case Kind::kVolume:
            return L"tray.volume";
        case Kind::kNetwork:
            return L"tray.network";
        case Kind::kBattery:
            return L"tray.battery";
        case Kind::kLanguage:
            return L"tray.language";
        case Kind::kMicrophone:
            return L"tray.microphone";
        case Kind::kLocation:
            return L"tray.location";
        case Kind::kStudio:
            return L"tray.studio";
        case Kind::kRecall:
            return L"tray.recall";
        case Kind::kCopilot:
            return L"tray.copilot";
        case Kind::kMode:
            return L"tray.languageExtras";
        case Kind::kBell:
            return L"tray.bell";
    }
    return L"tray.other";
}

}  // namespace

void Layout::Bar(RECT bounds,
                 const std::vector<Item>& items,
                 const Shown& shown,
                 int page,
                 bool (*live)(const AppWindow&)) {
    page_ = page;
    Body(L"bar", bounds);
    for (const Item& item : items) {
        // ItemAt uses half-open floating point bounds. The first included and first excluded pixel both round up.
        const auto& b = item.box;
        const RECT r{bounds.left + LONG(std::ceil(b.x)), bounds.top + LONG(std::ceil(b.y)),
                     bounds.left + LONG(std::ceil(b.Right())), bounds.top + LONG(std::ceil(b.Bottom()))};
        switch (item.part) {
            case own::Part::kStart:
            case own::Part::kSearch:  // The Start sheet owns search.hidden.
                Part(L"start", r);
                break;
            case own::Part::kTaskView:
            case own::Part::kWidgets:
            case own::Part::kDesktop:
                break;  // Windows owns the setting.
            case own::Part::kApp: {
                const auto& button = shown.buttons[item.index];
                const App& app = button.app;
                if (running::IsRunning(app))
                    Part(L"running", r);
                else if (app.folder)
                    Part(L"folder", r, app.name);
                else if (button.pinned)
                    Part(L"app", r, app.id);
                else {
                    // A display hint or a retired window is not a pin. Never export a handle or a window title.
                    LONGLONG arrival = -1;
                    for (const auto& w : button.windows) {
                        if (!live || !w.arrival || w.app.empty() || !pins::Same(w.app, app.id) || !live(w)) continue;
                        if ((identity::DrivePath(w.app) || (w.app.starts_with(L'{') && w.app.find(L"}\\") == 37)) &&
                            !pins::Same(identity::Key(w.app), identity::Key(w.path)))
                            continue;
                        arrival = LONGLONG(w.arrival);
                        break;
                    }
                    Part(L"app", r, app.id.starts_with(L'|') ? L"" : app.id, arrival);
                }
                break;
            }
            case own::Part::kUsage:
                Part(L"usage", r);
                break;
            case own::Part::kSign:
                if (item.index >= 0)
                    Part(SignId(shown.signs[item.index].kind), r);
                else if (item.index == -1 || item.index == -2)
                    Part(!item.enabled ? L"page.disabled" : item.index == -1 ? L"page.previous" : L"page.next", r);
                break;
            case own::Part::kTray:
                switch (const auto& icon = shown.tray[item.index]; icon.widget) {
                    case Widget::kBrightness:
                        Part(L"tray.addon", r, L"brightness");
                        break;
                    case Widget::kCoffee:
                        Part(L"tray.addon", r, L"keep-awake");
                        break;
                    case Widget::kMemory:
                        Part(L"tray.addon", r, L"memory-clean");
                        break;
                    case Widget::kOther:
                        Part(L"tray.app", r, icon.tip);
                        break;
                }
                break;
            case own::Part::kTrayMore:
                Part(L"tray.more", r);
                break;
            case own::Part::kClock:
                Part(L"clock", r);
                break;
            case own::Part::kCall:
            case own::Part::kMic:
                // The editor has no setting for the active call's position.
                break;
            case own::Part::kSong:
            case own::Part::kSongKey:
                Part(L"media", r);
                break;
        }
    }
}

}  // namespace own::edit
