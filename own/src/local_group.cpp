// SPDX-License-Identifier: GPL-3.0-only
#include "local_group.h"

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cstring>
#include <set>

#include "../../host/util.h"
#include "canvas.h"
#include "shortcut_identity.h"

namespace own::local_group {
namespace {
using Microsoft::WRL::ComPtr;
using Pixels = std::vector<uint32_t>;
using Names = std::set<std::wstring, pins::Less>;
constexpr std::wstring_view kPrefix = L"TaskbarFolders.Local.", kApps = L"shell:AppsFolder\\";
constexpr size_t kMostBytes = 4 << 20, kMostLinks = 512;
constexpr DWORD kRedirected = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE;

bool Same(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() &&
           CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}

bool Starts(std::wstring_view s, std::wstring_view prefix) {
    return Same(s.substr(0, prefix.size()), prefix);
}

bool Ends(std::wstring_view s, std::wstring_view suffix) {
    return s.size() >= suffix.size() && Same(s.substr(s.size() - suffix.size()), suffix);
}

bool Text(std::wstring_view s, size_t limit) {
    return !s.empty() && s.size() <= limit && std::none_of(s.begin(), s.end(), [](wchar_t c) { return c < 32; }) &&
           WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
}

// Win32 recognises devices even with an extension, a space before the extension or a superscript port number.
bool Component(std::wstring_view s) {
    if (!Text(s, 255) || s.back() == L'.' || s.back() == L' ' || s.find_first_of(L"\\/:*?\"<>|") != s.npos)
        return false;
    auto stem = s.substr(0, s.find(L'.'));
    while (stem.ends_with(L' ')) stem.remove_suffix(1);
    for (auto device : {L"CON", L"NUL", L"AUX", L"PRN", L"CONIN$", L"CONOUT$"})
        if (Same(stem, device)) return false;
    return !(stem.size() == 4 && (Starts(stem, L"COM") || Starts(stem, L"LPT")) &&
             std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").contains(stem.back()));
}

bool LocalPath(const std::wstring& path) {
    if (!identity::DrivePath(path) || path.size() >= MAX_PATH || path.contains(L'/')) return false;
    for (size_t start = 3; start < path.size();) {
        const auto end = path.find(L'\\', start);
        if (!Component(std::wstring_view(path).substr(start, end - start))) return false;
        if (end == path.npos) break;
        start = end + 1;
    }
    return !path.ends_with(L'\\') && GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_FIXED;
}

std::wstring Native(std::wstring path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    return path;
}

std::wstring Parent(const std::wstring& path) {
    return path.substr(0, path.rfind(L'\\'));
}

// Walk from the drive down, not through a junction to its destination. Keep every component open
// without delete sharing until the last read or creation under it.
struct Locked {
    std::vector<host::Handle> held;

    bool Open(const std::wstring& path, bool directory = true) {
        if (!LocalPath(path)) return false;
        for (size_t end = 2; end < path.size();) {
            end = std::min(path.find(L'\\', end + 1), path.size());
            const bool dir = directory || end < path.size();
            host::Handle h(CreateFileW(path.substr(0, end).c_str(), dir ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                                       dir ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                       nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if (!h || !GetFileInformationByHandle(h.get(), &info) || (info.dwFileAttributes & kRedirected) ||
                bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != dir)
                return false;
            held.push_back(std::move(h));
        }
        return true;
    }
};

std::string Read(const std::wstring& path) {
    Locked lock;
    if (!lock.Open(path, false)) return {};
    HANDLE h = lock.held.back().get();
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > LONGLONG(kMostBytes)) return {};
    std::string bytes(size_t(size.QuadPart), '\0');
    DWORD got = 0;
    if (!ReadFile(h, bytes.data(), DWORD(bytes.size()), &got, nullptr) || got != bytes.size()) return {};
    return bytes;
}

std::wstring Note(const std::wstring& path) {
    auto bytes = Read(path);
    if (bytes.size() % sizeof(wchar_t)) return {};
    std::wstring text(bytes.size() / sizeof(wchar_t), L'\0');
    std::memcpy(text.data(), bytes.data(), bytes.size());
    return text;
}

std::string Bytes(const std::wstring& text) {
    return {reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t)};
}

bool WriteNew(const std::wstring& path, const std::string& bytes, bool hidden) {
    host::Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  hidden ? FILE_ATTRIBUTE_HIDDEN : FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD written = 0;
    return file && WriteFile(file.get(), bytes.data(), DWORD(bytes.size()), &written, nullptr) &&
           written == bytes.size() && FlushFileBuffers(file.get());
}

template <class Visit>
bool Each(const std::wstring& folder, Visit visit) {
    WIN32_FIND_DATAW item{};
    HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &item);
    if (find == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        std::wstring name = item.cFileName;
        if (name == L"." || name == L"..") continue;
        if ((item.dwFileAttributes & kRedirected) || !Component(name) || !visit(name, item.dwFileAttributes)) {
            ok = false;
            break;
        }
    } while (FindNextFileW(find, &item));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    return ok;
}

// Metadata ranks enumerated links; a line in .order is never a path authority.
bool Items(const std::wstring& folder, std::vector<std::wstring>& links, bool strict, bool display = false) {
    Names names;
    bool ids = false, icon = false;
    if (!Each(folder,
              [&](const std::wstring& name, DWORD flags) {
                  if (flags & FILE_ATTRIBUTE_DIRECTORY) return !strict || display;
                  if (name.front() == L'.') {
                      ids |= name == L".appids";
                      icon |= name == L".icon";
                      return true;
                  }
                  if (!Ends(name, L".lnk")) return !strict || display;
                  if (flags & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) return !strict;
                  return names.size() < kMostLinks && names.insert(name).second;
              }) ||
        (strict && !(ids && icon)))
        return false;
    auto order = Note(folder + L"\\.order");
    for (size_t at = 0; at < order.size();) {
        const auto end = std::min(order.find(L'\n', at), order.size());
        const auto name = order.substr(at, end - at);
        auto it = names.find(name);
        if (it != names.end() && name == *it) {
            links.push_back(*it);
            names.erase(it);
        } else if (strict && !display) {
            return false;
        }
        at = end + 1;
    }
    if (strict && (!names.empty() || !order.ends_with(L'\n'))) return false;
    links.insert(links.end(), names.begin(), names.end());
    return !links.empty();
}

bool Named(std::wstring_view id) {
    return Text(id, 4096) && !Starts(id, L"TaskbarFolders.") && !id.starts_with(L"--") && id != L"." && id != L".." &&
           id.find_first_of(L"\\/:*?\"<>|") == id.npos;
}

bool Recordable(const std::wstring& id) {
    if (id.empty() || Named(id)) return true;
    if (!Text(id, 4096)) return false;
    if (Starts(id, kApps)) return Named(std::wstring_view(id).substr(kApps.size()));
    // Windows can supply a drive path or a known-folder GUID as the identity of a desktop program.
    if (identity::DrivePath(id)) return LocalPath(Native(id));
    if (!id.starts_with(L'{') || id.find(L"}\\") != 37) return false;
    GUID guid{};
    if (FAILED(CLSIDFromString(id.substr(0, 38).c_str(), &guid))) return false;
    const auto expanded = identity::Key(id);
    return LocalPath(expanded);
}

ComPtr<IShellLinkW> NewLink() {
    ComPtr<IShellLinkW> link;
    CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    return link;
}

// IPersistStream never saves a link back to its source. Do not Resolve: a lost target must
// not start a search, a repair or a network connection.
ComPtr<IShellLinkW> Load(const std::string& bytes) {
    if (bytes.size() < 76 || std::memcmp(bytes.data(), "\x4c\0\0\0", 4) ||
        std::memcmp(bytes.data() + 4, &CLSID_ShellLink, sizeof(GUID)))
        return {};
    auto link = NewLink();
    ComPtr<IPersistStream> persist;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), UINT(bytes.size())));
    if (!link || !stream || FAILED(link.As(&persist)) || FAILED(persist->Load(stream.Get()))) return {};
    return link;
}

