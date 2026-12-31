// SPDX-License-Identifier: GPL-3.0-only
// The song that plays, as Windows itself knows it (Windows.Media.Control): what it is called, its cover, its place, and
// the keys its player answers to. A thread of its own holds all of that and sleeps until the player says something new,
// so a slow player never holds up the pill, and nothing is asked for in between.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "song_place.h"

namespace own::media {

// A cover's middle square, premultiplied and top down; larger than it is ever drawn.
inline constexpr int kCoverSide = 128;
struct Cover {
    std::vector<uint32_t> pixels;
};

struct Song {
    bool there = false;  // one that plays or rests; a player that has stopped has none
    bool playing = false;
    bool canPrevious = false, canToggle = false, canNext = false;
    std::wstring title, artist;
    std::shared_ptr<const Cover> cover;  // null without one
    bloom::SongPlace place;
};

enum class Command : uint32_t { kPrevious = 1, kToggle = 2, kNext = 4 };

// A notification only. Take moves the newest snapshot to the UI on its own thread.
inline constexpr UINT kMsgSong = WM_APP + 20;
bool Take(Song& song);

void Start(HWND host);
void Stop(bool wait = true);
// To the player whose song is shown. What becomes of it comes as news.
void Send(Command command);

// The time SongPlace counts in.
int64_t Now();

}  // namespace own::media
