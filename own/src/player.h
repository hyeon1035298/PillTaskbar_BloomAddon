// SPDX-License-Identifier: GPL-3.0-only
// Bloom's mini player, where Bloom runs and has it on.
#pragma once

namespace own::player {

// Opens it; false where Bloom is not there to do so. For the thread that has the press: the right to the front is given
// on to Bloom.
bool Open();

}  // namespace own::player