std::string Save(const ComPtr<IShellLinkW>& link) {
    ComPtr<IPersistStream> persist;
    ComPtr<IStream> stream;
    STATSTG info{};
    if (FAILED(link.As(&persist)) || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(persist->Save(stream.Get(), FALSE)) || FAILED(stream->Stat(&info, STATFLAG_NONAME)) ||
        info.cbSize.QuadPart > kMostBytes || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr)))
        return {};
    std::string bytes(info.cbSize.LowPart, '\0');
    ULONG got = 0;
    if (FAILED(stream->Read(bytes.data(), ULONG(bytes.size()), &got)) || got != bytes.size()) return {};
    return bytes;
}

std::wstring Expand(PCWSTR path) {
    wchar_t expanded[MAX_PATH];
    DWORD n = ExpandEnvironmentStringsW(path, expanded, ARRAYSIZE(expanded));
    return n && n <= ARRAYSIZE(expanded) ? Native(expanded) : L"";
}

Icon Location(IShellLinkW* link) {
    wchar_t path[4096]{};
    int index = 0;
    if (FAILED(link->GetIconLocation(path, ARRAYSIZE(path), &index)) || !*path) return {L"auto"};
    return {L"file", Expand(path), {}, {}, index};
}

bool Resource(const std::wstring& path) {
    return Ends(path, L".exe") || Ends(path, L".dll");
}

