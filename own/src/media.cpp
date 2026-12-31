// SPDX-License-Identifier: GPL-3.0-only
#include "media.h"

#include <objbase.h>
#include <wincodec.h>

#include <unknwn.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <utility>

namespace own::media {

namespace {

namespace wmc = winrt::Windows::Media::Control;
namespace wss = winrt::Windows::Storage::Streams;
using winrt::com_ptr;
using Manager = wmc::GlobalSystemMediaTransportControlsSessionManager;
using Session = wmc::GlobalSystemMediaTransportControlsSession;
using Status = wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

// What is to be looked at again.
constexpr uint32_t kSession = 1, kNames = 2, kPlayback = 4, kTimeline = 8;

constexpr uint64_t kMostCoverBytes = 8 << 20;
constexpr UINT kMostCoverSide = 8192;
constexpr size_t kMostLetters = 256;                        // of a title
constexpr auto kAnswer = std::chrono::seconds(4);           // a player gets this long
constexpr DWORD kAskAgainMs = 1000, kAskAtMostMs = 60'000;  // for Windows' own service
constexpr DWORD kLeaveMs = 1000;

// Shared with the handlers the player calls: whoever is last lets go of it.
struct Shared {
    HWND host = nullptr;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<bool> stop = false;
    std::atomic<uint32_t> news = 0, commands = 0;
    std::mutex gate;
    std::optional<Song> latest;

    Shared() = default;
    Shared(const Shared&) = delete;
    ~Shared() { CloseHandle(wake); }
    void Tell(std::atomic<uint32_t>& to, uint32_t what) {
        to |= what;
        SetEvent(wake);
    }
};
std::shared_ptr<Shared> g_shared;
HANDLE g_thread = nullptr;

// What an operation gives, or an exception once the player has taken too long.
template <class Op>
auto Wait(const Op& op) {
    if (!op) winrt::throw_hresult(E_POINTER);  // from a session on its way out
    if (op.wait_for(kAnswer) == winrt::Windows::Foundation::AsyncStatus::Started) {
        op.Cancel();
        winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return op.GetResults();
}

// A player may be gone at any moment; what it did not answer is left as it was.
template <class F>
void Try(F&& f) {
    try {
        f();
    } catch (const winrt::hresult_error&) {
    } catch (const std::bad_alloc&) {
    }
}

std::wstring Short(const winrt::hstring& text) {
    std::wstring s(text);
    if (s.size() > kMostLetters) s.resize(kMostLetters - IS_HIGH_SURROGATE(s[kMostLetters - 1]));
    return s;
}

uint64_t Hash(const uint8_t* bytes, uint32_t count) {
    uint64_t h = 14695981039346656037ull;  // FNV-1a
    for (uint32_t i = 0; i < count; i++) h = (h ^ bytes[i]) * 1099511628211ull;
    return h ? h : 1;
}

std::shared_ptr<const Cover> Decode(const wss::IBuffer& bytes) {
    com_ptr<IWICImagingFactory> wic;
    com_ptr<IWICStream> stream;
    com_ptr<IWICBitmapDecoder> decoder;
    com_ptr<IWICBitmapFrameDecode> frame;
    com_ptr<IWICBitmapScaler> scaled;
    com_ptr<IWICFormatConverter> plain;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                wic.put_void())) ||
        FAILED(wic->CreateStream(stream.put())) || FAILED(stream->InitializeFromMemory(bytes.data(), bytes.Length())) ||
        FAILED(wic->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put())) ||
        FAILED(decoder->GetFrame(0, frame.put())) || FAILED(frame->GetSize(&width, &height)) || !width || !height ||
        width > kMostCoverSide || height > kMostCoverSide)
        return nullptr;
    const UINT least = std::min(width, height);
    const UINT w = std::max(UINT(MulDiv(int(width), kCoverSide, int(least))), UINT(kCoverSide)),
               h = std::max(UINT(MulDiv(int(height), kCoverSide, int(least))), UINT(kCoverSide));
    const WICRect middle{int(w - kCoverSide) / 2, int(h - kCoverSide) / 2, kCoverSide, kCoverSide};
    auto cover = std::make_shared<Cover>();
    cover->pixels.resize(size_t(kCoverSide) * kCoverSide);
    if (FAILED(wic->CreateBitmapScaler(scaled.put())) ||
        FAILED(scaled->Initialize(frame.get(), w, h, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(plain.put())) ||
        FAILED(plain->Initialize(scaled.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom)) ||
        FAILED(plain->CopyPixels(&middle, kCoverSide * 4, UINT(cover->pixels.size() * 4),
                                 reinterpret_cast<BYTE*>(cover->pixels.data()))))
        return nullptr;
    return cover;
}

