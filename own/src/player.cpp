// SPDX-License-Identifier: GPL-3.0-only
#include "player.h"

#include "status_cell.h"

namespace own::player {

bool Open() {
    return status_cell::Ask(L"Bloom.Player", status_cell::Word::kPlayer);
}

}  // namespace own::player
