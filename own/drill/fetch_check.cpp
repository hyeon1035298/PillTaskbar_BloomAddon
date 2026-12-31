// SPDX-License-Identifier: GPL-3.0-only
// Exercise the production reader and its process lifetime without enumerating a desktop.
// The child writes a fixture instead of calling the shell. No other part of the bar runs.
#include "../src/fetch.cpp"

#include <cassert>
#include <cstdlib>

#ifdef NDEBUG
#error This check needs assertions.
#endif

// Only the transport belongs in this test. Make the real lookup paths fail loudly
// rather than linking access to the taskbar, the pin store or the icon renderer.
HWND own::windows_bar::Main() {
    std::abort();
}

bool own::local_group::IsLocal(std::wstring_view) {
    std::abort();
}

bool own::local_group::OwnsFile(const std::wstring&, const std::wstring&) {
    std::abort();
}

own::App own::LocalFolder(const std::wstring&, const std::wstring&, int, bool) {
    std::abort();
}

bool own::pins::ValidId(const std::wstring&) {
    std::abort();
}

bool own::pins::Program(const std::wstring&) {
    std::abort();
}

std::vector<uint32_t> own::svg::Draw(const std::wstring&, int) {
    std::abort();
}

namespace own::fetch {
namespace {

constexpr DWORD kSide = 256;
constexpr uint32_t kInk = 0xFFB5B6B7;

int Reply(std::wstring_view which) {
    const HANDLE pipe = GetStdHandle(STD_OUTPUT_HANDLE);
    const Header end{.folder = DWORD(which == L"visible" ? Source::kVisibleButtons : Source::kWindowsPins)};
    if (which == L"short") return Write(pipe, &end, sizeof(end) / 2) ? 0 : 1;
    if (which == L"empty" || which == L"error") return Write(pipe, &end, sizeof(end)) && which == L"empty" ? 0 : 1;
    if (which != L"visible" && which != L"stall" && which != L"complete") return 2;
    const std::wstring name = std::to_wstring(GetCurrentProcessId());
    const Header row{.id = 1, .name = DWORD(name.size()), .size = kSide};
    const std::vector<uint32_t> image(kSide * kSide, kInk);
    if (!Write(pipe, &row, sizeof(row)) || !Write(pipe, L"A", sizeof(WCHAR)) ||
        !Write(pipe, name.data(), name.size() * sizeof(WCHAR)) ||
        !Write(pipe, image.data(), image.size() * sizeof(uint32_t)))
        return 1;
    if (which == L"stall") {
        if (!Write(pipe, &end, 1)) return 1;
        Sleep(2 * kFetchMs);
        return 2;
    }
    return Write(pipe, &end, sizeof(end)) ? 0 : 1;
}

void Verify() {
    std::vector<App> apps;
    assert(Receive(L"empty", apps) == Source::kWindowsPins && apps.empty());
    assert(Receive(L"error", apps) == Source::kIncomplete && apps.empty());
    assert(Receive(L"short", apps) == Source::kIncomplete && apps.empty());
    assert(Receive(L"complete", apps) == Source::kWindowsPins && apps.size() == 1);
    assert(apps.front().id == L"A" && apps.front().pixels == std::vector<uint32_t>(kSide * kSide, kInk));
    apps.clear();
    assert(Receive(L"visible", apps) == Source::kVisibleButtons && apps.size() == 1);
    apps.clear();
    const auto began = GetTickCount64();
    assert(Receive(L"stall", apps) == Source::kIncomplete && apps.size() == 1);
    const auto elapsed = GetTickCount64() - began;
    assert(elapsed >= kFetchMs - 100 && elapsed < kFetchMs + 4000);
    host::Handle child(OpenProcess(SYNCHRONIZE, FALSE, DWORD(std::stoul(apps.front().name))));
    assert(child ? WaitForSingleObject(child.get(), 2000) == WAIT_OBJECT_0 : GetLastError() == ERROR_INVALID_PARAMETER);
    std::printf("fetch: empty, error, short, large, visible, timeout and child exit passed (%llu ms)\n", elapsed);
}

}  // namespace
}  // namespace own::fetch

int wmain(int argc, wchar_t** argv) {
    if (argc == 2) return own::fetch::Reply(argv[1]);
    if (argc != 1) return 2;
    own::fetch::Verify();
}
