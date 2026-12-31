// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <utility>

namespace bloom::taskbar_environment {

// Only the private helper builds have a substitute shell and a guard stall message.
static inline bool SubstituteShell([[maybe_unused]] std::wstring_view image) {
#ifdef DRILL_SHELL
    return image.substr(image.rfind(L'\\') + 1) == DRILL_SHELL;
#else
    return false;
#endif
}

static inline void Stall() {
#ifdef DRILL_SHELL
    Sleep(INFINITE);
#endif
}

template <class Start>
auto Recovery(const std::wstring& args, [[maybe_unused]] Start start) {
#ifdef PILL_DRILL_CHILD
    auto child = drill::Spawn(L"DrillRecovery", args);
    return decltype(start(args))(std::exchange(child.value, nullptr));
#else
    return start(args);
#endif
}

// The optional picture path is shared by the pill and its auxiliary windows.
inline void Capture(const std::wstring& path, const auto& canvas, PCWSTR suffix = nullptr) {
    if (path.empty()) return;
    if (suffix)
        canvas.Save(path + suffix);
    else
        canvas.Save(path);
}

}  // namespace bloom::taskbar_environment