bool ImageFile(const std::wstring& path) {
    return Ends(path, L".ico") || Ends(path, L".png");
}

// A folder's own button is no member of a folder.
bool Reserved(IShellLinkW* link) {
    ComPtr<IPropertyStore> store;
    PROPVARIANT id{};
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&store))) || FAILED(store->GetValue(PKEY_AppUserModel_ID, &id)))
        return false;
    const bool reserved = id.vt == VT_LPWSTR && id.pwszVal && Starts(id.pwszVal, L"TaskbarFolders.");
    PropVariantClear(&id);
    return reserved;
}

// Of one that comes from outside. Its program, its folder to start in and its picture must be there.
bool Sound(IShellLinkW* link) {
    wchar_t raw[4096]{};
    if (link->GetPath(raw, ARRAYSIZE(raw), nullptr, SLGP_RAWPATH) == S_OK && *raw) {
        const auto target = Expand(raw);
        if (!Ends(target, L".exe") || !Locked{}.Open(target, false)) return false;
    } else if (!Named(identity::AppsItem(link))) {
        return false;
    }
    wchar_t work[4096]{};
    if (FAILED(link->GetWorkingDirectory(work, ARRAYSIZE(work)))) return false;
    if (*work) {
        auto dir = Expand(work);
        if (dir.size() > 3 && dir.ends_with(L'\\')) dir.pop_back();
        if (dir.size() == 3 && identity::DrivePath(dir + L"x")) {
            if (GetDriveTypeW(dir.c_str()) != DRIVE_FIXED) return false;
        } else if (!Locked{}.Open(dir))
            return false;
    }
    const auto icon = Location(link);
    return icon.kind == L"auto" || ((ImageFile(icon.path) || Resource(icon.path)) && Locked{}.Open(icon.path, false));
}

// Every edit of a folder copies all of its shortcuts. One that the bar has already is copied as it is, whatever became
// of its target: an update that removed a version's folder must not keep the other apps from moving.
std::string Shortcut(const Link& item, std::wstring& id) {
    if (!(item.kept ? id.empty() || Text(id, 4096) : Recordable(id))) return {};
    auto path = Native(item.path);
    if (Ends(path, L".lnk") && !Starts(path, kApps)) {
        auto bytes = Read(path);
        auto link = Load(bytes);
        return link && !Reserved(link.Get()) && (item.kept || Sound(link.Get())) ? bytes : std::string{};
    }
    auto link = NewLink();
    if (!link) return {};
    if (path.empty() || Starts(path, kApps)) {
        if (Starts(id, kApps)) id.erase(0, kApps.size());
        if (!path.empty()) {
            auto child = path.substr(kApps.size());
            if (!id.empty() && !Same(child, id)) return {};
            id = child;
        }
        if (!Named(id)) return {};
        PIDLIST_ABSOLUTE pidl = nullptr;
        const bool made =
            SUCCEEDED(SHParseDisplayName((std::wstring(kApps) + id).c_str(), nullptr, &pidl, 0, nullptr)) && pidl &&
            SUCCEEDED(link->SetIDList(pidl)) && Same(identity::AppsItem(link.Get()), id);
        CoTaskMemFree(pidl);
        if (!made) return {};
    } else {
        Locked lock;
        if (!Ends(path, L".exe") || !lock.Open(path, false) || FAILED(link->SetPath(path.c_str()))) return {};
    }
    return Save(link);
}

