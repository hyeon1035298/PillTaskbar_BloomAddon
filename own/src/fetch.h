// SPDX-License-Identifier: GPL-3.0-only
// Names, programs and pictures of apps, and the order Windows' own taskbar has them in. A process that lives for a
// moment reads them: UI Automation and the shell's app folder would stay in the memory of whoever loads them.
#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace own {

// Only a complete scan of the configured root can retire an original folder's cached members.
enum class FolderMiss : DWORD { kNone, kAbsent, kRetry };

struct App {
    std::wstring id, name, path;
    std::wstring launch;           // verified shell address or file; empty for a missing app
    bool folder = false;           // the add-on's button for a folder of apps, whose path it then has
    std::wstring members;          // comparison keys of a folder or a pinned shortcut, one per line
    int size = 0;                  // of the picture, in pixels
    std::vector<uint32_t> pixels;  // premultiplied, top down
    FolderMiss folderMiss = FolderMiss::kNone;
};

namespace fetch {

inline constexpr wchar_t kProgram = L'|';  // between an ID and its program; no path has one

// Bloom's UsageIcons accepts all three formats. The request and the reply must agree on which are marks.
enum class Mark { kNone, kSvg, kBitmap };
inline Mark MarkOf(const std::wstring& file) {
    if (file.size() <= 4 || file.find(kProgram) != file.npos || file.starts_with(L"\\\\") || file.starts_with(L"//"))
        return Mark::kNone;
    const auto* ext = file.c_str() + file.size() - 4;
    if (!_wcsicmp(ext, L".svg")) return Mark::kSvg;
    if (!_wcsicmp(ext, L".png") || !_wcsicmp(ext, L".ico")) return Mark::kBitmap;
    return Mark::kNone;
}

// Only a complete enumeration by the pinned-list interface certifies membership, even for an empty list.
enum class Source : DWORD { kIncomplete, kDetails, kWindowsPins, kVisibleButtons };
using Done = std::function<void(std::vector<App>, Source)>;

// Without IDs the helper returns pins or, when unavailable, display-only taskbar buttons.
// An ID may also be a picture file. `folders`: where the add-on's folders of apps are.
int Run(int size, const std::wstring& folders, std::vector<std::wstring> ids);

// Reads Windows' taskbar on the desktop the user works on and prints how much of it was understood, without names.
int Probe();

// Starts the helper; `done` runs on a thread of its own when it has ended.
void Start(int size, const std::wstring& folders, const std::vector<std::wstring>& ids, Done done);

}  // namespace fetch
}  // namespace own
