// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace own::pins {
struct Order;
}

namespace own::local_group {

struct Link {
    std::wstring path, name, id;
    bool kept = false;  // the bar has it already, on its own or in a folder, and starts it as it is
};

struct Icon {
    std::wstring kind, path, dark, light;
    int index = 0;
};

struct Group {
    std::wstring name;
    std::vector<Link> links;
    Icon icon;
};

struct Saved {
    std::wstring id, path;
};

bool IsLocal(std::wstring_view id);
bool NameAllowed(std::wstring_view name);

// Call on the COM worker. A new directory is not a pin: only the caller's pin commit publishes it.
std::optional<Saved> Create(const std::wstring& data, const Group& group);
// Only after the new pin order has been saved. No scan of earlier versions.
bool Referenced(const std::wstring& data, const std::wstring& id, const pins::Order& next);
void Retire(const std::wstring& data, const std::wstring& id);
// Only presentation may tolerate unrelated entries and a shortcut that has gone since: Windows offers to delete one
// whose program it cannot find. File ownership still needs an exact version.
std::wstring Locate(const std::wstring& data, const std::wstring& id, bool display = false);
bool SafeDirectory(const std::wstring& path);
bool OwnsFile(const std::wstring& data, const std::wstring& file);
Icon ReadIcon(const std::wstring& path);
// As in App::pixels: top-down, premultiplied BGRA, or empty on failure.
std::vector<uint32_t> Picture(const std::wstring& path, int size, bool dark);

}  // namespace own::local_group
