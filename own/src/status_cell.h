// SPDX-License-Identifier: GPL-3.0-only
// Bloom's window for presses on the taskbar (docs/addon-protocol.md, 10): the injected pill asks it the same way.
#pragma once

#include <windows.h>

namespace own::status_cell {

// What is asked for, as COPYDATASTRUCT's dwData.
enum class Word : ULONG_PTR { kSystem = 1, kPlayer = 2 };

// `on`: the property Bloom's window has while the feature is on. False where Bloom does not run, has it off or does not
// take it at once. For the thread that has the press: the right to the front is given on to Bloom.
bool Ask(const wchar_t* on, Word word, void* bytes = nullptr, DWORD size = 0);

// Bloom's system panel at `cells`, the network, the volume and the battery in pixels of the screen, or closes it again.
// `pressed`: GetTickCount as the button went down, by which Bloom knows a press that took the front from its panel.
// False: Windows' quick settings are to open instead.
bool Open(RECT cells, DWORD pressed);

}  // namespace own::status_cell
