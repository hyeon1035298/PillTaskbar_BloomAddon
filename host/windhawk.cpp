// SPDX-License-Identifier: GPL-3.0-only

#include "windhawk.h"

#include <windows.h>

#include <tlhelp32.h>

#include "addon_protocol.h"
#include "util.h"

namespace host {

namespace {

// Windhawk's mods key (a subkey per mod id, with its Disabled value) and the keys above
// it, nearest first.
const wchar_t* const kModsKeyChain[] = {L"SOFTWARE\\Windhawk\\Engine\\Mods", L"SOFTWARE\\Windhawk\\Engine",
                                        L"SOFTWARE\\Windhawk", L"SOFTWARE"};

HKEY OpenChainKey(size_t level, REGSAM access) {
    HKEY key = nullptr;
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, kModsKeyChain[level], 0, access | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS
               ? key
               : nullptr;
}

bool ChainKeyExists(size_t level) {
    HKEY key = OpenChainKey(level, KEY_QUERY_VALUE);
    if (key) RegCloseKey(key);
    return key != nullptr;
}

}  // namespace

WindhawkEngine FindWindhawkEngine() {
    WindhawkEngine e;
    Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (snap.get() != INVALID_HANDLE_VALUE && Process32FirstW(snap.get(), &pe)) {
        do {
            if (EqualsNoCase(pe.szExeFile, L"windhawk.exe")) {
                e.running = true;
                break;
            }
        } while (Process32NextW(snap.get(), &pe));
    }
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (SC_HANDLE svc = OpenServiceW(scm, L"windhawk", SERVICE_QUERY_CONFIG)) {
            DWORD needed = 0;
            QueryServiceConfigW(svc, nullptr, 0, &needed);
            std::vector<BYTE> buffer(needed);
            auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
            if (needed && QueryServiceConfigW(svc, config, needed, &needed))
                e.autoStart = config->dwStartType <= SERVICE_AUTO_START;
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    return e;
}

WindhawkConflict WindhawkRule(bool modOn, bool modInstalled, const WindhawkEngine& engine) {
    WindhawkConflict c;
    c.modOn = modInstalled && modOn;
    if (!modInstalled) {
        c.detail = L"not installed in Windhawk";
    } else if (!modOn) {
        c.detail = L"installed in Windhawk, disabled";
    } else {
        // Only Windhawk's engine loads the mod: it runs now, or the service brings it
        // back at the next boot.
        c.registryOn = engine.running || engine.autoStart;
        c.detail = engine.running     ? L"installed in Windhawk, enabled, windhawk.exe running"
                   : engine.autoStart ? L"installed in Windhawk, enabled, its service starts at boot"
                                      : L"installed in Windhawk, enabled, but Windhawk is not running and its "
                                        L"service is not set to start by itself";
    }
    return c;
}

WindhawkConflict CheckWindhawkRegistry() {
    bool installed = false, on = false;
    for (const wchar_t* id : addon::kWindhawkMods) {
        HKEY key;
        std::wstring path = std::wstring(kModsKeyChain[0]) + L"\\" + id;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
            continue;
        DWORD disabled = 0, size = sizeof(disabled), type = 0;
        LSTATUS r = RegQueryValueExW(key, L"Disabled", nullptr, &type, (BYTE*)&disabled, &size);
        RegCloseKey(key);
        installed = true;
        // A missing value means enabled, the same as Windhawk reads it.
        on = on || !(r == ERROR_SUCCESS && type == REG_DWORD && disabled != 0);
    }
    return WindhawkRule(on, installed, on ? FindWindhawkEngine() : WindhawkEngine{});
}

WindhawkWatch::~WindhawkWatch() {
    CloseKey();
}

void WindhawkWatch::CloseKey() {
    if (key_) RegCloseKey(key_);
    key_ = nullptr;
    armed_ = false;
}

bool WindhawkWatch::Arm() {
    if (!event_) event_.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event_) return false;
    // The request made last time still stands.
    if (armed_ && WaitForSingleObject(event_.get(), 0) != WAIT_OBJECT_0) return true;
    armed_ = false;
    ResetEvent(event_.get());
    // More than one round only when a key is made or removed while this runs.
    for (int round = 0; round < 8; round++) {
        if (!key_) {
            size_t level = 0;
            while (level < ARRAYSIZE(kModsKeyChain) && !(key_ = OpenChainKey(level, KEY_NOTIFY))) level++;
            if (!key_) return false;
            level_ = level;
        } else if (level_ > 0 && ChainKeyExists(level_ - 1)) {
            // A key nearer the mods is there now: that one from here on. Closing a key
            // sets the event when a request stood on it.
            CloseKey();
            ResetEvent(event_.get());
            continue;
        }
        // The mods key with all below it (a value or a subkey, any depth). A key above it
        // only for a subkey made or removed, so that what other programs write under
        // SOFTWARE wakes no one.
        bool mods = level_ == 0;
        DWORD filter = REG_NOTIFY_CHANGE_NAME | (mods ? REG_NOTIFY_CHANGE_LAST_SET : 0);
        if (RegNotifyChangeKeyValue(key_, mods, filter, event_.get(), TRUE) != ERROR_SUCCESS) {
            CloseKey();  // the key was removed: the nearest one that is left
            continue;
        }
        // A key made below this one between the open and the request went unseen.
        if (level_ == 0 || !ChainKeyExists(level_ - 1)) {
            armed_ = true;
            return true;
        }
    }
    CloseKey();
    return false;
}

void CheckWindhawkModules(const std::vector<std::wstring>& explorerModules, WindhawkConflict& c) {
    for (auto& p : explorerModules) {
        for (const wchar_t* id : addon::kWindhawkMods) {
            if (StartsWithNoCase(FileName(p), std::wstring(id) + L"_")) {
                c.loaded = true;
                c.detail += L"; explorer has " + FileName(p);
                return;
            }
        }
    }
}

}  // namespace host