std::wstring FileName(const Link& item, const std::wstring& id, Names& taken) {
    auto stem = item.name;
    if (stem.empty()) {
        auto path = Native(item.path);
        stem = path.empty() ? id : path.substr(path.rfind(L'\\') + 1);
    }
    if (Ends(stem, L".lnk") || Ends(stem, L".exe")) stem.resize(stem.size() - 4);
    if (!Component(stem) || stem.front() == L'.') return {};
    std::wstring name = stem + L".lnk";
    for (int n = 2; !taken.insert(name).second; ++n) name = stem + L" (" + std::to_wstring(n) + L").lnk";
    return name;
}

Pixels Scale(IWICBitmapSource* source, int side) {
    UINT width = 0, height = 0;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapSource> converted;
    ComPtr<IWICBitmapScaler> scaled;
    if (!source || FAILED(source->GetSize(&width, &height)) || !width || !height || width > 8192 || height > 8192 ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source, &converted)) ||
        FAILED(wic->CreateBitmapScaler(&scaled)))
        return {};
    const int longest = int(std::max(width, height));
    const int w = std::max(1, MulDiv(width, side, longest)), h = std::max(1, MulDiv(height, side, longest));
    Pixels pixels(size_t(side) * side);
    const int start = (side - h) / 2 * side + (side - w) / 2;
    if (FAILED(scaled->Initialize(converted.Get(), w, h, WICBitmapInterpolationModeFant)) ||
        FAILED(scaled->CopyPixels(nullptr, side * 4, UINT(pixels.size() - start) * 4,
                                  reinterpret_cast<BYTE*>(pixels.data() + start))))
        return {};
    return pixels;
}

// Select only built-in image decoders. Neither a file association nor a thumbnail provider
// should decide what to do with a file selected as an icon.
Pixels Decode(const std::string& bytes, bool ico, int side) {
    if (bytes.empty()) return {};
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), UINT(bytes.size())));
    ComPtr<IWICBitmapDecoder> decoder;
    UINT count = 0;
    if (!stream ||
        FAILED(CoCreateInstance(ico ? CLSID_WICIcoDecoder : CLSID_WICPngDecoder, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&decoder))) ||
        FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrameCount(&count)))
        return {};
    ComPtr<IWICBitmapFrameDecode> best;
    UINT extent = 0;
    for (UINT i = 0; i < std::min(32u, count); ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT w = 0, h = 0;
        if (FAILED(decoder->GetFrame(i, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h || w > 8192 || h > 8192)
            continue;
        if (w * h > extent) {
            extent = w * h;
            best = std::move(frame);
        }
    }
    return Scale(best.Get(), side);
}

Pixels FromFile(const std::wstring& path, int index, int side) {
    if (ImageFile(path)) return Decode(Read(path), Ends(path, L".ico"), side);
    Locked lock;
    if (!Resource(path) || !lock.Open(path, false)) return {};
    HICON icon = nullptr;
    // Extract a resource, not a module to load or a path to invoke.
    if (PrivateExtractIconsW(path.c_str(), index, side, side, &icon, nullptr, 1, 0) != 1 || !icon) return {};
    Canvas canvas(side, side);
    canvas.Clear();
    canvas.Icon(icon, side, 0, 0);
    DestroyIcon(icon);
    return {canvas.Pixels(), canvas.Pixels() + size_t(side) * side};
}

Pixels Member(const std::wstring& path, int side) {
    auto link = Load(Read(path));
    if (!link) return {};
    auto icon = Location(link.Get());
    if (!icon.path.empty()) {
        auto pixels = FromFile(icon.path, icon.index, side);
        if (!pixels.empty()) return pixels;
    }
    wchar_t target[4096]{};
    if (link->GetPath(target, ARRAYSIZE(target), nullptr, SLGP_RAWPATH) == S_OK && *target)
        return FromFile(Expand(target), 0, side);

    // Only an actual AppsFolder child is eligible for a shell-supplied picture.
    const auto app = identity::AppsItem(link.Get());
    if (!Named(app)) return {};
    ComPtr<IShellItemImageFactory> factory;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> image;
    HBITMAP bitmap = nullptr;
    if (FAILED(SHCreateItemFromParsingName((std::wstring(kApps) + app).c_str(), nullptr, IID_PPV_ARGS(&factory))) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(factory->GetImage({side, side}, SIIGBF_ICONONLY, &bitmap)) || !bitmap)
        return {};
    wic->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUseAlpha, &image);
    DeleteObject(bitmap);
    return Scale(image.Get(), side);
}

