// SPDX-License-Identifier: GPL-3.0-only
#include "fetch.h"

#include <propkey.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uiautomation.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>

#include "../../host/util.h"
#include "file.h"
#include "folder_view.h"
#include "folder_windows.h"
#include "local_group.h"
#include "names.h"
#include "pins.h"
#include "process.h"
#include "shell_tree.h"
#include "shortcut_identity.h"
#include "svg.h"
#include "windows_bar.h"

namespace own::fetch {

namespace {

using Microsoft::WRL::ComPtr;

struct Header {
    DWORD id, name, path, launch, members, folder, size;
    FolderMiss folderMiss;
};

constexpr std::wstring_view kAppId = L"Appid: ";  // how the Windows 11 taskbar starts a button's AutomationId
using folder_windows::HasPrefix;
using folder_windows::kFolderId;
using folder_windows::kRunningPrefix;

// The same read-only view as folders::ReadPins in the add-on. Unlike the UIA buttons, this does not
// include unpinned running apps. Keep this optional shell interface in the disposable reader only.
struct PinnedList : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE EnumObjects(IEnumFullIDList**) = 0;
    virtual void STDMETHODCALLTYPE Slot4() = 0;
    virtual void STDMETHODCALLTYPE Slot5() = 0;
    virtual void STDMETHODCALLTYPE Slot6() = 0;
    virtual void STDMETHODCALLTYPE Slot7() = 0;
    virtual void STDMETHODCALLTYPE Slot8() = 0;
    virtual void STDMETHODCALLTYPE Slot9() = 0;
    virtual void STDMETHODCALLTYPE Slot10() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForPinnedItem(PCIDLIST_ABSOLUTE, PWSTR*) = 0;
};

bool ReadPins(std::vector<std::wstring>& ids) {
    constexpr CLSID taskband = {0x90AA3A4E, 0x1CBA, 0x4233, {0xB8, 0xBB, 0x53, 0x57, 0x73, 0xD4, 0x84, 0x49}};
    constexpr IID pinnedList = {0x0DD79AE2, 0xD156, 0x45D4, {0x9E, 0xEB, 0x3B, 0x54, 0x97, 0x69, 0xE9, 0x40}};
    ComPtr<PinnedList> list;
    ComPtr<IEnumFullIDList> items;
    if (!pins::Same(DesktopName(), kDesktop) ||
        FAILED(CoCreateInstance(taskband, nullptr, CLSCTX_INPROC_SERVER, pinnedList,
                                reinterpret_cast<void**>(list.GetAddressOf()))) ||
        !list || list->EnumObjects(&items) != S_OK || !items)
        return false;
    std::vector<std::wstring> ordered;
    for (;;) {
        PIDLIST_ABSOLUTE item = nullptr;
        const HRESULT next = items->Next(1, &item, nullptr);
        if (next == S_FALSE && !item) break;
        if (next != S_OK || !item) {
            CoTaskMemFree(item);
            return false;
        }
        PWSTR id = nullptr, path = nullptr;
        const HRESULT named = list->GetAppIDForPinnedItem(item, &id);
        const HRESULT located = SHGetNameFromIDList(item, SIGDN_FILESYSPATH, &path);
        std::wstring key = named == S_OK && id ? id : L"";
        const bool valid = key.empty() || pins::ValidId(key);
        if (located == S_OK && path && pins::Program(path)) {
            if (key.empty()) key = path;
            if (!pins::Same(key, path) && !HasPrefix(key, kFolderId) &&
                (!pins::Program(key) || (identity::Program(key) && pins::IsShortcut(path))))
                key += kProgram + std::wstring(path);
        }
        CoTaskMemFree(path);
        CoTaskMemFree(id);
        CoTaskMemFree(item);
        if (!valid || key.empty()) return false;
        // The running folder is rebuilt from windows, never imported as a permanent pin.
        if (!HasPrefix(key, kRunningPrefix)) ordered.push_back(std::move(key));
    }
    ids = std::move(ordered);
    return true;
}

std::vector<std::wstring> VisibleButtons(HWND bar) {
    std::vector<std::wstring> ids;
    ComPtr<IUIAutomation> uia;
    if (!bar || FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
        return ids;
    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache || FAILED(cache->AddProperty(UIA_AutomationIdPropertyId)))
        return ids;
    ComPtr<IUIAutomationCondition> buttons;
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &buttons);
    for (HWND tree : shell_tree::Trees(bar)) {
        wchar_t name[128];
        GetClassNameW(tree, name, ARRAYSIZE(name));
        const bool old = !wcscmp(name, shell_tree::kOldList);
        ComPtr<IUIAutomationElement> root;
        ComPtr<IUIAutomationElementArray> found;
        int count = 0;
        if (FAILED(uia->ElementFromHandle(tree, &root)) || !root) continue;
        if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, buttons.Get(), cache.Get(), &found)) || !found)
            continue;
        found->get_Length(&count);
        for (int i = 0; i < count; i++) {
            ComPtr<IUIAutomationElement> e;
            BSTR text = nullptr;
            if (FAILED(found->GetElement(i, &e)) || FAILED(e->get_CachedAutomationId(&text)) || !text) continue;
            std::wstring_view id(text, SysStringLen(text));
            if (id.starts_with(kAppId))
                id.remove_prefix(kAppId.size());
            else if (!old)
                id = {};
            if (!id.empty() && !HasPrefix(id, kRunningPrefix)) ids.emplace_back(id);
            SysFreeString(text);
        }
        if (!ids.empty()) break;
    }
    return ids;
}

