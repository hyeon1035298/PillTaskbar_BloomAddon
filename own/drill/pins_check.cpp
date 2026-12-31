// SPDX-License-Identifier: GPL-3.0-only
// Standalone: link pins.cpp, host/json.cpp and host/util.cpp with -municode.
// Pass a new scratch directory. Never open a pre-existing fixture or a profile.
#include "../src/pins.h"

#include <barrier>
#include <cassert>
#include <thread>

#include "../../host/util.h"

#ifdef NDEBUG
#error This check needs assertions.
#endif

int wmain(int argc, wchar_t** argv) {
    using namespace own::pins;
    if (argc != 2 || !CreateDirectoryW(argv[1], nullptr)) return 2;
    const std::wstring dir = argv[1], file = host::JoinPath(dir, L"standalone-pins.json");
    Store store;
    auto order = store.Read(dir);
    assert(store.Status() == Source::kMissing && store.Editable() && !order.custom);
    Store alsoMissing;
    alsoMissing.Read(dir);
    order.Seed({L"Drill.A", L"Drill.B", L"Drill.C"});
    assert(order.Change(Action::kMove, L"Drill.A", L"Drill.C") && store.Save(dir, order));
    Store restarted;
    const auto saved = restarted.Read(dir);
    assert(saved.custom && saved.pinned == 3 && saved.Find(L"Drill.A") == 2);
    auto read = [&] {
        std::string bytes;
        assert(host::ReadFileBytes(file, bytes));
        return bytes;
    };
    const auto original = read();
    assert(!alsoMissing.Save(dir, Order{}) && read() == original);
    host::Handle lock(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    assert(lock);
    assert(!store.Read(dir).custom && store.Status() == Source::kUnavailable);
    assert(!restarted.Save(dir, Order{}));  // locked after the last successful read
    lock.Reset();
    assert(!store.Save(dir, Order{}) && read() == original);  // no replay of a fallback edit
    assert(store.Read(dir).items == saved.items && store.Editable());

    assert(store.Save(dir, Order{}));
    assert(!store.Read(dir).custom && store.Status() == Source::kWindows);
    Order empty;
    empty.custom = true;
    assert(store.Save(dir, empty));
    const auto zero = store.Read(dir);
    assert(store.Status() == Source::kCustom && zero.custom && zero.pinned == 0);

    auto damaged = [&](const std::string& bytes) {
        assert(host::WriteFileAtomic(file, bytes));
        const auto recovered = store.Read(dir);
        assert(store.Status() == Source::kDamaged && !store.Editable());
        assert(!store.Save(dir, order) && !store.Save(dir, Order{}) && read() == bytes);
        return recovered;
    };
    assert(!damaged("").custom);
    assert(!damaged("{").custom);
    assert(!damaged(R"({"version":2,"pins":[]})").custom);
    assert(!damaged(R"({"version":1,"pins":[{"id":"A"}],"pins":[]})").custom);
    assert(!damaged(R"({"version":1,"windows":true,"pins":[]})").custom);
    assert(!damaged(R"({"version":1,"pins":[{"id":"\ud800"}]})").custom);
    assert(!damaged("{\"version\":1,\"pins\":[{\"id\":\"\xff\"}]}").custom);
    assert(!damaged(R"({"version":1,"pins":[{"id":"--bad"}]})").custom);
    const auto mixed = damaged(R"({"version":1,"pins":[{"id":"A"},null,{"id":"--bad"},{"id":"B"}]})");
    assert(mixed.custom && mixed.pinned == 2 && mixed.Find(L"A") == 0 && mixed.Find(L"B") == 1);
    const auto duplicate = damaged(R"({"version":1,"pins":[{"id":"C:/A.exe"},{"id":"c:\\a.exe"}]})");
    assert(duplicate.pinned == 1 && duplicate.items.front().id == L"C:\\A.exe");
    const auto badPath = damaged(R"({"version":1,"pins":[{"id":"A","path":"--bad"}]})");
    assert(badPath.pinned == 1 && badPath.items.front().path.empty());

    assert(host::WriteFileAtomic(file, R"({"version":1,"pins":[{"id":"A:B","path":"C:\\App.lnk"}]})"));
    assert(store.Read(dir).pinned == 1 && store.Editable());
    assert(host::WriteFileAtomic(file, original));
    assert(store.Read(dir).items == saved.items);
    assert(host::WriteFileAtomic(file, "{"));
    assert(!store.Save(dir, order) && read() == "{");  // damaged after loading

    // Two independent snapshots race to publish different lists. The filesystem, not the spelling
    // of the parent directory, determines whether the writers are competing.
    const auto race = host::JoinPath(dir, L"PinRace"), alias = host::JoinPath(dir, L"pINrACE");
    assert(CreateDirectoryW(race.c_str(), nullptr) && GetFileAttributesW(alias.c_str()) != INVALID_FILE_ATTRIBUTES);
    for (auto source : {Source::kMissing, Source::kCustom}) {
        Store left, right;
        auto a = left.Read(race), b = right.Read(alias);
        assert(left.Status() == source && right.Status() == source);
        a.items.push_back({L"Drill.Left" + std::to_wstring(a.pinned)});
        b.items.push_back({L"Drill.Right" + std::to_wstring(b.pinned)});
        assert(a.Change(Action::kPin, a.items.back().id) && b.Change(Action::kPin, b.items.back().id));
        std::barrier start(2);
        bool first = false;
        std::thread writer([&] {
            start.arrive_and_wait();
            first = left.Save(race, a);
        });
        start.arrive_and_wait();
        const bool second = right.Save(alias, b);
        writer.join();
        assert(first != second);
        assert((first ? right : left).Status() == Source::kUnavailable);
        assert(store.Read(race).items == (first ? a : b).items && store.Status() == Source::kCustom);
    }
    const auto published = host::JoinPath(race, L"standalone-pins.json");
    assert(MoveFileW(published.c_str(), (published + L".saved").c_str()));
    assert(!store.Save(race, Order{}) && store.Status() == Source::kUnavailable);
    assert(GetFileAttributesW(published.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND);
    return 0;
}
