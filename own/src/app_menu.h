// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "names.h"

namespace own::app_menu {

inline DWORD ProcessOf(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

inline bool CanRetryRename(HWND current) {
    // Losing focus can itself commit the name. Never reopen the editor over the next app.
    return ProcessOf(current) == GetCurrentProcessId();
}

inline bool KeptForeground(DWORD before, HWND current, DWORD barPid) {
    // A refused foreground request leaves the previous app in front. Only a switch elsewhere cancels the menu.
    const DWORD front = ProcessOf(current);
    return !front || front == before || front == GetCurrentProcessId() || front == barPid;
}

// Only the pill knows which group a window belongs to. The page returns a command and a one-use
// ticket for that group, never a path to execute, a handle to close or a new list of pins.
inline constexpr UINT kCommand = WM_APP + 72;
inline constexpr UINT kFolderReady = WM_APP + 73;
inline constexpr UINT kReorder = WM_APP + 79;    // low/high words: original source/destination indices
inline constexpr UINT kDrop = WM_APP + 80;       // original index, or arrival for the running folder; or kOnScreen
inline constexpr WPARAM kOnScreen = ~WPARAM(0);  // its window goes where the bar last said, the app stays in the folder
inline constexpr UINT kCurrent = WM_APP + 83;    // page strip HWND and one-use ticket; no command or path
inline constexpr UINT kOpened =
    WM_APP + 88;  // folder ticket and tick of the first published flyout; see folder_timing.h
inline constexpr UINT kCarried =
    WM_APP + 89;  // a folder_drag::Held of an app that the page holds out of its folder; answers a folder_drag::Spot
struct FolderLookup;
enum class Command : WPARAM { kOpen, kPin, kUnpin, kRestore, kClose, kUngroup, kTakeOut = 0x10000 };

enum Flag : unsigned {
    kPinned = 1,
    kPinAllowed = 2,
    kCustom = 4,
    kLaunch = 8,
    kKeyboard = 16,
    kFolderMenu = 32,
    kFolder = 64,
    kUngroupAllowed = 128
};

// Only indices into the pill's own snapshot cross back from a folder popup.
inline WPARAM TakeOut(size_t index) {
    return WPARAM(Command::kTakeOut) + index;
}

struct Folder {
    std::wstring path;
    std::vector<std::wstring> links, outside;  // eligible links in folder order; extracted names in lexical order
    bool complete = false;

    bool operator==(const Folder&) const = default;

    std::wstring Encode() const {
        std::wstring text = path;
        for (const auto& name : links) text += L"|+" + name;
        for (const auto& name : outside) text += L"|-" + name;
        return text;
    }

    bool Read(const std::wstring& text) {
        *this = {};
        auto sep = text.find(L'|');
        path = text.substr(0, sep);
        while (sep != text.npos) {
            const auto begin = sep + 1;
            sep = text.find(L'|', begin);
            auto part = text.substr(begin, sep - begin);
            if (part.size() < 2 || (part[0] != L'+' && part[0] != L'-')) return false;
            (part[0] == L'+' ? links : outside).push_back(part.substr(1));
        }
        return !path.empty() && std::is_sorted(outside.begin(), outside.end());
    }
};

// A popup may contain other files, and an eligible shortcut can disappear between reads.
// Display the pill's order, but never use a displayed slot as the identity of a shortcut.
struct FolderOrder {
    std::map<std::wstring, size_t> positions;

    void Read(const Folder& view) {
        positions.clear();
        for (size_t i = 0; i < view.links.size(); ++i) {
            auto [it, unique] = positions.emplace(view.path + L"\\" + view.links[i], i);
            if (!unique) it->second = SIZE_MAX;
        }
    }

    size_t Index(const std::wstring& path) const {
        const auto it = positions.find(path);
        return it == positions.end() ? SIZE_MAX : it->second;
    }

    WPARAM Move(const std::wstring& source, const std::wstring& target) const {
        const auto from = Index(source), to = Index(target);
        if (from == to || from > 0xffff || to > 0xffff) return 0;
        return MAKEWPARAM(from, to);
    }
};

struct Request {
    HWND pill = nullptr;
    UINT_PTR ticket = 0;
    unsigned flags = 0;
    size_t windows = 0;
    std::wstring id;
    unsigned pinGeneration = 0;  // local to the pill; not sent to the page
    DWORD pagePid = 0;           // only the pill knows which helper it started

    HWND presented = nullptr;  // set only once XAML has loaded, not when the process starts
    std::wstring launch;       // original button address, never accepted back from the page

    // A missed deadline is not a negative answer. The page can keep its last complete
    // view, but commands still need a positive identity check.
    std::optional<UINT_PTR> Query(UINT message, WPARAM about, ULONGLONG deadline = 0) const {
        constexpr UINT kReplyMs = 150;
        if (!pill || !ticket) return 0;
        // The UI takes one short answer. A worker can wait out the rest of its budget on a retry.
        for (bool retry : {false, true}) {
            const auto now = GetTickCount64();
            if (deadline && now >= deadline) break;
            const UINT left = deadline ? UINT(deadline - now) : kReplyMs;
            DWORD_PTR result = 0;
            if (SendMessageTimeoutW(pill, message, about, LPARAM(ticket),
                                    SMTO_BLOCK | SMTO_ERRORONEXIT | (retry ? 0 : SMTO_ABORTIFHUNG),
                                    retry ? left : std::min(left, kReplyMs), &result))
                return result;
            // SendMessageTimeout does not guarantee a last-error code. Only a reply can reject a live ticket.
            if (!IsWindow(pill)) return 0;
            if (!deadline) break;
        }
        return std::nullopt;
    }

    std::optional<bool> Current(HWND strip, ULONGLONG deadline = 0) const {
        if (!strip) return false;
        const auto answer = Query(kCurrent, WPARAM(strip), deadline);
        if (!answer) return std::nullopt;
        return *answer == 1;
    }

    bool Owns(HWND strip, UINT_PTR asked, unsigned generation) const {
        DWORD pid = 0;
        wchar_t name[64];
        return strip && ticket && asked == ticket && pagePid && generation == pinGeneration &&
               GetWindowThreadProcessId(strip, &pid) && pid == pagePid && GetAncestor(strip, GA_ROOT) == strip &&
               GetClassNameW(strip, name, ARRAYSIZE(name)) && !wcscmp(name, kPageClass);
    }

    std::wstring Encode() const {
        return std::to_wstring(UINT_PTR(pill)) + L"|" + std::to_wstring(ticket) + L"|" + std::to_wstring(flags) + L"|" +
               std::to_wstring(windows) + L"|" + id;
    }

    bool Read(const std::wstring& text) {
        const wchar_t* next = text.c_str();
        auto take = [&]() -> UINT_PTR {
            wchar_t* end = nullptr;
            const auto n = wcstoull(next, &end, 10);
            if (end == next || *end != L'|') return 0;
            next = end + 1;
            return n;
        };
        pill = HWND(take());
        ticket = take();
        flags = unsigned(take());
        windows = take();
        id = next;
        wchar_t name[64]{};
        return pill && ticket && !id.empty() && GetClassNameW(pill, name, ARRAYSIZE(name)) && !wcscmp(name, kPillClass);
    }
};

}  // namespace own::app_menu
