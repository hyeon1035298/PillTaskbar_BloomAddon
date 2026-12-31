// SPDX-License-Identifier: GPL-3.0-only
// Link with local_group.cpp and canvas.cpp. Run on an isolated desktop with --no-launch.
// Only synthetic links are loaded. No target, taskbar, app list or pinned-list interface is opened.
#include "../src/local_group.h"

#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../src/app_identity.h"

namespace {
using namespace own::local_group;
using Microsoft::WRL::ComPtr;
int count = 0;

void Check(bool ok, int line) {
    if (!ok) {
        std::printf("failed at line %d, last error %lu\n", line, GetLastError());
        std::fflush(stdout);
        std::exit(1);
    }
    ++count;
}
#define CHECK(test) Check(bool(test), __LINE__)

std::wstring Dir(const std::wstring& parent, const std::wstring& name) {
    auto path = parent + L"\\" + name;
    CHECK(CreateDirectoryW(path.c_str(), nullptr));
    return path;
}

void Put(const std::wstring& path, const std::string& bytes) {
    auto h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    CHECK(WriteFile(h, bytes.data(), DWORD(bytes.size()), &written, nullptr) && written == bytes.size());
    CloseHandle(h);
}

std::string Wide(const std::wstring& s) {
    return {reinterpret_cast<const char*>(s.data()), s.size() * sizeof(wchar_t)};
}

// A single square DIB in an ICO. Different colours at the top and bottom also catch a flipped image.
std::string Ico(uint32_t top, uint32_t bottom) {
    constexpr int side = 16;
    BITMAPINFOHEADER info{sizeof(info), side, side * 2, 1, 32, BI_RGB};
    const DWORD length = sizeof(info) + side * side * 4 + side * 4;
    std::string bytes(22 + length, '\0');
    bytes[2] = bytes[4] = bytes[10] = 1;
    bytes[6] = bytes[7] = side;
    bytes[12] = 32;
    bytes[18] = 22;
    std::memcpy(bytes.data() + 14, &length, 4);
    std::memcpy(bytes.data() + 22, &info, sizeof(info));
    for (int i = 0; i < side * side; ++i)
        std::memcpy(bytes.data() + 22 + sizeof(info) + i * 4, i < side * side / 2 ? &bottom : &top, 4);
    return bytes;
}

ComPtr<IShellLinkW> NewLink() {
    ComPtr<IShellLinkW> link;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))));
    return link;
}

void Make(const std::wstring& file,
          const std::wstring& exe,
          const std::wstring& work,
          const std::wstring& icon,
          const std::wstring& arguments) {
    auto link = NewLink();
    ComPtr<IPersistFile> stream;
    CHECK(SUCCEEDED(link->SetPath(exe.c_str())) && SUCCEEDED(link->SetArguments(arguments.c_str())) &&
          SUCCEEDED(link->SetWorkingDirectory(work.c_str())) && SUCCEEDED(link->SetIconLocation(icon.c_str(), 0)) &&
          SUCCEEDED(link.As(&stream)) && SUCCEEDED(stream->Save(file.c_str(), TRUE)));
}

void VerifyLink(const std::wstring& copy,
                const std::wstring& exe,
                const std::wstring& work,
                const std::wstring& icon,
                const std::wstring& arguments) {
    auto link = NewLink();
    ComPtr<IPersistFile> stream;
    CHECK(SUCCEEDED(link.As(&stream)) && SUCCEEDED(stream->Load(copy.c_str(), STGM_READ)));
    wchar_t buf[1024]{};
    CHECK(link->GetPath(buf, ARRAYSIZE(buf), nullptr, SLGP_RAWPATH) == S_OK && buf == exe);
    if (icon.empty()) return;
    CHECK(SUCCEEDED(link->GetArguments(buf, ARRAYSIZE(buf))) && buf == arguments);
    CHECK(SUCCEEDED(link->GetWorkingDirectory(buf, ARRAYSIZE(buf))) && buf == work);
    int index = -1;
    CHECK(SUCCEEDED(link->GetIconLocation(buf, ARRAYSIZE(buf), &index)) && buf == icon && !index);
}