std::vector<uint32_t> Pixels(HBITMAP bitmap, int size) {
    std::vector<uint32_t> out(size_t(size) * size);
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB}};
    HDC dc = GetDC(nullptr);
    const int rows = GetDIBits(dc, bitmap, 0, size, out.data(), &info, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (rows != size) return {};
    // Shell icons can have straight alpha. Convert before scaling, but never darken an already
    // premultiplied edge. RGB in a fully transparent pixel says nothing about the other pixels.
    bool alpha = false, straight = false;
    for (uint32_t p : out) {
        const uint32_t a = p >> 24;
        if (!a) continue;
        alpha = true;
        straight |= (p & 255) > a || (p >> 8 & 255) > a || (p >> 16 & 255) > a;
    }
    for (uint32_t& p : out) {
        const uint32_t a = p >> 24;
        if (!alpha)
            p |= 0xFF000000;  // a legacy bitmap without an alpha channel
        else if (!a)
            p = 0;
        else if (straight && a < 255) {
            uint32_t colour = a << 24;
            for (int s = 0; s < 24; s += 8) colour |= (((p >> s & 255) * a + 127) / 255) << s;
            p = colour;
        }
    }
    return out;
}

// The picture the shell has for something.
bool TakePicture(IShellItem* item, int size, App& app) {
    ComPtr<IShellItemImageFactory> factory;
    HBITMAP bitmap = nullptr;
    if (!item || FAILED(item->QueryInterface(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->GetImage({size, size}, SIIGBF_ICONONLY, &bitmap)))
        return false;
    app.pixels = Pixels(bitmap, size);
    app.size = app.pixels.empty() ? 0 : size;
    DeleteObject(bitmap);
    return app.size != 0;
}

// ---- the add-on's folders of apps: folders in one folder, each with a pinned shortcut whose ID is made from its path

std::wstring FolderId(std::wstring_view folder) {
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : folder) hash = (hash ^ c) * 1099511628211ull;
    wchar_t hex[17];
    swprintf_s(hex, L"%016llx", hash);
    return std::wstring(kFolderId) + hex;
}

