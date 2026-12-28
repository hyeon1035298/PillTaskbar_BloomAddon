// SPDX-License-Identifier: GPL-3.0-only
//
// A made-up song and a made-up call for the picture host's scenes (panel-scenes.cpp, popup-scenes.cpp): the state the
// mod draws them from, with a cover and an icon of its own.
#pragma once

#include <winrt/Windows.Storage.Streams.h>

namespace {
namespace mock {

// A square of `side` pixels, premultiplied: a disc of `disc` on the slope from `from` to `to`, its corners cut `round`
// round.
std::vector<uint32_t> Square(int side, uint32_t from, uint32_t to, uint32_t disc, double round) {
    std::vector<uint32_t> pixels(size_t(side) * side);
    const double half = side / 2.0, corner = side * round;
    for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
            double px = x + 0.5 - half, py = y + 0.5 - half;
            double qx = std::abs(px) - half + corner, qy = std::abs(py) - half + corner;
            double out = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - corner;
            double cover = std::clamp(0.5 - out, 0.0, 1.0), slope = double(x + y) / (2 * side);
            double on = std::clamp(0.5 - (std::hypot(px, py) - side * 0.24), 0.0, 1.0);
            uint32_t pixel = uint32_t(std::lround(cover * 255)) << 24;
            for (int shift : {0, 8, 16}) {
                double a = from >> shift & 0xFF, b = to >> shift & 0xFF, c = disc >> shift & 0xFF;
                double under = a + (b - a) * slope;
                pixel |= uint32_t(std::lround((under + (c - under) * on) * cover)) << shift;
            }
            pixels[size_t(y) * side + x] = pixel;
        }
    }
    return pixels;
}

// The picture as a .bmp in memory, as a player hands over its cover.
winrt::Windows::Storage::Streams::IRandomAccessStream AsFile(std::vector<uint32_t> const& pixels, int side) {
    namespace wss = winrt::Windows::Storage::Streams;
    const DWORD bytes = DWORD(pixels.size() * 4);
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{sizeof(info), side, -side, 1, 32, BI_RGB, bytes};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + bytes;
    wss::InMemoryRandomAccessStream stream;
    wss::DataWriter writer(stream);
    auto put = [&](void const* data, size_t size) {
        auto* at = static_cast<uint8_t const*>(data);
        writer.WriteBytes({at, at + size});
    };
    put(&file, sizeof(file));
    put(&info, sizeof(info));
    put(pixels.data(), bytes);
    auto stored = writer.StoreAsync();
    while (stored.Status() == winrt::Windows::Foundation::AsyncStatus::Started) Sleep(1);
    writer.DetachStream();
    stream.Seek(0);
    return stream;
}

struct SongPlan {
    bool playing = true, whole = true;  // whole: the player takes shuffle, repeat and a new place
    bool cover = true;
    PCWSTR title = L"Paper Lanterns", artist = L"The Quiet Harbor";
};

void Song(SongPlan const& plan = {}) {
    auto& now = media::g_now;
    now = {};
    now.visible = true;
    now.app = L"Player.exe";
    now.title = plan.title;
    now.artist = plan.artist;
    now.playing = plan.playing;
    now.canPrevious = now.canToggle = now.canNext = true;
    now.canSeek = plan.whole;
    if (plan.whole) now.shuffle = true, now.repeat = media::Repeat::kAll;
    now.place = {.length = 218, .at = 83, .told = core::FileTimeNow(), .playing = false};
    if (plan.cover) {
        constexpr int kCover = 328;
        now.art = AsFile(Square(kCover, 0x2C3E63, 0xE58A6B, 0xF3D9B1, 0), kCover);
        now.ground = std::make_shared<const bloom::ground::Pixels>(
            bloom::ground::Song(Square(bloom::ground::kSide, 0x2C3E63, 0xE58A6B, 0xF3D9B1, 0)));
    }
    song_window::g_heard = {{std::wstring(now.app), L"Player"},
                            64,
                            {{L"a", L"Speakers (USB Audio)", false, true},
                             {L"b", L"Headphones (Wireless)", true, false},
                             {L"c", L"Display (HDMI)", false, false}}};
    song_window::g_player = true;
}

void Call(bool muted) {
    constexpr int64_t kSecond = 10'000'000;
    auto& now = call::g_shown;
    now = {};
    now.call =
        bloom::call::Call{.program = L"C:\\Apps\\Discord.exe", .start = uint64_t(core::FileTimeNow() - 756 * kSecond)};
    now.speaks = now.sounds = true;
    now.muted = muted;
    now.spoken = L"m";
    now.heard = L"b";
    call::g_devices[0] = {{L"m", L"Microphone (USB Audio)", false, true}, {L"n", L"Headset (Wireless)", true, false}};
    call::g_devices[1] = song_window::g_heard.devices;
    call::g_icons.clear();
    // at every size it may be asked for
    for (int size = 16; size <= 160; size++)
        call::g_icons.push_back({now.call->program, size, Square(size, 0x5B66D6, 0x5B66D6, 0xF1F2F8, 0.24)});
}

}  // namespace mock
}  // namespace