void Run(const std::wstring& root) {
    using own::ReadFileText;
    const auto source = Dir(root, L"source");
    const auto data = Dir(root, L"data");
    const auto exe = source + L"\\Example.exe";
    Put(exe, "not an executable");
    const auto red = source + L"\\red.ico", blue = source + L"\\blue.ico";
    Put(red, Ico(0xFFFF0000, 0xFF00FF00));
    Put(blue, Ico(0xFF0000FF, 0xFF0000FF));
    const auto one = source + L"\\one.lnk", two = source + L"\\two.lnk";
    const std::wstring arguments = L"--profile \"\ud55c \uae00\"";
    Make(one, exe, source, red, arguments);
    Make(two, exe, source, blue, L"--other");
    const auto original = ReadFileText(one);
    const std::wstring title = L"\ud55c\uae00 \ud3f4\ub354", name = L"\uc571";
    CHECK(NameAllowed(title) && NameAllowed(std::wstring(120, L'x')) && !NameAllowed(std::wstring(121, L'x')));
    for (auto bad : {L"", L".", L"..", L".pins", L"A\\B", L"../app", L"C:app", L"x.", L"end ", L".order", L"a|b",
                     L"line\nbreak", L"b\tc", L"con.txt", L"lPt1.exe", L"NUL .txt", L"COM\u00b9", L"CONOUT$"})
        CHECK(!NameAllowed(bad));
    CHECK(!NameAllowed(std::wstring(L"a\0b", 3)));
    CHECK(!NameAllowed(std::wstring(1, wchar_t(0xD800))));
    const std::wstring prefix = L"TaskbarFolders.Local.", token(32, L'b');
    CHECK(IsLocal(prefix + token) && IsLocal(prefix + std::wstring(32, L'A')));
    CHECK(!IsLocal(prefix + token + L"x") && !IsLocal(prefix + token.substr(1)) &&
          !IsLocal(prefix + token.substr(1) + L"z") && !IsLocal(L"TaskbarFolders.Loose.Running"));
    CHECK(Locate(data, prefix + L"..\\source").empty());

    Group group{title,
                {{one, name + L".lnk", L"Example.A"},
                 {two, name, L"Example.B"},
                 {exe, L"AA.exe", exe},
                 {two, L"four", L"Example.C"},
                 {one, L"last", L""}}};
    const auto saved = Create(data, group);
    CHECK(saved && IsLocal(saved->id) &&
          saved->path == data + L"\\groups\\" + saved->id.substr(prefix.size()) + L"\\" + title);
    CHECK(Locate(data, saved->id) == saved->path);
    const auto first = saved->path + L"\\" + name + L".lnk";
    const auto second = saved->path + L"\\" + name + L" (2).lnk";
    CHECK(ReadFileText(first) == original && ReadFileText(second) == ReadFileText(two));
    VerifyLink(first, exe, source, red, arguments);
    VerifyLink(second, exe, source, blue, L"--other");
    VerifyLink(saved->path + L"\\AA.lnk", exe, {}, {}, {});
    const auto order = Wide(name + L".lnk\n" + name + L" (2).lnk\nAA.lnk\nfour.lnk\nlast.lnk\n");
    CHECK(ReadFileText(saved->path + L"\\.order") == order);
    CHECK(
        ReadFileText(saved->path + L"\\.appids") ==
        Wide(name + L".lnk\tExample.A\n" + name + L" (2).lnk\tExample.B\nAA.lnk\t" + exe + L"\nfour.lnk\tExample.C\n"));
    CHECK(own::identity::ReadNotes(saved->path).at(name + L" (2).lnk") == L"Example.B");
    CHECK(GetFileAttributesW((saved->path + L"\\.order").c_str()) & FILE_ATTRIBUTE_HIDDEN);
    CHECK(ReadIcon(saved->path).kind == L"auto");
    CHECK(Picture(saved->path, 0, false).empty() && Picture(saved->path, 513, true).empty());
    const auto tile = Picture(saved->path, 64, false);
    CHECK(tile.size() == 4096 && tile.front() == 0 && (tile[32 * 64 + 32] >> 24) == 107);
    CHECK(tile[10 * 64 + 12] == 0xFFFF0000 && tile[25 * 64 + 12] == 0xFF00FF00 && tile[10 * 64 + 42] == 0xFF0000FF &&
          tile[42 * 64 + 42] == 0xFF0000FF);
    auto changed = group;
    std::swap(changed.links[0], changed.links[1]);
    changed.name = L"Second";
    changed.links.pop_back();
    auto newer = Create(data, changed);
    CHECK(newer && saved->id != newer->id && Locate(data, newer->id) == newer->path);
    CHECK(Picture(newer->path, 64, false)[10 * 64 + 12] == 0xFF0000FF);

    changed.icon = {L"file", red};
    auto single = Create(data, changed);
    CHECK(single && ReadIcon(single->path).kind == L"file");
    auto copy = ReadIcon(single->path).path;
    CHECK(copy.starts_with(single->path + L"\\") && ReadFileText(copy) == ReadFileText(red));
    auto image = Picture(single->path, 16, true);
    CHECK(image.size() == 256 && image.front() == 0xFFFF0000 && image.back() == 0xFF00FF00);
    const auto half = source + L"\\half.ico";
    Put(half, Ico(0x80FF0000, 0x80FF0000));
    changed.icon = {L"themed", {}, half, blue};
    auto themed = Create(data, changed);
    CHECK(themed && ReadIcon(themed->path).kind == L"themed");
    const auto pair = ReadIcon(themed->path);
    CHECK(pair.dark.starts_with(themed->path) && pair.light.starts_with(themed->path));
    const auto dark = Picture(themed->path, 32, true), light = Picture(themed->path, 32, false);
    CHECK(dark.size() == 1024 && dark.front() == 0x80800000 && light.size() == 1024 && light.front() == 0xFF0000FF);

    const auto old = Dir(root, L"legacy"), pins = Dir(old, L".pins"), icons = Dir(pins, L".icons");
    const auto legacy = Dir(old, L"test");
    Put(icons + L"\\skin.dark.ico", ReadFileText(red));
    Put(icons + L"\\skin.light.ico", ReadFileText(blue));
    Make(pins + L"\\test.lnk", exe, source, icons + L"\\skin.dark.ico", L"");
    CHECK(ReadIcon(legacy).kind == L"themed");
    CHECK(Picture(legacy, 16, false).front() == 0xFF0000FF);
    const auto corrupt = source + L"\\bad.lnk";
    Put(corrupt, "invalid");
    const auto malformed = source + L"\\bad.ico";
    Put(malformed, "invalid");
    CHECK(!Create(data, {title, {}}));
    CHECK(!Create(data, {L"..", group.links}));
    for (const auto& bad : std::vector<Link>{{L"", L"name", L""},
                                             {one, L"file", L"Bad\nid"},
                                             {one, L"file", prefix + token},
                                             {one, L"..\\outside", L"id"},
                                             {exe, L".order", L"id"},
                                             {corrupt},
                                             {malformed},
                                             {source + L"\\..\\source\\Example.exe"},
                                             {exe + L":stream.exe"},
                                             {L"relative.exe"},
                                             {L"\\\\not-local\\share\\target.exe"},
                                             {L"\\\\?\\C:\\bad.exe"},
                                             {L"shell:AppsFolder\\..\\bad"},
                                             {L"shell:AppsFolder\\Test", L"X", L"Different"},
                                             {L"", L"X", L"file:bad"}})
        CHECK(!Create(data, {title, {group.links.front(), bad}}));
    // A program that is not there keeps a new shortcut out, not one that the bar has already.
    const auto dead = source + L"\\dead.lnk";
    Make(dead, source + L"\\Gone.exe", source, {}, {});
    CHECK(!Create(data, {title, {{dead}}}) && Create(data, {title, {{dead, {}, {}, true}}}));
    for (const auto& bad : std::vector<Icon>{{L"themed", {}, blue, malformed},
                                             {L"file", malformed},
                                             {L"file", one},
                                             {L"file", L"\\\\invalid\\share\\bad.ico"},
                                             {L"unknown"}})
        CHECK(!Create(data, {title, group.links, bad}));

    const auto broken = Dir(data + L"\\groups", token);
    Dir(broken, L"partial");
    CHECK(Locate(data, prefix + token).empty());
    Dir(broken, L"ambiguous");
    CHECK(Locate(data, prefix + token).empty());

    const auto redirected = Dir(root, L"redirected");
    const auto trap = Dir(root, L"trap");
    const auto junction = redirected + L"\\groups";
    if (CreateSymbolicLinkW(junction.c_str(), trap.c_str(),
                            SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        CHECK(!Create(redirected, group));
        CHECK(!Create(data, {title, {{junction + L"\\test.lnk"}}}));
        CHECK(!Create(junction, group));
        CHECK(ReadIcon(junction).kind == L"auto" && Picture(junction, 32, false).empty());
        const auto under = Dir(root, L"under");
        CHECK(CreateSymbolicLinkW((under + L"\\groups").c_str(), (data + L"\\groups").c_str(),
                                  SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE));
        CHECK(Locate(under, saved->id).empty());
        const auto alias = source + L"\\alias.lnk";
        CHECK(CreateSymbolicLinkW(alias.c_str(), one.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE));
        CHECK(!Create(data, {title, {{alias}}}));
        std::puts("reparse: passed");
    } else {
        std::printf("reparse: skipped (%lu)\n", GetLastError());
    }

    CHECK(ReadFileText(one) == original && ReadFileText(first) == original && ReadFileText(exe) == "not an executable");
    CHECK(ReadFileText(saved->path + L"\\.order") == order && Locate(data, saved->id) == saved->path);
    CHECK(GetFileAttributesW((data + L"\\standalone-pins.json").c_str()) == INVALID_FILE_ATTRIBUTES);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 || wcscmp(argv[1], L"--no-launch")) return 2;
    wchar_t desktop[128]{}, exe[MAX_PATH]{};
    DWORD needed = 0;
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof(desktop),
                                   &needed) ||
        !*desktop || !_wcsicmp(desktop, L"Default") || !GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe)) ||
        FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    const auto root =
        Dir(std::wstring(exe).substr(0, std::wstring(exe).rfind(L'\\')), L"links-" + std::to_wstring(GetTickCount64()));
    Run(root);
    CoUninitialize();
    std::printf("local group: %d checks passed\n", count);
    return 0;
}
