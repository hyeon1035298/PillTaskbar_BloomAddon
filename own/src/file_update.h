// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

#include "../../common/file_publish.h"

#include "../../host/util.h"

namespace own::file_update {

// Missing is the only successful read without a file. An empty or oversized file is present but damaged.
inline bool Snapshot(const std::wstring& path,
                     std::string& bytes,
                     bool& present,
                     size_t limit,
                     bool replacing = false) {
    host::Handle file(CreateFileW(path.c_str(), GENERIC_READ | (replacing ? DELETE : 0),
                                  FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file) {
        const DWORD error = GetLastError();
        present = false;
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    present = true;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size)) return false;
    if (size.QuadPart <= 0 || size.QuadPart > LONGLONG(limit)) return true;
    bytes.resize(size_t(size.QuadPart));
    DWORD got = 0;
    return ReadFile(file.get(), bytes.data(), DWORD(bytes.size()), &got, nullptr) && got == bytes.size();
}

inline bool Publish(bloom::StagedFile& stage, const std::string& bytes, const std::string& original, bool replace) {
    std::string current;
    bool present;
    return stage.Write(bytes) && Snapshot(stage.Target(), current, present, original.size(), true) &&
           present == replace && current == original && stage.Rename(replace);
}

}  // namespace own::file_update
