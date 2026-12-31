// SPDX-License-Identifier: GPL-3.0-only
// The standalone window owns the mod's dispatcher. It never invokes Wh_ModInit.
#pragma once

#include "bloom_effects.h"

namespace bloom::widget {

bool ReadValues() {
    static FILETIME read{};
    std::wstring path = folder + L"\\values.json";
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
        read = {};
        if (values.empty()) return false;
        values.clear();
        return true;
    }
    if ((read.dwLowDateTime || read.dwHighDateTime) && !CompareFileTime(&read, &attr.ftLastWriteTime)) return false;
    auto text = ReadText(path, 1024 * 1024);
    if (text && !text->empty() && text->front() == 0xfeff) *text = text->substr(1);
    auto obj = ParseObject(text);
    if (!obj) return false;  // A partial write must not replace a working configuration.
    decltype(values) next;
    for (auto& d : kSettingDefaults) {
        auto v = obj->TryLookup(d.name);
        if (!v) continue;
        switch (v.ValueType()) {
            case wdj::JsonValueType::String:
                next[d.name] = v.GetString();
                break;
            case wdj::JsonValueType::Boolean:
                next[d.name] = v.GetBoolean() ? L"1" : L"0";
                break;
            case wdj::JsonValueType::Number:
                next[d.name] = std::to_wstring(int(std::clamp(v.GetNumber(), double(INT_MIN), double(INT_MAX))));
                break;
            default:
                break;
        }
    }
    read = attr.ftLastWriteTime;
    if (next == values) return false;
    values.swap(next);
    return true;
}

void RefreshSettings() {
    if (ReadValues()) {
        BOOL reload = FALSE;
        Wh_ModSettingsChanged(&reload);
    }
#ifdef BLOOM_WIDGET_BRIGHTNESS
    PollPrefs();
#elif defined(BLOOM_WIDGET_MEMORY)
    CheckPrefsChanged();
#endif
}

// The engines read the levels and the transparency switch from the same Bloom file.
void ReadGlass(bool systemChanged) {
#ifdef BLOOM_WIDGET_BRIGHTNESS
    const auto& prefs = g_bloomFile;
#else
    const auto& prefs = g_bloom;
#endif
    static bool systemGlass;
    if (systemChanged) systemGlass = SystemAllowsGlass();
    allowGlass = prefs.Glass() && systemGlass;
}

void RefreshLook(bool systemChanged) {
    bool changed = RefreshAccent();
    ReadGlass(systemChanged);
    const bool glass = Wh_GetIntSetting(L"pill.glass") != 0;
    if (glass != g_look.glass) {
        g_look.glass = glass;
        MixTones();
        changed = true;
    }
    if (changed) {
        ui::RefreshTip(glass);
#ifdef BLOOM_WIDGET_COFFEE
        RestyleCoffee();
#elif defined(BLOOM_WIDGET_BRIGHTNESS)
        PaintWidgets(true);
        if (!g_recording) RebuildPage();
#else
        for (auto& widget : g_widgets) PaintWidget(*widget, true);
        if (g_panel)
            ui::Repage(g_panel->bubble, [] {
                DrawPage(g_panel->page);
                RefreshPrograms(true);
            });
#endif
    }
    FollowTheme();
}

bool StartEngine() {
    ReadValues();
    RefreshAccent();
    ReadGlass(true);
    ui::tipLook = [](bool dark) -> const Look& { return g_looks[dark]; };
    ui::RefreshTip(Wh_GetIntSetting(L"pill.glass") != 0);
#ifdef BLOOM_WIDGET_MEMORY
    g_refreshSeconds = Clamped(L"widget.refreshSeconds", 1, 10);
#endif
    Start();
    if (!g_thread.Queue() || !g_timer || g_widgets.size() != 1) return false;
#ifndef BLOOM_WIDGET_MEMORY
    // The shell-facing strip has no neighbouring clock from which to infer a cell height.
    g_widgets.front()->fitted = true;
#endif
#ifdef BLOOM_WIDGET_BRIGHTNESS
    if (!g_flyoutWnd) return false;
    StartWorker();
    return g_workerThread != nullptr;
#elif defined(BLOOM_WIDGET_MEMORY)
    return g_rule.window && g_unloadEvent && Worker([] { CheckHelper(); });
#else
    return g_rule.window && (!g_s.on || g_awakeThread);
#endif
}

// An idle coffee session intentionally has no worker. Short-lived memory jobs are not engines.
HANDLE WorkerHandle() {
#ifdef BLOOM_WIDGET_BRIGHTNESS
    return g_workerThread;
#elif defined(BLOOM_WIDGET_COFFEE)
    return g_awakeThread;
#else
    return nullptr;
#endif
}

bool EngineReady() {
#ifdef BLOOM_WIDGET_BRIGHTNESS
    return g_workerWnd != nullptr;  // The panel can show a scan in progress.
#elif defined(BLOOM_WIDGET_COFFEE)
    return !g_s.on || g_awakeThread;
#else
    return true;
#endif
}

void Secondary() {
#ifdef BLOOM_WIDGET_COFFEE
    ToggleFromMenu();
#elif defined(BLOOM_WIDGET_MEMORY)
    SwitchMeter();
#endif
}

void BeginStop() {
#ifdef BLOOM_WIDGET_BRIGHTNESS
    // On the dispatcher already. Posting back to ourselves and waiting would deadlock.
    Undim();
#endif
    g_unloading = true;
#ifdef BLOOM_WIDGET_MEMORY
    if (g_unloadEvent) SetEvent(g_unloadEvent);
#endif
    g_thread.Finish(window, [](HWND, auto action) { action(); }, Stop);
    bloom::events::Finish();
#ifdef BLOOM_WIDGET_BRIGHTNESS
    if (HWND w = g_workerWnd) PostMessageW(w, WM_CLOSE, 0, 0);
#elif defined(BLOOM_WIDGET_COFFEE)
    StopAwakeThread();
#endif
}

bool WorkersPending() {
#ifdef BLOOM_WIDGET_MEMORY
    return g_pending.load() > 0;
#else
    HANDLE worker = WorkerHandle();
    return worker && WaitForSingleObject(worker, 0) == WAIT_TIMEOUT;
#endif
}

void FinishStop() {
#ifdef BLOOM_WIDGET_BRIGHTNESS
    StopWorker();
#elif defined(BLOOM_WIDGET_MEMORY)
    if (g_unloadEvent) CloseHandle(std::exchange(g_unloadEvent, nullptr));
#endif
}

}  // namespace bloom::widget