struct File {
    std::wstring name;
    std::string bytes;
};

bool PrepareIcon(const Icon& icon, std::vector<File>& files) {
    auto copy = [&](const std::wstring& path, const std::wstring& name) {
        const bool ico = Ends(name, L".ico");
        if (!Ends(path, ico ? L".ico" : L".png")) return false;
        auto bytes = Read(Native(path));
        if (Decode(bytes, ico, 32).empty()) return false;
        files.push_back({name, std::move(bytes)});
        return true;
    };
    std::wstring note;
    if (icon.kind.empty() || icon.kind == L"auto") {
        note = L"auto";
    } else if (icon.kind == L"themed") {
        if (!copy(icon.dark, L".dark.ico") || !copy(icon.light, L".light.ico")) return false;
        note = L"themed";
    } else if (icon.kind == L"file" && ImageFile(icon.path)) {
        note = Ends(icon.path, L".ico") ? L".icon.ico" : L".icon.png";
        if (!copy(icon.path, note)) return false;
    } else if (icon.kind == L"file" && Resource(icon.path)) {
        const auto path = Native(icon.path);
        if (FromFile(path, icon.index, 32).empty()) return false;
        note = std::to_wstring(icon.index) + L"\n" + path;
    } else {
        return false;
    }
    files.push_back({L".icon", Bytes(note)});
    return true;
}

Icon LegacyIcon(const std::wstring& path) {
    auto pins = Parent(path) + L"\\.pins\\";
    auto link = Load(Read(pins + path.substr(path.rfind(L'\\') + 1) + L".lnk"));
    if (!link) return {L"auto"};
    auto icon = Location(link.Get());
    if (Starts(icon.path, pins) && !Starts(icon.path, pins + L".icons\\")) return {L"auto"};
    if (!(Resource(icon.path) || ImageFile(icon.path)) || !Locked{}.Open(icon.path, false)) return {L"auto"};
    for (std::wstring_view suffix : {L".dark.ico", L".light.ico"}) {
        if (!Ends(icon.path, suffix)) continue;
        auto stem = icon.path.substr(0, icon.path.size() - suffix.size());
        Icon pair{L"themed", {}, stem + L".dark.ico", stem + L".light.ico"};
        if (Locked{}.Open(pair.dark, false) && Locked{}.Open(pair.light, false)) return pair;
    }
    return icon;
}

// Record only files created for this version. The record is compared with the
// directory as a whole; no path read from it is ever opened for removal.
template <class Info>
std::wstring Entry(const std::wstring& name, const Info& info) {
    const auto time = [](FILETIME stamp) {
        return std::to_wstring((ULONGLONG(stamp.dwHighDateTime) << 32) | stamp.dwLowDateTime);
    };
    return name + L"\t" + time(info.ftCreationTime) + L"\t" + time(info.ftLastWriteTime) + L"\t" +
           std::to_wstring((ULONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow) + L"\n";
}

std::wstring Inventory(const std::wstring& token, const Names& entries) {
    std::wstring result = token + L"\n";
    for (const auto& entry : entries) result += entry;
    return result;
}

std::wstring Token() {
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return {};
    std::wstring text;
    constexpr auto hex = L"0123456789abcdef";
    const auto p = reinterpret_cast<const unsigned char*>(&guid);
    for (size_t i = 0; i < sizeof(guid); ++i) {
        text.push_back(hex[p[i] >> 4]);
        text.push_back(hex[p[i] & 15]);
    }
    return text;
}
}  // namespace

bool IsLocal(std::wstring_view id) {
    if (id.size() != kPrefix.size() + 32 || !Starts(id, kPrefix)) return false;
    return id.substr(kPrefix.size()).find_first_not_of(L"0123456789abcdefABCDEF") == id.npos;
}

bool NameAllowed(std::wstring_view name) {
    return name.size() <= 120 && Component(name) && name.front() != L'.';
}

