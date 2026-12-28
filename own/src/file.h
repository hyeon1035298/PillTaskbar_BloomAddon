// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <string>

namespace own {

// A small file as it is, empty when it cannot be read. Its writer may replace it meanwhile.
inline std::string ReadFileText(const std::wstring& path) {
    constexpr LONGLONG kMost = 4 * 1024 * 1024;
    std::string text;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return text;
    LARGE_INTEGER size{};
    DWORD got = 0;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= kMost) {
        text.resize(size_t(size.QuadPart));
        if (!ReadFile(file, text.data(), DWORD(text.size()), &got, nullptr)) got = 0;
        text.resize(got);
    }
    CloseHandle(file);
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    return text;
}

}  // namespace own