// Lives on the worker's thread alone.
class Watcher {
public:
    explicit Watcher(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}
    ~Watcher() {
        Follow(nullptr);
        if (sessions_.value) Try([&] { manager_.SessionsChanged(sessions_); });
        if (current_.value) Try([&] { manager_.CurrentSessionChanged(current_); });
    }
    Watcher(const Watcher&) = delete;

    void Run() {
        // Right after a sign-in the service may not answer yet.
        for (DWORD wait = kAskAgainMs; !shared_->stop; wait = std::min(wait * 2, kAskAtMostMs)) {
            Try([&] { manager_ = Wait(Manager::RequestAsync()); });
            if (manager_) break;
            WaitForSingleObject(shared_->wake, wait);
        }
        if (!manager_) return;
        Try([&] {
            const auto changed = [s = shared_](auto&&, auto&&) { s->Tell(s->news, kSession); };
            sessions_ = manager_.SessionsChanged(changed);
            current_ = manager_.CurrentSessionChanged(changed);
        });
        shared_->news |= kSession;
        while (!shared_->stop) {
            const uint32_t news = shared_->news.exchange(0), commands = shared_->commands.exchange(0);
            if (commands) Try([&] { Pass(commands); });
            if (news) Try([&] { Look(news); });
            if (!news && !commands) WaitForSingleObject(shared_->wake, INFINITE);
        }
    }

private:
    void Follow(const Session& next) {
        if (session_) {
            if (names_.value) Try([&] { session_.MediaPropertiesChanged(names_); });
            if (playback_.value) Try([&] { session_.PlaybackInfoChanged(playback_); });
            if (timeline_.value) Try([&] { session_.TimelinePropertiesChanged(timeline_); });
        }
        names_ = playback_ = timeline_ = {};
        session_ = next;
        title_.clear();
        artist_.clear();
        cover_ = nullptr;
        hash_ = 0;
        told_ = position_ = 0;
        if (!session_) return;
        const auto news = [s = shared_](uint32_t what) {
            return [s, what](auto&&, auto&&) { s->Tell(s->news, what); };
        };
        names_ = session_.MediaPropertiesChanged(news(kNames));
        playback_ = session_.PlaybackInfoChanged(news(kPlayback));
        timeline_ = session_.TimelinePropertiesChanged(news(kTimeline));
    }

    void Look(uint32_t news) {
        if (news & kSession)
            if (const Session now = manager_.GetCurrentSession(); now != session_) {
                Follow(now);
                news |= kNames;
            }
        Song song;
        // One that is closing has nothing to say of itself, and counts as gone.
        if (const auto info = session_ ? session_.GetPlaybackInfo() : nullptr) {
            const Status status = info.PlaybackStatus();
            song.there = status == Status::Playing || status == Status::Paused || status == Status::Changing;
            // On the way from one song to the next it goes on.
            song.playing = status == Status::Playing || (status == Status::Changing && last_.playing);
            if (const auto can = info.Controls()) {
                song.canPrevious = can.IsPreviousEnabled();
                song.canToggle =
                    can.IsPlayPauseToggleEnabled() || (song.playing ? can.IsPauseEnabled() : can.IsPlayEnabled());
                song.canNext = can.IsNextEnabled();
            }
            if (song.there) {
                const auto rate = info.PlaybackRate();
                song.place = PlaceOf(song.playing, rate && rate.Value() > 0 ? rate.Value() : 1);
            }
        }
        if (!song.there) {
            title_.clear();
            artist_.clear();
            cover_ = nullptr;
            hash_ = 0;
        } else {
            if (!last_.there || news & kNames) Try([&] { ReadNames(); });
            song.title = title_;
            song.artist = artist_;
            song.cover = cover_;
        }
        if (Known(song)) return;
        std::lock_guard held(shared_->gate);
        if (shared_->stop) return;
        if (!shared_->latest && !PostMessageW(shared_->host, kMsgSong, 0, 0)) return;
        last_ = song;
        shared_->latest = std::move(song);
    }

    // Players say again and again what is known already.
    bool Known(const Song& s) const {
        const Song& l = last_;
        return s.there == l.there && s.playing == l.playing && s.canPrevious == l.canPrevious &&
               s.canToggle == l.canToggle && s.canNext == l.canNext && s.title == l.title && s.artist == l.artist &&
               s.cover == l.cover && l.place.Tells(s.place, Now());
    }

