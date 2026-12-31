// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <functional>
#include <memory>

#include "folder_book.h"

namespace own::folder_book {

inline constexpr UINT kApply = WM_APP + 81;
inline constexpr UINT kFolderChanged = WM_APP + 82;

// The bar remains the only writer of its pin list. A file watcher and COM apartment
// exchange value snapshots with it; a posted message never carries an address.
class Bridge {
public:
    void Configure(HWND host, Options options);
    void Stop();
    ~Bridge() { Stop(); }
    bool Active() const { return bool(shared_); }
    void Show(View view);
    // Only the commit callback in Apply can retire a version, while holding the view lock.
    void Retire(const std::wstring& id);
    bool Submit(unsigned generation, Gesture gesture);
    using Commit = std::function<bool(unsigned, Change&&, const Gesture*)>;
    void Apply(const Commit& commit);

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    HANDLE thread_ = nullptr;
};

}  // namespace own::folder_book
