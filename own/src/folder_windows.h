// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "pins.h"
#include "windows_list.h"

namespace own::folder_windows {

inline constexpr wchar_t kRunning[] = L"<loose>";
inline constexpr wchar_t kRunningId[] = L"TaskbarFolders.Loose.Running";
inline constexpr std::wstring_view kFolderId = L"TaskbarFolders.";
inline constexpr std::wstring_view kRunningPrefix = L"TaskbarFolders.Loose.";

inline bool HasPrefix(std::wstring_view text, std::wstring_view prefix) {
    return text.size() >= prefix.size() && !_wcsnicmp(text.data(), prefix.data(), prefix.size());
}

// A page can ask only about its own folder. Zero asks for the revision; a window asks for its arrival
// number and whether that very app may be pinned. No pointers or paths cross the process boundary here.
inline constexpr UINT kQuery = WM_APP + 74;
inline constexpr UINT_PTR kPinnable = 1;

// The windows a folder opens with. The bar has just looked at all of them, so the page's first view needs neither a
// second look nor a question about each. The revision tells the page that a later view is due, as for any change.
struct Listed {
    HWND window;
    UINT_PTR status;  // as kQuery answers for this window
    std::wstring app, path;
};

struct FirstView {
    UINT_PTR revision = 0;
    std::vector<Listed> windows;

    // Empty when a name could not cross a quoted command line. The page then looks for itself.
    std::wstring Encode() const {
        std::wstring text;
        for (const auto& w : windows) {
            if ((w.app + w.path).find_first_of(L"|\"") != std::wstring::npos) return {};
            text += std::to_wstring(UINT_PTR(w.window)) + L"|" + std::to_wstring(w.status) + L"|" + w.app + L"|" +
                    w.path + L"|";
        }
        // Last, so that no path's backslash can escape the closing quote.
        return text + std::to_wstring(revision);
    }

    bool Read(const std::wstring& text) {
        *this = {};
        std::vector<std::wstring> parts(1);
        for (wchar_t c : text) {
            if (c == L'|')
                parts.emplace_back();
            else
                parts.back() += c;
        }
        constexpr size_t kParts = 4;
        if (parts.size() % kParts != 1) return false;
        for (size_t i = 0; i + 1 < parts.size(); i += kParts)
            windows.push_back({HWND(wcstoull(parts[i].c_str(), nullptr, 10)),
                               UINT_PTR(wcstoull(parts[i + 1].c_str(), nullptr, 10)), std::move(parts[i + 2]),
                               std::move(parts[i + 3])});
        revision = wcstoull(parts.back().c_str(), nullptr, 10);
        return revision != 0;
    }
};

struct Member {
    HWND window;
    DWORD process;
    UINT_PTR arrival;
    bool canPin;
    bool operator==(const Member&) const = default;

    UINT_PTR Status() const { return arrival * 2 + canPin; }
};

struct View {
    UINT_PTR revision = 0;
    std::vector<Member> members;

    void Update(std::vector<Member> next) {
        if (revision && next == members) return;
        members = std::move(next);
        ++revision;
    }

    UINT_PTR Query(HWND window, DWORD process) const {
        if (!window) return revision;
        for (const auto& member : members)
            if (member.window == window && process && member.process == process) return member.Status();
        return 0;
    }
};

// Handle order, a change of foreground and a redraw of an icon are not starts. A new process using a
// recycled handle or a window that changed its app identity must not inherit a menu selection.
class Arrivals {
public:
    void Forget(HWND window) { previous_.extract(window); }

    void Mark(std::vector<AppWindow>& windows) {
        std::map<HWND, Seen> current;
        for (auto& w : windows) {
            const auto it = previous_.find(w.handle);
            const bool same = it != previous_.end() && it->second.process == w.process &&
                              pins::Same(it->second.app, w.app) && pins::Same(it->second.path, w.path);
            w.arrival = same ? it->second.arrival : ++last_;
            current.emplace(w.handle, Seen{w.process, w.app, w.path, w.arrival});
        }
        previous_ = std::move(current);
    }

private:
    struct Seen {
        DWORD process;
        std::wstring app, path;
        UINT_PTR arrival;
    };
    std::map<HWND, Seen> previous_;
    UINT_PTR last_ = 0;
};

}  // namespace own::folder_windows