template <class F>
bool EachFile(const std::wstring& folder, F&& found, const std::wstring& pattern = L"*") {
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW((folder + L"\\" + pattern).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
        const DWORD attributes = GetFileAttributesW(folder.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    }
    do {
        if (data.cFileName[0] != L'.' && !(data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) found(data);
    } while (FindNextFileW(find, &data));
    const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    return complete;
}

// Flatten comparison keys only for the bar. The page reads them per item for switching and closing.
bool ReadMembers(const std::wstring& folder, std::wstring& members, const std::wstring& only = {}) {
    auto notes = identity::ReadNotes(folder);
    return EachFile(
        folder,
        [&](const WIN32_FIND_DATAW& f) {
            if (f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_SYSTEM)) return;
            if (!only.empty() && !pins::Same(only, f.cFileName)) return;
            const std::wstring path = folder + L"\\" + f.cFileName;
            for (const auto& key : identity::ItemKeys(path, notes[f.cFileName])) members += key + L'\n';
        },
        only.empty() ? L"*" : only);
}

App LookAtFolder(const std::wstring& id, const std::wstring& root, int size) {
    App app{.id = id};
    bool membersRead = true;
    const bool scanned = EachFile(root, [&](const WIN32_FIND_DATAW& f) {
        const std::wstring folder = root + L"\\" + f.cFileName;
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !pins::Same(FolderId(folder), id)) return;
        app.name = f.cFileName;
        app.path = folder;
        app.folder = true;
        membersRead = ReadMembers(folder, app.members);
        if (!membersRead) return;
        ComPtr<IShellItem> item;
        // The shortcut has the picture the user sees on the taskbar.
        const std::wstring pin = root + L"\\.pins\\" + app.name + L".lnk";
        if (FAILED(SHCreateItemFromParsingName(pin.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
            !TakePicture(item.Get(), size, app)) {
            item.Reset();
            SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item));
            TakePicture(item.Get(), size, app);
        }
    });
    if (!scanned || !membersRead) return {.id = id, .folderMiss = FolderMiss::kRetry};
    if (!app.folder) app.folderMiss = FolderMiss::kAbsent;
    return app;
}

// The image itself, not the shell's icon for its file type. Keep the aspect ratio and transparent margins.
std::vector<uint32_t> BitmapMark(const std::wstring& file, int side) {
    constexpr DWORD kMaxBytes = 8 << 20;
    constexpr UINT kMaxSide = 8192;
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    UINT frames = 0;
    if (side < 1 || side > 512 || !GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attributes) ||
        attributes.nFileSizeHigh || attributes.nFileSizeLow > kMaxBytes ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                              &decoder)) ||
        FAILED(decoder->GetFrameCount(&frames)))
        return {};
    ComPtr<IWICBitmapFrameDecode> best;
    UINT width = 0, height = 0;
    for (UINT i = 0; i < std::min(frames, 32u); ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT w = 0, h = 0;
        if (FAILED(decoder->GetFrame(i, &frame)) || FAILED(frame->GetSize(&w, &h)) || w > kMaxSide || h > kMaxSide ||
            w * h <= width * height)
            continue;
        best = std::move(frame);
        width = w;
        height = h;
    }
    if (!best) return {};
    const int longest = int(std::max(width, height));
    const int w = std::max(1, MulDiv(width, side, longest)), h = std::max(1, MulDiv(height, side, longest));
    ComPtr<IWICFormatConverter> source;
    ComPtr<IWICBitmapScaler> scaled;
    std::vector<uint32_t> pixels(size_t(side) * side);
    const int start = (side - h) / 2 * side + (side - w) / 2;
    if (FAILED(wic->CreateFormatConverter(&source)) ||
        FAILED(source->Initialize(best.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                  WICBitmapPaletteTypeCustom)) ||
        FAILED(wic->CreateBitmapScaler(&scaled)) ||
        FAILED(scaled->Initialize(source.Get(), w, h, WICBitmapInterpolationModeFant)) ||
        FAILED(scaled->CopyPixels(nullptr, side * 4, UINT(pixels.size() - start) * 4,
                                  reinterpret_cast<BYTE*>(pixels.data() + start))))
        return {};
    return pixels;
}

