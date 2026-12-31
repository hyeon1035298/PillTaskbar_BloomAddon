// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <optional>

namespace own {

class Pill;

// One editing session across the monitor pills, on their UI thread. Only the actual pill windows accept requests.
namespace edit {

inline constexpr wchar_t kMonitor[] = L"TaskbarMonitor";

std::optional<LRESULT> Receive(Pill& pill, UINT message, WPARAM w, LPARAM l);
void Changed(const Pill& pill);
void Leaving(Pill& pill);

}  // namespace edit
}  // namespace own
