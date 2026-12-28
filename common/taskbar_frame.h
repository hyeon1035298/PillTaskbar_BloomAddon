// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <cstring>
#include <span>

namespace taskbar {

// Before TaskbarHost::FrameHeight, TryLoadTaskbarFrameFromXamlExtension
// assigned controller.View() just after the controller itself. Require both
// assignments to call the same move operator on adjacent fields of the same
// object. Neither the field offset nor an instruction offset is constant.
inline unsigned LegacyFrameOffset(std::span<const uint8_t> body) {
    // The lookup is quadratic in the number of candidate moves. A much
    // larger loader than one page is not a layout we recognize.
    if (body.size() > 4096) return 0;
    auto target = [&](size_t call) {
        int32_t displacement;
        memcpy(&displacement, body.data() + call + 1, sizeof(displacement));
        return int64_t(call) + 5 + displacement;
    };
    auto assign = [&](size_t i) {
        // mov rdx, rax; lea rcx, [rdi/rsi+field]; call operator=
        return body[i] == 0x48 && body[i + 1] == 0x8B && body[i + 2] == 0xD0 && body[i + 3] == 0x48 &&
               body[i + 4] == 0x8D && (body[i + 5] == 0x4F || body[i + 5] == 0x4E) && body[i + 7] == 0xE8;
    };
    constexpr size_t kMoveSize = 12;
    unsigned result = 0;
    for (size_t i = kMoveSize; i + 9 + kMoveSize <= body.size(); ++i) {
        // lea rcx, [this+controller]; call View; move its result into frame.
        if (body[i] != 0x48 || body[i + 1] != 0x8D || body[i + 4] != 0xE8 || !assign(i + 9) ||
            body[i + 2] != body[i + 14])
            continue;
        unsigned controller = body[i + 3], frame = body[i + 15];
        if (!controller || controller % 8 || frame != controller + 8 || frame > 0x7F) continue;
        for (size_t j = 0; j + kMoveSize <= i; ++j) {
            if (assign(j) && body[j + 5] == body[i + 2] && body[j + 6] == controller &&
                target(j + 7) == target(i + 16) && target(i + 4) != target(i + 16)) {
                if (result) return 0;
                result = frame;
                break;
            }
        }
    }
    return result;
}

}  // namespace taskbar
