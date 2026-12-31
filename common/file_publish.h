// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>

namespace bloom {

// Lock prefs.json with its sibling prefs.json.tmp. Open once per attempt, OPEN_ALWAYS,
// GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE, share mode 0, without truncating.
// Only the holder may read for an update, merge fields and publish. Rename the held
// handle over prefs.json, or replace from a separate staging file and close the lock.
// On refusal do not write. PillBar retries once after 100 ms and keeps unsaved axes
// for the next save and a final try at exit. A settings notification retries only if
// the last attempt could not open the lock. A pending axis yields to any different
// value saved elsewhere since the edit began.
// Pages try once without waiting. Bloom retains pending edits for its next 1 s retry.
// Bloom can hold the lock through a durable flush and three 50 ms waits for readers.
// A rename consumes the lock name. Closing alone can leave an empty or stale .tmp;
// never read it as preferences. Discard only scratch created by this attempt.
class StagedFile {
public:
    // A shared mailbox uses a fresh, caller-chosen scratch name rather than the preferences lock.
    explicit StagedFile(const std::wstring& path, const std::wstring& scratch = {}) {
        const DWORD length = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (!length) return;
        target_.resize(length);
        const DWORD count = GetFullPathNameW(path.c_str(), length, target_.data(), nullptr);
        if (!count || count >= length) return;
        target_.resize(count);
        const bool shared = !scratch.empty();
        file_ =
            CreateFileW(shared ? scratch.c_str() : (target_ + L".tmp").c_str(),
                        GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE, 0, nullptr, shared ? CREATE_NEW : OPEN_ALWAYS,
                        FILE_FLAG_OPEN_REPARSE_POINT | (shared ? 0 : FILE_FLAG_WRITE_THROUGH), nullptr);
        if (file_ == INVALID_HANDLE_VALUE) return;
        const bool created = shared || GetLastError() != ERROR_ALREADY_EXISTS;
        // A leftover link must never turn a scratch write into an edit of another file.
        BY_HANDLE_FILE_INFORMATION info{};
        const bool inspected = GetFileInformationByHandle(file_, &info);
        if (!inspected || info.nNumberOfLinks != 1 || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            const DWORD error = inspected ? ERROR_CANT_ACCESS_FILE : GetLastError();
            CloseHandle(file_);
            file_ = INVALID_HANDLE_VALUE;
            SetLastError(error);
            return;
        }
        discard_ = created;
    }
    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    ~StagedFile() {
        if (!*this) return;
        if (discard_) {
            FILE_DISPOSITION_INFO discard{TRUE};
            SetFileInformationByHandle(file_, FileDispositionInfo, &discard, sizeof(discard));
        }
        CloseHandle(file_);
    }

    explicit operator bool() const { return file_ != INVALID_HANDLE_VALUE; }
    const std::wstring& Target() const { return target_; }

    bool Write(std::string_view bytes, BY_HANDLE_FILE_INFORMATION* identity = nullptr) {
        DWORD written = 0;
        return WriteFile(file_, bytes.data(), DWORD(bytes.size()), &written, nullptr) && written == bytes.size() &&
               SetEndOfFile(file_) && (!identity || GetFileInformationByHandle(file_, identity));
    }
    bool Rename(bool replace) {
        const auto length = DWORD(target_.size() * sizeof(wchar_t));
        const DWORD size = sizeof(FILE_RENAME_INFO) + length;
        auto buffer = std::make_unique<unsigned char[]>(size);
        auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.get());
        rename->ReplaceIfExists = replace;
        rename->FileNameLength = length;
        std::copy(target_.begin(), target_.end(), rename->FileName);
        if (!SetFileInformationByHandle(file_, FileRenameInfo, rename, size)) return false;
        discard_ = false;
        return true;
    }

private:
    std::wstring target_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    bool discard_ = false;
};

}  // namespace bloom
