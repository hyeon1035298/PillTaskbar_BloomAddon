// SPDX-License-Identifier: GPL-3.0-only
#include "process.h"

#include <string_view>

#include "../../host/util.h"
#include "lineage.h"

namespace own {

namespace {

// Consume the inheritance flag before the bar or guard starts any other work. An ordinary
// launch (including a command line copied from a running bar) has no inherited event.
host::Handle InheritedEvent() {
    std::wstring_view line = GetCommandLineW();
    const auto at = line.rfind(lineage::kHint);
    if (at == line.npos) return {};
    line.remove_prefix(at + ARRAYSIZE(lineage::kHint) - 1);
    if (line.empty() || line.size() > 10 || line.find_first_not_of(L"0123456789") != line.npos) return {};
    const auto value = wcstoull(line.data(), nullptr, 10);
    if (!value || value > MAXDWORD) return {};
    HANDLE event = HANDLE(UINT_PTR(value));
    DWORD flags = 0;
    if (!GetHandleInformation(event, &flags) || !(flags & HANDLE_FLAG_INHERIT) ||
        !SetHandleInformation(event, HANDLE_FLAG_INHERIT, 0))
        return {};
    return host::Handle(event);
}

const auto g_event = InheritedEvent();

}  // namespace

HANDLE StartKeeper(const std::wstring& path, const std::wstring& arguments) {
    if (HANDLE child = lineage::Start(g_event.get(), path, arguments)) return child;
    return StartProgram(path, arguments);  // recovery remains available without proof
}

std::wstring SelfPath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (n < path.size()) return path.substr(0, n);
        path.resize(path.size() * 2);
    }
}

HANDLE StartProgram(const std::wstring& path, const std::wstring& arguments, HANDLE output, HANDLE* thread) {
    std::wstring line = L"\"" + path + L"\" " + arguments;
    STARTUPINFOW start{sizeof(start)};
    if (output) {
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdOutput = output;
    }
    PROCESS_INFORMATION made{};
    if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, output != nullptr, CREATE_NO_WINDOW, nullptr,
                        nullptr, &start, &made))
        return nullptr;
    if (thread)
        *thread = made.hThread;
    else
        CloseHandle(made.hThread);
    return made.hProcess;
}

std::wstring DesktopName() {
    wchar_t name[128] = L"";
    DWORD needed;
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, name, sizeof(name), &needed);
    return name;
}

}  // namespace own
