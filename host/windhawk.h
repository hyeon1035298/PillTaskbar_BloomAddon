// SPDX-License-Identifier: GPL-3.0-only
//
// Keeps the add-on from running next to the Windhawk build of the same mod, which
// would hook every function twice. Reads only; never writes
// Windhawk's registry or its service.
//
// The registry alone does not load anything: Windhawk's engine does, and only while
// windhawk.exe runs. So a mod that is on in Windhawk is a conflict while windhawk.exe
// runs or its service starts by itself at boot; with the service on manual (or gone)
// and no windhawk.exe, the add-on may run, and the host stops it if windhawk.exe
// appears later.

#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "util.h"

namespace host {

struct WindhawkConflict {
    bool registryOn = false;  // the mod is on in Windhawk and Windhawk can load it
    bool loaded = false;      // explorer already has the Windhawk mod DLL
    // The mod is on in Windhawk's registry, whether or not Windhawk can load it now.
    // On without registryOn, the engine may start at any moment, and a process start
    // is nothing a wait can be put on: the host then looks by the clock.
    bool modOn = false;
    std::wstring detail;
    bool any() const { return registryOn || loaded; }
};

// Whether Windhawk's engine runs now or will at the next boot.
struct WindhawkEngine {
    bool running = false;    // a windhawk.exe process
    bool autoStart = false;  // the "windhawk" service starts at boot
};
WindhawkEngine FindWindhawkEngine();

WindhawkConflict CheckWindhawkRegistry();
// Adds the module check to a registry result.
void CheckWindhawkModules(const std::vector<std::wstring>& explorerModules, WindhawkConflict& c);
// The registry rule for given engine facts (the self-test feeds it made-up ones).
WindhawkConflict WindhawkRule(bool modOn, bool modInstalled, const WindhawkEngine& engine);

// Tells when CheckWindhawkRegistry may answer differently for what the registry holds:
// a mod installed, removed, switched on or off. Its event is set when anything changes
// under Windhawk's mods key or, while that key is not there, when the nearest key above
// it that is gains or loses a subkey (Windhawk or its first mod being installed). What
// the engine does (windhawk.exe starting, its service's start type) is not in it.
class WindhawkWatch {
public:
    WindhawkWatch() = default;
    WindhawkWatch(const WindhawkWatch&) = delete;
    WindhawkWatch& operator=(const WindhawkWatch&) = delete;
    ~WindhawkWatch();

    // Makes sure the next change sets the event: asks for it the first time and again
    // once the event was set, and leaves a request that still stands alone. Call it
    // before CheckWindhawkRegistry, so a change in between is not lost. False when
    // nothing could be watched; armed() then stays false.
    bool Arm();
    bool armed() const { return armed_; }
    HANDLE event() const { return event_.get(); }

private:
    void CloseKey();

    Handle event_;
    HKEY key_ = nullptr;  // the key the request stands on
    size_t level_ = 0;    // which one: 0 the mods key, then one key up each
    bool armed_ = false;
};

}  // namespace host
