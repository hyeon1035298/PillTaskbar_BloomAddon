// SPDX-License-Identifier: GPL-3.0-only
#include "fetch.h"

#include <propkey.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <cstdio>
#include <memory>

#include "file.h"
#include "names.h"
#include "process.h"
#include "svg.h"
#include "windows_bar.h"

namespace own::fetch {

namespace {

using Microsoft::WRL::ComPtr;

struct Header {
    DWORD id, name, path, members, folder, size;  // characters four times, 0 or 1, pixels a side
};

constexpr std::wstring_view kAppId = L"Appid: ";  // how the Windows 11 taskbar starts a button's AutomationId
// The add-on's button for the running apps that are in no folder: here each of them has its own.
constexpr std::wstring_view kLooseId = L"TaskbarFolders.Loose.";
constexpr wchar_t kOldList[] = L"MSTaskListWClass";  // the list of the Windows 10 taskbar

// The windows inside Windows' taskbar that have an accessibility tree of their own.
std::vector<HWND> Trees(HWND bar) {
    std::vector<HWND> list;
    EnumChildWindows(
        bar,
        [](HWND child, LPARAM out) -> BOOL {
            wchar_t name[128];
            GetClassNameW(child, name, ARRAYSIZE(name));
            if (wcsstr(name, L"ContentBridge") || !wcscmp(name, kOldList))
                reinterpret_cast<std::vector<HWND>*>(out)->push_back(child);
            return TRUE;
        },
        LPARAM(&list));
    return list;
}

std::vector<std::wstring> WindowsOrder(HWND bar) {
    std::vector<std::wstring> ids;
    ComPtr<IUIAutomation> uia;
    if (!bar || FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
        return ids;
    ComPtr<IUIAutomationCacheRequest> cache;
    uia->CreateCacheRequest(&cache);
    cache->AddProperty(UIA_AutomationIdPropertyId);
    ComPtr<IUIAutomationCondition> buttons;
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &buttons);
    for (HWND tree : Trees(bar)) {
        wchar_t name[128];
        GetClassNameW(tree, name, ARRAYSIZE(name));
        const bool old = !wcscmp(name, kOldList);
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
            if (!id.empty() && !id.starts_with(kLooseId)) ids.emplace_back(id);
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
    if (!GetDIBits(dc, bitmap, 0, size, out.data(), &info, DIB_RGB_COLORS)) out.clear();
    ReleaseDC(nullptr, dc);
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

constexpr std::wstring_view kFolderId = L"TaskbarFolders.";

std::wstring FolderId(std::wstring_view folder) {
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : folder) hash = (hash ^ c) * 1099511628211ull;
    wchar_t hex[17];
    swprintf_s(hex, L"%016llx", hash);
    return std::wstring(kFolderId) + hex;
}

template <class F>
void EachFile(const std::wstring& folder, F&& found) {
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (data.cFileName[0] != L'.' && !(data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) found(data);
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

// Its apps as the taskbar knows their windows: the IDs the add-on noted, and the programs of the shortcuts.
std::wstring MembersOf(const std::wstring& folder) {
    std::wstring members;
    const std::string noted = ReadFileText(folder + L"\\.appids");
    const std::wstring lines(reinterpret_cast<const wchar_t*>(noted.data()), noted.size() / sizeof(wchar_t));
    for (size_t at = 0; at < lines.size();) {
        size_t end = std::min(lines.find(L'\n', at), lines.size());
        if (const size_t tab = lines.find(L'\t', at); tab < end)
            members += lines.substr(tab + 1, end - tab - 1) + L'\n';
        at = end + 1;
    }
    EachFile(folder, [&](const WIN32_FIND_DATAW& f) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        wchar_t target[MAX_PATH] = L"";
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
            FAILED(link.As(&file)) || FAILED(file->Load((folder + L"\\" + f.cFileName).c_str(), STGM_READ)) ||
            FAILED(link->GetPath(target, MAX_PATH, nullptr, 0)) || !target[0])
            return;
        // A shortcut to a page or a file opened by explorer or a host would take in every window of that program.
        const wchar_t* name = PathFindFileNameW(target);
        wchar_t given[4] = L"";
        link->GetArguments(given, ARRAYSIZE(given));
        if (_wcsicmp(name, L"explorer.exe") && !given[0]) members += std::wstring(target) + L'\n';
    });
    return members;
}

App LookAtFolder(const std::wstring& id, const std::wstring& root, int size) {
    App app{.id = id};
    EachFile(root, [&](const WIN32_FIND_DATAW& f) {
        const std::wstring folder = root + L"\\" + f.cFileName;
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || FolderId(folder) != id) return;
        app.name = f.cFileName;
        app.path = folder;
        app.folder = true;
        app.members = MembersOf(folder);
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
    return app;
}

// `asked` is an ID, or an ID and after kProgram the program to read instead where the shell knows no such app.
App Look(const std::wstring& asked, const std::wstring& folders, int size) {
    if (asked.starts_with(kFolderId) && !folders.empty()) return LookAtFolder(asked, folders, size);
    if (asked.ends_with(L".svg")) {
        App mark{.id = asked, .pixels = svg::Draw(asked, size)};
        mark.size = mark.pixels.empty() ? 0 : size;
        return mark;
    }
    const size_t cut = asked.find(kProgram);
    App app{.id = asked.substr(0, cut)};
    ComPtr<IShellItem2> item;
    const std::wstring name = L"shell:AppsFolder\\" + app.id;
    const bool file = FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&item)));
    const std::wstring program = cut == asked.npos ? app.id : asked.substr(cut + 1);
    if (file && FAILED(SHCreateItemFromParsingName(program.c_str(), nullptr, IID_PPV_ARGS(&item)))) return app;
    PWSTR text = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &text))) app.name = text;
    CoTaskMemFree(std::exchange(text, nullptr));
    if (file)
        app.path = program;
    else if (SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &text)))
        app.path = text;
    CoTaskMemFree(text);
    TakePicture(item.Get(), size, app);
    return app;
}

