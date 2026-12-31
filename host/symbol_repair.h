// SPDX-License-Identifier: GPL-3.0-only
//
// A missing optional PDB must not block Stop, Windhawk checks or the
// process waits while the other groups are serving the taskbar.

#pragma once

#include "ported.h"
#include "symbols.h"
#include "util.h"

#include <algorithm>
#include <atomic>

namespace host {

// Read-only: the resolver may still be in DbgHelp or WinHTTP for a withheld
// group. Check its target too, but never open a table it might be writing.
inline bool RealTablesUnchanged(const SymbolReport& previous,
                                const std::vector<SymbolModule>& targets,
                                const std::wstring& dataDir,
                                const std::wstring& symbolList) {
    std::vector<std::wstring> names;
    if (!ReadSymbolList(symbolList, names) || names.empty()) return false;
    auto dir = JoinPath(dataDir, addon::kOffsetsDir);
    size_t matched = 0;
    for (const auto& target : targets) {
        auto slot = std::find_if(previous.modules.begin(), previous.modules.end(),
                                 [&](const auto& m) { return EqualsNoCase(m.module, target.name); });
        if (slot == previous.modules.end()) {
            // Older packages legitimately omit either XAML DLL. A newly
            // present, unreadable or unexpected module needs the resolver.
            if (!EqualsNoCase(target.name, L"Taskbar.View.dll") && !EqualsNoCase(target.name, L"SystemTray.dll"))
                return false;
            if (GetFileAttributesW(target.path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
            DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
            continue;
        }
        ++matched;
        const auto& m = *slot;
        CodeView cv;
        if (!ReadCodeView(target.path, cv)) {
            if (m.exit != addon::kExitOk && m.key.empty()) continue;
            return false;
        }
        if (m.key != ModuleKey(target.name, cv)) return false;
        if (!m.Ready()) continue;
        std::string bytes;
        OffsetsFile table;
        if (FileExists(JoinPath(dir, m.key + kPortedExt)) || IsQuarantined(dir, m.key) ||
            !ReadFileBytes(JoinPath(dir, m.key + L".txt"), bytes) || !ParseOffsets(bytes, table) ||
            !OffsetsMatch(table, target.name, cv, names))
            return false;
    }
    return matched == previous.modules.size();
}

class SymbolRepair {
public:
    HANDLE Thread() const { return thread_.get(); }

    bool Start(SymbolOptions options) {
        options_ = std::move(options);
        options_.idle = [this] { return !cancel_.load(); };
        options_.progress = [this](uint64_t, uint64_t) { return !cancel_.load(); };
        thread_.Reset(CreateThread(nullptr, 0, Work, this, 0, nullptr));
        return !!thread_;
    }

    // Only after the thread handle signaled. PrepareSymbols (DbgHelp) has
    // a single caller at any point, including across explorer restarts.
    SymbolReport Take() {
        thread_.Reset();
        return std::move(result_);
    }

    void Cancel() { cancel_ = true; }
    bool Stopped() const { return !thread_ || WaitForSingleObject(thread_.get(), 500) == WAIT_OBJECT_0; }

private:
    static DWORD WINAPI Work(void* context) {
        auto& job = *static_cast<SymbolRepair*>(context);
        PrepareSymbols(job.options_, &job.result_);
        return 0;
    }

    Handle thread_;
    SymbolOptions options_;
    SymbolReport result_;
    std::atomic<bool> cancel_{false};
};

}  // namespace host
