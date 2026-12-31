// SPDX-License-Identifier: GPL-3.0-only
#include "edit_link.h"

#include <cstddef>
#include <cstring>
#include <memory>
#include <utility>

#include "../../host/util.h"
#include "edit_layout.h"
#include "pill.h"

namespace own::edit {

namespace {

constexpr wchar_t kMapName[] = L"Local\\Bloom.TaskbarEdit.";
constexpr UINT_PTR kWatch = 0x45444954;
constexpr UINT kWatchMs = 300;
enum class Last : LPARAM { kGone = 0, kTaken = 1 };

UINT PartsMessage() {
    static const UINT message = RegisterWindowMessageW(L"PillTaskbar.EditParts");
    return message;
}

struct Shared {
    volatile LONG turn;
    UINT32 bytes;
    char text[kMapBytes - kHeaderBytes];
};
static_assert(offsetof(Shared, text) == kHeaderBytes && sizeof(Shared) == kMapBytes);

struct Session {
    Session(Pill& target, HWND window) : pill(target), owner(window) {}

    Pill& pill;
    HWND owner;
    DWORD pid = 0;
    host::Handle process, map;
    Shared* shared = nullptr;
    LONG published = 0;
    std::string told;

    ~Session() {
        if (shared) UnmapViewOfFile(shared);
    }

    bool Alive() const {
        DWORD current = 0;
        return GetWindowThreadProcessId(owner, &current) && current == pid;
    }

    bool Open() {
        if (!owner || GetAncestor(owner, GA_ROOT) != owner || !GetWindowThreadProcessId(owner, &pid) || !PartsMessage())
            return false;
        DWORD here, there;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &here) || !ProcessIdToSessionId(pid, &there) || here != there)
            return false;
        process.Reset(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        wchar_t path[MAX_PATH];
        DWORD size = ARRAYSIZE(path);
        if (!process || !QueryFullProcessImageNameW(process.get(), 0, path, &size) ||
            !host::EqualsNoCase(host::FileName(path), L"Bloom.exe"))
            return false;
        // The name comes only from the verified asking window, never from a message payload or a file.
        const auto name = kMapName + std::to_wstring(UINT_PTR(owner));
        map.Reset(OpenFileMappingW(FILE_MAP_WRITE, FALSE, name.c_str()));
        if (!map) return false;
        shared = static_cast<Shared*>(MapViewOfFile(map.get(), FILE_MAP_WRITE, 0, 0, kMapBytes));
        return shared && Alive();
    }
};

std::unique_ptr<Session> current;

void End(bool leaving = false) {
    auto old = std::move(current);
    KillTimer(old->pill.Window(), kWatch);
    if (!leaving) old->pill.Edit(View::kEnd);
}

void Notify(Last why) {
    if (current->Alive()) PostMessageW(current->owner, PartsMessage(), 0, LPARAM(why));
}

void Ask(Pill& pill, HWND owner, LPARAM what) {
    const bool same = current && current->owner == owner && &current->pill == &pill;
    if (what == LPARAM(View::kEnd)) {
        if (same) End();
        return;
    }
    if (what != LPARAM(View::kBar) && what != LPARAM(View::kIsland)) return;
    if (!same || !current->Alive()) {
        auto next = std::make_unique<Session>(pill, owner);
        if (!next->Open()) return;
        if (current) {
            if (current->owner != owner) Notify(Last::kTaken);
            End();
        }
        if (!SetTimer(pill.Window(), kWatch, kWatchMs, nullptr)) return;
        current = std::move(next);
    }
    current->told.clear();  // even an identical request needs an answer
    pill.Edit(View(what));
    Changed(pill);
}

}  // namespace

std::optional<LRESULT> Receive(Pill& pill, UINT message, WPARAM w, LPARAM l) {
    static const UINT ask = RegisterWindowMessageW(L"Bloom.TaskbarEdit");
    static const UINT previous = RegisterWindowMessageW(L"Bloom.TaskbarEdit.Previous");
    static const UINT next = RegisterWindowMessageW(L"Bloom.TaskbarEdit.Next");
    static const UINT check = RegisterWindowMessageW(L"Bloom.TaskbarEdit.Check");
    if (ask && message == ask) {
        Ask(pill, HWND(w), l);
        return 0;
    }
    if (message && (message == previous || message == next || message == check)) {
        if (!current || &current->pill != &pill || current->owner != HWND(w) || !l || current->published != l) return 0;
        // The window may have retired before the deferred redraw. Recheck the exact published page and arrivals.
        Changed(pill);
        if (!current || current->published != l || current->shared->turn != l ||
            current->shared->bytes != current->told.size() ||
            std::memcmp(current->shared->text, current->told.data(), current->told.size()) != 0)
            return 0;
        return pill.EditTarget(message == previous ? -1 : message == next ? 1 : 0);
    }
    // Even a queued tick from an ended session must not be mistaken for the pill's hide timer.
    if (message != WM_TIMER || w != kWatch) return {};
    if (current && &current->pill == &pill && !current->Alive()) End();
    return 0;
}

void Changed(const Pill& pill) {
    if (!current || &current->pill != &pill) return;
    if (!current->Alive()) return End();
    std::string text = pill.EditParts();
    if (text.empty()) {
        Notify(Last::kGone);
        return End();
    }
    if (text == current->told) return;
    Shared& out = *current->shared;
    // TaskbarLink.Read accepts a stable even turn. Also recover from an interrupted writer's odd turn.
    const LONG writing = InterlockedOr(&out.turn, 1) | 1;
    std::memcpy(out.text, text.data(), text.size());
    out.bytes = UINT32(text.size());
    // A zero wParam means the producer has gone, not a layout.
    const LONG turn = writing == -1 ? 2 : LONG(ULONG(writing) + 1);
    InterlockedExchange(&out.turn, turn);
    if (!PostMessageW(current->owner, PartsMessage(), WPARAM(turn), 0)) return End();
    current->published = turn;
    current->told = std::move(text);
}

void Leaving(Pill& pill) {
    if (!current || &current->pill != &pill) return;
    // Bloom can re-ask on the same monitor, retaining the card, its current view and its undo history.
    Notify(Last::kGone);
    End(true);
}

}  // namespace own::edit