// A paired shortcut is the launch address. An executable is only a fallback for an unknown app.
App Look(const std::wstring& asked, const std::wstring& folders, int size) {
    const size_t cut = asked.find(kProgram);
    App app{.id = asked.substr(0, cut)};
    // The private data root is supplied by the bar only for its own immutable group IDs.
    if (local_group::IsLocal(app.id)) {
        if (cut == asked.npos || cut + 3 >= asked.size() || asked[cut + 2] != kProgram) return app;
        return LocalFolder(asked.substr(cut + 3), app.id, size, asked[cut + 1] == L'D');
    }
    if (HasPrefix(app.id, kFolderId)) return folders.empty() ? app : LookAtFolder(app.id, folders, size);
    if (const auto format = MarkOf(asked); format != Mark::kNone) {
        App mark{.id = asked, .pixels = format == Mark::kSvg ? svg::Draw(asked, size) : BitmapMark(asked, size)};
        mark.size = mark.pixels.empty() ? 0 : size;
        return mark;
    }
    ComPtr<IShellItem2> item;
    const std::wstring name = L"shell:AppsFolder\\" + app.id;
    std::wstring program = cut == asked.npos ? app.id : asked.substr(cut + 1);
    const bool paired = cut != asked.npos && !pins::IsShortcut(app.id) && pins::IsShortcut(program);
    if (!paired && pins::Program(app.id)) program = app.id;
    const bool file = paired || pins::Program(app.id) ||
                      FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&item)));
    if (file) {
        if (!paired && app.id.contains(L'!') && !identity::Named(app.id).empty()) return app;
        if (pins::Program(program)) {
            app.path = program;  // keep the fallback even when the program is temporarily unavailable
            app.name = PathFindFileNameW(program.c_str());
        }
        if (program.empty() || program.starts_with(L"\\\\")) return app;
        const DWORD attributes = GetFileAttributesW(program.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return app;
        identity::Shortcut link;
        if (paired && ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) || program.find_first_of(L"*?") != program.npos ||
                       !identity::ReadShortcut(program, link) || !identity::MatchesPin(link, app.id)))
            return app;
        if (FAILED(SHCreateItemFromParsingName(program.c_str(), nullptr, IID_PPV_ARGS(&item)))) return app;
        if (paired) {
            // A profile or a document must not inherit the host's windows. A named shortcut
            // can still identify its own window if Windows supplied an executable as the pin ID.
            if (!link.explicitId.empty() && identity::Program(identity::Key(app.id)))
                for (const auto& key : identity::Keys(link))
                    if (!identity::Program(key)) app.members += key + L'\n';
            if (!link.arguments && link.explicitId.empty() && pins::Program(link.target)) app.path = link.target;
        }
        if (pins::Program(program)) app.launch = program;
    } else {
        app.launch = name;
    }
    PWSTR text = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &text)) && text) app.name = text;
    CoTaskMemFree(std::exchange(text, nullptr));
    if (!paired && SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &text)) && text && pins::Program(text))
        app.path = text;
    else if (app.path.empty() && pins::Program(program))
        app.path = program;
    CoTaskMemFree(text);
    // The shortcut, not its host, remains the launch address. Use the same keys outside a folder
    // as inside it, but only read this folder's notes for a shortcut directly under its real root.
    if (file && pins::Same(app.id, program) && pins::IsShortcut(program) &&
        program.find_first_of(L"*?") == program.npos) {
        const auto slash = program.rfind(L'\\');
        const auto folder = program.substr(0, slash);
        const auto parent = folder.rfind(L'\\');
        const bool privateLink = cut != asked.npos && asked.compare(cut, 3, L"|P|") == 0 &&
                                 local_group::OwnsFile(asked.substr(cut + 3), program);
        if (privateLink || (!folders.empty() && parent != folder.npos && pins::Same(folder.substr(0, parent), folders)))
            ReadMembers(folder, app.members, program.substr(slash + 1));
        else
            for (const auto& key : identity::ItemKeys(program, {})) app.members += key + L'\n';
        app.path = program;
    }
    TakePicture(item.Get(), size, app);
    return app;
}

bool Write(HANDLE out, const void* data, size_t bytes) {
    DWORD done = 0;
    return !bytes || (WriteFile(out, data, DWORD(bytes), &done, nullptr) && done == bytes);
}

constexpr DWORD kFetchMs = 12000, kPipePollMs = 10, kPipeBytes = 64 * 1024;

// Join the job at process creation: even a crash between launch and the first read cannot orphan a
// shell reader. No reader may inherit a concurrent fetch's pipe and keep its writer alive.
host::Handle Launch(const std::wstring& arguments, HANDLE job, HANDLE output) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return {};
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 2, 0, &bytes);
    if (!bytes) return {};
    auto buffer = std::make_unique<unsigned char[]>(bytes);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdOutput = output;
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.get());
    if (!InitializeProcThreadAttributeList(start.lpAttributeList, 2, 0, &bytes)) return {};
    const auto path = SelfPath();
    auto line = L"\"" + path + L"\" " + arguments;
    PROCESS_INFORMATION made{};
    const bool launched =
        UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof(job), nullptr,
                                  nullptr) &&
        UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &output, sizeof(output),
                                  nullptr, nullptr) &&
        CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &start.StartupInfo, &made);
    DeleteProcThreadAttributeList(start.lpAttributeList);
    if (!launched) return {};
    CloseHandle(made.hThread);
    return host::Handle(made.hProcess);
}

