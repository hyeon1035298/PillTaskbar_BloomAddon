// SPDX-License-Identifier: GPL-3.0-only
#include "process.h"

namespace own {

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
