// SPDX-License-Identifier: GPL-3.0-only
//
// Built into the add-on's mod DLL next to the unchanged mod source. Hands the runtime
// the mod's callbacks, its setting defaults and its count of live
// objects through one C export, so the runtime never looks up compiler-specific
// (decorated) names.

#include <windows.h>

#include <winrt/base.h>  // winrt::get_module_lock: one counter for the whole DLL

#include "pill_runtime_api.h"
#include "settings_defaults.h"
#include "../common/addon_stop.h"
#include "../common/win_event_hooks.h"

BOOL Wh_ModInit();

// A mod may leave out every callback but Wh_ModInit, and may write the settings
// callback without arguments. As in Windhawk, a missing one does nothing and the old
// form means "no reload". The mod's own definitions replace these weak ones.
__attribute__((weak)) void Wh_ModAfterInit() {}
__attribute__((weak)) void Wh_ModBeforeUninit() {}
__attribute__((weak)) void Wh_ModUninit() {}
__attribute__((weak)) void Bloom_PrefsChanged() {}
__attribute__((weak)) DWORD Bloom_TaskbarChanged(DWORD) {
    return 0;
}
__attribute__((weak)) void Wh_ModSettingsChanged() {}
__attribute__((weak)) BOOL Wh_ModSettingsChanged(BOOL* bReload) {
    Wh_ModSettingsChanged();
    *bReload = FALSE;
    return TRUE;
}

namespace {

BOOL Init() {
    return Wh_ModInit();
}
void AfterInit() {
    Wh_ModAfterInit();
}
void BeforeUninit() {
    Wh_ModBeforeUninit();
}
void Uninit() {
    Wh_ModUninit();
    if (!bloom::events::Finish()) {
        Wh_Log(L"WinEvent hooks still belong to a live thread");
        bloom::stopFlags |= bloom::kStopFailed;
    }
}
DWORD StopFlags() {
    return bloom::stopFlags.load();
}
BOOL SettingsChanged(BOOL* reload) {
    return Wh_ModSettingsChanged(reload);
}
// C++/WinRT counts every delegate and implements<> object of this DLL in its module
// lock (what DllCanUnloadNow would read), IAsync* coroutines among them. Not counted:
// fire_and_forget coroutines and the thread-pool waits of resume_background,
// resume_after and resume_on_signal, which the mod finishes in Wh_ModUninit. Always 0
// for a mod without C++/WinRT.
DWORD LiveObjects() {
    return winrt::get_module_lock();
}

const PillAddonCallbacks kCallbacks = {
    sizeof(PillAddonCallbacks),
    PILL_ADDON_API_VERSION,
    WH_MOD_ID,
    WH_MOD_VERSION,
    Init,
    AfterInit,
    BeforeUninit,
    Uninit,
    SettingsChanged,
    kSettingDefaults,
    sizeof(kSettingDefaults) / sizeof(kSettingDefaults[0]),
    LiveObjects,
    Bloom_PrefsChanged,
    StopFlags,
    Bloom_TaskbarChanged,
};

}  // namespace

extern "C" __declspec(dllexport) const PillAddonCallbacks* PillAddonGetCallbacks() {
    return &kCallbacks;
}

// The static C++ runtime's terminate handler names the type of an uncaught exception
// through __cxa_demangle, and that one call links the whole Itanium demangler (some
// 160 KB of the mod DLL). This definition takes its place: it reports "not a valid
// mangled name" (-2), and the handler prints the mangled name as it is. Throwing,
// catching and unwinding do not go through it.
extern "C" char* __cxa_demangle(const char*, char*, size_t*, int* status) {
    if (status) *status = -2;
    return nullptr;
}