struct Job {
    std::wstring arguments;
    Done done;
};

Source Receive(const std::wstring& arguments, std::vector<App>& apps) {
    host::Handle job(CreateJobObjectW(nullptr, nullptr));
    HANDLE read, write;
    if (!job || !CreatePipe(&read, &write, nullptr, kPipeBytes)) return Source::kIncomplete;
    host::Handle pipe(read), output(write);
    if (!SetHandleInformation(write, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) return Source::kIncomplete;
    const auto deadline = GetTickCount64() + kFetchMs;
    auto helper = Launch(arguments, job.get(), write);
    output.Reset();
    if (!helper) return Source::kIncomplete;

    // This is the only reader. Read only bytes already buffered, never wait for a whole record or EOF.
    // A single deadline covers slow trickles, partial headers and the child's exit after its terminator.
    auto readAll = [&](void* data, size_t bytes) {
        bool exited = false;
        for (auto* at = static_cast<char*>(data); bytes;) {
            const DWORD left = host::MsUntil(deadline);
            DWORD available = 0;
            if (!left || !PeekNamedPipe(read, nullptr, 0, nullptr, &available, nullptr)) return false;
            if (!available) {
                if (exited) return false;
                const DWORD wait = WaitForSingleObject(helper.get(), std::min(left, kPipePollMs));
                if (wait == WAIT_FAILED) return false;
                exited = wait == WAIT_OBJECT_0;  // check once more for data written just before exit
                continue;
            }
            DWORD got = 0;
            if (!ReadFile(read, at, std::min(DWORD(bytes), available), &got, nullptr) || !got) return false;
            at += got;
            bytes -= got;
        }
        return true;
    };
    constexpr DWORD kMostText = 4096, kMostMembers = 65536, kMostSize = 512;
    for (Header h; readAll(&h, sizeof(h));) {
        if (!h.id) {
            // The terminator carries the provenance of the whole reply, not just the last app.
            DWORD code = 0;
            if (h.folder > DWORD(Source::kVisibleButtons) ||
                WaitForSingleObject(helper.get(), host::MsUntil(deadline)) != WAIT_OBJECT_0 ||
                !GetExitCodeProcess(helper.get(), &code) || code)
                return Source::kIncomplete;
            return Source(h.folder);
        }
        if (h.id > kMostText || h.name > kMostText || h.path > kMostText || h.launch > kMostText + 32 ||
            h.members > kMostMembers || h.size > kMostSize || h.folderMiss > FolderMiss::kRetry ||
            (h.folder && h.folderMiss != FolderMiss::kNone))
            break;
        App a{.id = std::wstring(h.id, 0),
              .name = std::wstring(h.name, 0),
              .path = std::wstring(h.path, 0),
              .launch = std::wstring(h.launch, 0),
              .folder = h.folder != 0,
              .members = std::wstring(h.members, 0),
              .size = int(h.size),
              .folderMiss = h.folderMiss};
        a.pixels.resize(size_t(h.size) * h.size);
        if (!readAll(a.id.data(), h.id * sizeof(WCHAR)) || !readAll(a.name.data(), h.name * sizeof(WCHAR)) ||
            !readAll(a.path.data(), h.path * sizeof(WCHAR)) || !readAll(a.launch.data(), h.launch * sizeof(WCHAR)) ||
            !readAll(a.members.data(), h.members * sizeof(WCHAR)) || !readAll(a.pixels.data(), a.pixels.size() * 4))
            break;
        apps.push_back(std::move(a));
    }
    return Source::kIncomplete;
}

DWORD WINAPI Fetch(void* argument) {
    std::unique_ptr<Job> job(static_cast<Job*>(argument));
    std::vector<App> apps;
    const Source source = Receive(job->arguments, apps);
    if (source == Source::kIncomplete) apps.clear();
    job->done(std::move(apps), source);
    return 0;
}

}  // namespace