std::optional<Saved> Create(const std::wstring& data, const Group& group) {
    if (!NameAllowed(group.name) || group.links.empty() || group.links.size() > kMostLinks) return {};
    const auto token = Token(), base = Native(data), root = base + L"\\groups", version = root + L"\\" + token;
    const auto folder = version + L"\\" + group.name;
    Locked lock;
    if (token.empty() || !lock.Open(base)) return {};
    std::vector<File> files;
    Names names;
    std::wstring order, ids;
    size_t total = 0;
    for (const auto& item : group.links) {
        auto id = item.id;
        auto bytes = Shortcut(item, id);
        if (bytes.empty() || (total += bytes.size()) > (32u << 20)) return {};
        auto name = FileName(item, id, names);
        if (name.empty() || folder.size() + 1 + name.size() >= MAX_PATH) return {};
        files.push_back({name, std::move(bytes)});
        order += name + L"\n";
        if (!id.empty()) ids += name + L"\t" + id + L"\n";
    }
    // Leave room for the rest of the page command line, as in FolderSnapshot.
    if (folder.size() + order.size() + files.size() > 20000 || ids.size() > kMostBytes / sizeof(wchar_t) ||
        !PrepareIcon(group.icon, files))
        return {};
    files.push_back({L".appids", Bytes(ids)});
    files.push_back({L".order", Bytes(order)});
    for (const auto& file : files)
        if (folder.size() + 1 + file.name.size() >= MAX_PATH) return {};

    // Create-only all the way down. A failed write can leave an unreferenced version, never
    // a partial update to a pin, another version or an original shortcut.
    if ((!CreateDirectoryW(root.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) || !lock.Open(root) ||
        !CreateDirectoryW(version.c_str(), nullptr) || !lock.Open(version) ||
        !CreateDirectoryW(folder.c_str(), nullptr) || !lock.Open(folder))
        return {};
    Names entries;
    for (const auto& file : files) {
        const auto path = folder + L"\\" + file.name;
        if (!WriteNew(path, file.bytes, file.name.front() == L'.')) return {};
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) entries.insert(Entry(file.name, info));
    }
    // A missing inventory prevents retirement, not publication of a complete folder.
    if (entries.size() == files.size()) WriteNew(folder + L"\\.owned", Bytes(Inventory(token, entries)), true);
    return Saved{std::wstring(kPrefix) + token, folder};
}

bool Referenced(const std::wstring& data, const std::wstring& id, const pins::Order& next) {
    // A link taken out of the folder is itself a pin into the immutable version.
    const auto prefix = Native(data) + L"\\groups\\" + id.substr(kPrefix.size()) + L"\\";
    for (const auto& pin : next.items) {
        if (Same(id, pin.id) || Starts(Native(pin.id), prefix) || Starts(Native(pin.path), prefix)) return true;
    }
    return false;
}

