// SPDX-License-Identifier: GPL-3.0-only
#include "pages.h"

#include <utility>

#include "names.h"
#include "process.h"

namespace own::pages {

namespace {

std::wstring g_open;  // what the page was about that was open when the button went down

std::wstring TitleOf(Page page, const std::wstring& name) {
    return std::to_wstring(int(page)) + L" " + name;
}

}  // namespace

void Pressed() {
    wchar_t title[256] = L"";
    if (HWND page = FindWindowW(kPageClass, nullptr)) GetWindowTextW(page, title, ARRAYSIZE(title));
    g_open = title;
}

void Open(const Options& options,
          Page page,
          Edge edge,
          RECT button,
          const std::wstring& what,
          const std::wstring& name) {
    const std::wstring title = TitleOf(page, name);
    if (std::exchange(g_open, {}) == title) return;
    constexpr const wchar_t* kPages[] = {L"folder", L"folder-menu", L"app", L"usage"};
    constexpr const wchar_t* kEdges[] = {L"bottom", L"top", L"left", L"right"};
    std::wstring arguments = std::wstring(kPages[int(page)]) + L" " + kEdges[int(edge)];
    for (LONG n : {button.left, button.top, button.right, button.bottom}) arguments += L" " + std::to_wstring(n);
    arguments += L" \"" + options.data + L"\" \"" + options.usageFile + L"\" \"" + title + L"\" \"" + what + L"\"";
    const std::wstring self = SelfPath();
    // It was started by the press, so it may take the keyboard, as a page of the taskbar does.
    AllowSetForegroundWindow(ASFW_ANY);
    if (HANDLE process = StartProgram(self.substr(0, self.rfind(L'\\') + 1) + kPagesProgram, arguments))
        CloseHandle(process);
}

}  // namespace own::pages