    // The bytes are compared, not the song: a player often sends the new title with the old cover and the new cover a
    // moment later.
    void ReadNames() {
        const auto names = Wait(session_.TryGetMediaPropertiesAsync());
        if (!names) return;
        title_ = Short(names.Title());
        artist_ = Short(names.Artist());
        uint64_t hash = 0;
        std::shared_ptr<const Cover> cover;
        Try([&] {
            const auto picture = names.Thumbnail();
            const auto stream = picture ? Wait(picture.OpenReadAsync()) : nullptr;
            const uint64_t size = stream ? stream.Size() : 0;
            if (!size || size > kMostCoverBytes) return;
            const auto bytes =
                Wait(stream.ReadAsync(wss::Buffer(uint32_t(size)), uint32_t(size), wss::InputStreamOptions::None));
            if (!bytes || !bytes.Length()) return;
            hash = Hash(bytes.data(), bytes.Length());
            cover = hash == hash_ ? cover_ : Decode(bytes);
        });
        hash_ = hash;
        cover_ = std::move(cover);
    }

    // A player that is paused or goes on often says nothing new of the place: it is then where it had come to.
    bloom::SongPlace PlaceOf(bool playing, double rate) {
        constexpr int64_t kLate = 24 * 3600 * 10'000'000ll;  // said longer ago than any song lasts: not a time at all
        const auto line = session_.GetTimelineProperties();
        if (!line) return {};
        auto seconds = [](winrt::Windows::Foundation::TimeSpan t) { return std::chrono::duration<double>(t).count(); };
        const int64_t now = Now(), told = line.LastUpdatedTime().time_since_epoch().count(),
                      position = line.Position().count();
        bloom::SongPlace place{.begin = seconds(line.StartTime()), .rate = rate, .playing = playing};
        place.length = std::max(0.0, seconds(line.EndTime()) - place.begin);
        if (told == told_ && position == position_ && place.length == last_.place.length) {
            place.at = last_.place.Now(now);
            place.told = now;
        } else {
            place.at = seconds(line.Position()) - place.begin;
            place.told = told > 0 && told <= now && now - told < kLate ? told : now;
        }
        told_ = told;
        position_ = position;
        return place;
    }

    // Not waited for: the player tells what came of it.
    void Pass(uint32_t commands) {
        if (!session_) return;
        if (commands & uint32_t(Command::kPrevious)) session_.TrySkipPreviousAsync();
        if (commands & uint32_t(Command::kNext)) session_.TrySkipNextAsync();
        if (!(commands & uint32_t(Command::kToggle))) return;
        // Some players take play and pause but not the one key for both.
        const auto info = session_.GetPlaybackInfo();
        const auto can = info ? info.Controls() : nullptr;
        if (!can || can.IsPlayPauseToggleEnabled())
            session_.TryTogglePlayPauseAsync();
        else if (info.PlaybackStatus() == Status::Playing)
            session_.TryPauseAsync();
        else
            session_.TryPlayAsync();
    }

    std::shared_ptr<Shared> shared_;
    Manager manager_{nullptr};
    Session session_{nullptr};
    winrt::event_token sessions_{}, current_{}, names_{}, playback_{}, timeline_{};
    std::wstring title_, artist_;
    std::shared_ptr<const Cover> cover_;
    uint64_t hash_ = 0;                // of the cover's file
    int64_t told_ = 0, position_ = 0;  // what the player last said of the place
    Song last_;                        // as it was last sent
};

DWORD WINAPI Work(void* given) {
    std::unique_ptr<std::shared_ptr<Shared>> shared(static_cast<std::shared_ptr<Shared>*>(given));
    Try([&] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        Try([&] { Watcher(*shared).Run(); });
        winrt::uninit_apartment();
    });
    return 0;
}

}  // namespace

bool Take(Song& song) {
    if (!g_shared) return false;
    std::lock_guard held(g_shared->gate);
    if (!g_shared->latest) return false;
    song = std::move(*g_shared->latest);
    g_shared->latest.reset();
    return true;
}

void Start(HWND host) {
    if (g_thread) return;
    g_shared = std::make_shared<Shared>();
    if (!g_shared->wake) {
        g_shared.reset();
        return;
    }
    g_shared->host = host;
    auto* given = new std::shared_ptr<Shared>(g_shared);
    g_thread = CreateThread(nullptr, 0, Work, given, 0, nullptr);
    if (!g_thread) {
        delete given;
        g_shared.reset();
    }
}

void Stop(bool wait) {
    if (!g_thread) return;
    g_shared->stop = true;
    SetEvent(g_shared->wake);
    if (wait) WaitForSingleObject(g_thread, kLeaveMs);
    CloseHandle(std::exchange(g_thread, nullptr));
    g_shared = nullptr;
}

void Send(Command command) {
    if (g_shared) g_shared->Tell(g_shared->commands, uint32_t(command));
}

int64_t Now() {
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return int64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
}

}  // namespace own::media