int Run(int size, const std::wstring& folders, std::vector<std::wstring> ids) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Source source = Source::kDetails;
    if (ids.empty()) {
        if (ReadPins(ids)) {
            source = Source::kWindowsPins;
        } else {
            ids = VisibleButtons(windows_bar::Main());
            if (ids.empty()) return kFailed;
            source = Source::kVisibleButtons;
        }
    }
    // Two profile shortcuts can share a path-shaped Windows ID. In that case only the
    // shortcut paths are unique. Never certify a partial set while one of them is unreadable.
    std::map<std::wstring, size_t, pins::Less> hosts;
    if (source == Source::kWindowsPins) {
        for (const auto& request : ids) {
            const auto key = identity::Key(request.substr(0, request.find(kProgram)));
            if (identity::Program(key)) ++hosts[key];
        }
    }
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    for (const std::wstring& id : ids) {
        App a = Look(id, folders, size);
        if (a.id.empty()) return kFailed;
        if (!hosts.empty() && pins::IsShortcut(a.launch.empty() ? a.path : a.launch)) {
            auto host = hosts.find(identity::Key(a.id));
            if (host != hosts.end() && host->second > 1) {
                if (a.launch.empty()) return kFailed;
                a.id = a.launch;
            }
        }
        Header h{DWORD(a.id.size()),      DWORD(a.name.size()),
                 DWORD(a.path.size()),    DWORD(a.launch.size()),
                 DWORD(a.members.size()), a.folder,
                 DWORD(a.size),           a.folderMiss};
        if (!Write(out, &h, sizeof(h)) || !Write(out, a.id.data(), a.id.size() * sizeof(WCHAR)) ||
            !Write(out, a.name.data(), a.name.size() * sizeof(WCHAR)) ||
            !Write(out, a.path.data(), a.path.size() * sizeof(WCHAR)) ||
            !Write(out, a.launch.data(), a.launch.size() * sizeof(WCHAR)) ||
            !Write(out, a.members.data(), a.members.size() * sizeof(WCHAR)) ||
            !Write(out, a.pixels.data(), a.pixels.size() * 4))
            return kFailed;
    }
    const Header end{.folder = DWORD(source)};
    return Write(out, &end, sizeof(end)) ? 0 : kFailed;
}

int Probe() {
    // Before this thread has any window: Windows does not move one that has.
    if (HDESK desk = OpenDesktopW(kDesktop, 0, FALSE, GENERIC_READ | DESKTOP_CREATEWINDOW)) SetThreadDesktop(desk);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<std::wstring> ids = VisibleButtons(windows_bar::Main());
    int named = 0, pictures = 0, paths = 0;
    for (const std::wstring& id : ids) {
        App a = Look(id, {}, 32);
        named += !a.name.empty();
        pictures += a.size > 0;
        paths += !a.path.empty();
    }
    printf("buttons on Windows' taskbar: %zu, named %d, with a picture %d, with a program %d\n", ids.size(), named,
           pictures, paths);
    return ids.empty() ? kFailed : 0;
}

void Start(int size, const std::wstring& folders, const std::vector<std::wstring>& ids, Done done) {
    // IDs and paths become single arguments of another copy of this program. Never let
    // them turn into options (for example --stop), or absorb the following argument.
    if (folders.find(L'"') != folders.npos || folders.starts_with(L"--")) return done({}, Source::kIncomplete);
    std::wstring arguments = L"--fetch " + std::to_wstring(size) + L" \"" + folders;
    for (auto it = folders.rbegin(); it != folders.rend() && *it == L'\\'; ++it) arguments += L'\\';
    arguments += L"\"";
    for (const std::wstring& id : ids) {
        if (id.empty() || id.starts_with(L"--") || id.find(L'"') != id.npos || id.back() == L'\\')
            return done({}, Source::kIncomplete);
        arguments += L" \"" + id + L"\"";
    }
    auto* job = new Job{std::move(arguments), std::move(done)};
    if (HANDLE thread = CreateThread(nullptr, 0, Fetch, job, 0, nullptr)) {
        CloseHandle(thread);
    } else {
        job->done({}, Source::kIncomplete);
        delete job;
    }
}

}  // namespace own::fetch
