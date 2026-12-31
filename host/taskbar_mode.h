// SPDX-License-Identifier: GPL-3.0-only
//
// Which taskbar the add-on's settings ask for: "taskbar.mode" and "pill.enabled" in
// values.json. The host reads them before anything else it does for a taskbar, so that
// the injected one is never touched, prepared or downloaded for unless it was chosen.

#pragma once

#include <string>

#include "json.h"

namespace host {

enum class TaskbarMode {
    Windows,  // "windows": the pill goes into Windows' taskbar, with the stand-in where it cannot
    Own,      // "own", the default: the taskbar of its own (standin.h), nothing in explorer
    Native,   // "own" with the pill switched off: Windows' taskbar as it is, nothing in explorer
    Unknown,  // the settings cannot be read or say something else: neither may be shown
};

// host-state reasons, with phase running, of Own and Native.
constexpr wchar_t kOwnReason[] = L"own";
constexpr wchar_t kNativeReason[] = L"native";

// What parsed values say. A key that is not there is at its default.
TaskbarMode ModeIn(const json::Value& values);

// What values.json in dataDir says; without the file everything is at its default.
// offered: this add-on has the choice and Bloom started the host with --stand-in. Without
// it the settings are not looked at and the mode is Windows, as for every other add-on.
TaskbarMode ReadTaskbarMode(bool offered, const std::wstring& dataDir);

}  // namespace host