void Retire(const std::wstring& data, const std::wstring& id) {
    const auto folder = Locate(data, id);
    if (folder.empty()) return;
    const auto version = Parent(folder);
    const auto token = id.substr(kPrefix.size());
    const auto record = Note(folder + L"\\.owned");
    Locked root;
    if (record.empty() || !root.Open(Parent(version))) return;

    // Open every entry before marking any of them. Keep the parents in place
    // and refuse aliases, redirected paths, hard links and unexpected contents.
    std::vector<host::Handle> entries;
    Names files;
    const auto hold = [&](const std::wstring& path, bool directory) {
        host::Handle file(CreateFileW(path.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                      nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        wchar_t resolved[MAX_PATH + 4];
        if (!file || !GetFileInformationByHandle(file.get(), &info) ||
            (info.dwFileAttributes & (kRedirected | FILE_ATTRIBUTE_READONLY)) ||
            bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory ||
            (!directory && info.nNumberOfLinks != 1))
            return false;
        const auto n = GetFinalPathNameByHandleW(file.get(), resolved, ARRAYSIZE(resolved), FILE_NAME_NORMALIZED);
        if (!n || n >= ARRAYSIZE(resolved) || !Same(resolved, L"\\\\?\\" + path)) return false;
        if (!directory) {
            const std::wstring name = PathFindFileNameW(path.c_str());
            if (name != L".owned") files.insert(Entry(name, info));
        }
        entries.push_back(std::move(file));
        return true;
    };
    if (!hold(version, true) || !hold(folder, true) ||
        !Each(version, [&](const std::wstring& name, DWORD) { return version + L"\\" + name == folder; }) ||
        !Each(folder, [&](const std::wstring& name, DWORD) { return hold(folder + L"\\" + name, false); }) ||
        Inventory(token, files) != record)
        return;
    FILE_DISPOSITION_INFO remove{TRUE};
    while (!entries.empty()) {
        if (!SetFileInformationByHandle(entries.back().get(), FileDispositionInfo, &remove, sizeof(remove))) return;
        entries.pop_back();
    }
}

bool SafeDirectory(const std::wstring& path) {
    return Locked{}.Open(path);
}

std::wstring Locate(const std::wstring& data, const std::wstring& id, bool display) {
    if (!IsLocal(id)) return {};
    const auto version = Native(data) + L"\\groups\\" + id.substr(kPrefix.size());
    Locked lock;
    std::wstring folder;
    std::vector<std::wstring> links;
    if (!lock.Open(version) ||
        !Each(version,
              [&](const std::wstring& name, DWORD attributes) {
                  if (!folder.empty() || !NameAllowed(name) || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
                  folder = version + L"\\" + name;
                  return true;
              }) ||
        !lock.Open(folder) || !Items(folder, links, true, display))
        return {};
    return folder;
}

bool OwnsFile(const std::wstring& data, const std::wstring& file) {
    const auto path = Parent(Native(file));
    const auto version = Parent(path);
    if (!Same(Parent(version), Native(data) + L"\\groups")) return false;
    const auto token = version.substr(version.rfind(L'\\') + 1);
    if (!Same(Locate(data, std::wstring(kPrefix) + token), path)) return false;
    return !path.empty() && Ends(file, L".lnk") && Locked{}.Open(Native(file), false);
}

Icon ReadIcon(const std::wstring& path) {
    Locked lock;
    if (!lock.Open(path)) return {L"auto"};
    const auto note = Note(path + L"\\.icon");
    if (note.empty()) return LegacyIcon(path);
    if (note == L".icon.ico" || note == L".icon.png") {
        auto file = path + L"\\" + note;
        if (Locked{}.Open(file, false)) return {L"file", file};
    } else if (note == L"themed") {
        Icon pair{L"themed", {}, path + L"\\.dark.ico", path + L"\\.light.ico"};
        if (Locked{}.Open(pair.dark, false) && Locked{}.Open(pair.light, false)) return pair;
    } else if (auto end = note.find(L'\n'); end != note.npos && end <= 11) {
        const auto index = wcstoll(note.c_str(), nullptr, 10);
        auto file = note.substr(end + 1);
        if (index >= INT_MIN && index <= INT_MAX && note.substr(0, end) == std::to_wstring(index) && Resource(file) &&
            Locked{}.Open(file, false))
            return {L"file", file, {}, {}, int(index)};
    }
    return {L"auto"};
}

std::vector<uint32_t> Picture(const std::wstring& path, int size, bool dark) {
    Locked lock;
    if (size < 1 || size > 512 || !lock.Open(path)) return {};
    auto icon = ReadIcon(path);
    if (icon.kind != L"auto") {
        auto pixels = FromFile(icon.kind == L"themed" ? (dark ? icon.dark : icon.light) : icon.path, icon.index, size);
        if (!pixels.empty()) return pixels;
    }

    std::vector<std::wstring> names;
    if (!Items(path, names, false)) return {};
    // Same 256-unit translucent tile, padding and grid as the compatibility folder preview.
    const float scale = size / 256.f;
    Canvas tile(size, size);
    tile.Clear();
    tile.Fill({6 * scale, 6 * scale, 244 * scale, 244 * scale}, 58 * scale, bloom::Flat(0x6BA0A6AC));
    const int side = std::max(1, MulDiv(92, size, 256));
    for (size_t i = 0; i < std::min<size_t>(4, names.size()); ++i) {
        auto pixels = Member(path + L"\\" + names[i], side);
        const int left = MulDiv(28 + int(i % 2) * 108, size, 256), top = MulDiv(28 + int(i / 2) * 108, size, 256);
        if (pixels.empty())
            tile.Icon(LoadIconW(nullptr, IDI_APPLICATION), side, left, top);
        else
            tile.Picture(pixels, side, left, top);
    }
    return {tile.Pixels(), tile.Pixels() + size_t(size) * size};
}

}  // namespace own::local_group