void Write(HANDLE out, const void* data, size_t bytes) {
    DWORD done;
    if (bytes) WriteFile(out, data, DWORD(bytes), &done, nullptr);
}

bool ReadAll(HANDLE in, void* data, size_t bytes) {
    for (auto* at = static_cast<char*>(data); bytes;) {
        DWORD done = 0;
        if (!ReadFile(in, at, DWORD(bytes), &done, nullptr) || !done) return false;
        at += done;
        bytes -= done;
    }
    return true;
}

struct Job {
    HANDLE pipe, helper;
    std::function<void(std::vector<App>)> done;
};

DWORD WINAPI Receive(void* argument) {
    std::unique_ptr<Job> job(static_cast<Job*>(argument));
    constexpr DWORD kMostText = 4096, kMostMembers = 65536, kMostSize = 512;
    std::vector<App> apps;
    for (Header h; ReadAll(job->pipe, &h, sizeof(h));) {
        if (h.id > kMostText || h.name > kMostText || h.path > kMostText || h.members > kMostMembers ||
            h.size > kMostSize)
            break;
        App a{.id = std::wstring(h.id, 0),
              .name = std::wstring(h.name, 0),
              .path = std::wstring(h.path, 0),
              .folder = h.folder != 0,
              .members = std::wstring(h.members, 0),
              .size = int(h.size)};
        a.pixels.resize(size_t(h.size) * h.size);
        if (!ReadAll(job->pipe, a.id.data(), h.id * sizeof(WCHAR)) ||
            !ReadAll(job->pipe, a.name.data(), h.name * sizeof(WCHAR)) ||
            !ReadAll(job->pipe, a.path.data(), h.path * sizeof(WCHAR)) ||
            !ReadAll(job->pipe, a.members.data(), h.members * sizeof(WCHAR)) ||
            !ReadAll(job->pipe, a.pixels.data(), a.pixels.size() * 4))
            break;
        apps.push_back(std::move(a));
    }
    CloseHandle(job->pipe);
    CloseHandle(job->helper);
    job->done(std::move(apps));
    return 0;
}

}  // namespace

int Run(int size, const std::wstring& folders, std::vector<std::wstring> ids) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (ids.empty()) ids = WindowsOrder(windows_bar::Main());
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    for (const std::wstring& id : ids) {
        App a = Look(id, folders, size);
        Header h{DWORD(a.id.size()), DWORD(a.name.size()), DWORD(a.path.size()), DWORD(a.members.size()),
                 a.folder,           DWORD(a.size)};
        Write(out, &h, sizeof(h));
        Write(out, a.id.data(), a.id.size() * sizeof(WCHAR));
        Write(out, a.name.data(), a.name.size() * sizeof(WCHAR));
        Write(out, a.path.data(), a.path.size() * sizeof(WCHAR));
        Write(out, a.members.data(), a.members.size() * sizeof(WCHAR));
        Write(out, a.pixels.data(), a.pixels.size() * 4);
    }
    return 0;
}

int Probe() {
    // Before this thread has any window: Windows does not move one that has.
    if (HDESK desk = OpenDesktopW(kDesktop, 0, FALSE, GENERIC_READ | DESKTOP_CREATEWINDOW)) SetThreadDesktop(desk);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<std::wstring> ids = WindowsOrder(windows_bar::Main());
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

void Start(int size,
           const std::wstring& folders,
           const std::vector<std::wstring>& ids,
           std::function<void(std::vector<App>)> done) {
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read, write;
    if (!CreatePipe(&read, &write, &inherit, 0)) return;
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    std::wstring arguments = L"--fetch " + std::to_wstring(size) + L" \"" + folders + L"\"";
    for (const std::wstring& id : ids) arguments += L" \"" + id + L"\"";
    HANDLE helper = StartProgram(SelfPath(), arguments, write);
    CloseHandle(write);
    if (!helper) {
        CloseHandle(read);
        return;
    }
    if (HANDLE thread = CreateThread(nullptr, 0, Receive, new Job{read, helper, std::move(done)}, 0, nullptr))
        CloseHandle(thread);
}

}  // namespace own::fetch
