// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "app_identity.h"

#include <propkey.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace own::identity {

using Microsoft::WRL::ComPtr;

// A parent-relative PIDL name is an app ID only directly below AppsFolder. Else it can be
// just a document's filename or the name of an unrelated virtual folder.
inline std::wstring AppsItem(IShellLinkW* link) {
    PIDLIST_ABSOLUTE item = nullptr, root = nullptr;
    PWSTR name = nullptr;
    std::wstring id;
    if (SUCCEEDED(link->GetIDList(&item)) && item &&
        SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, KF_FLAG_DONT_VERIFY, nullptr, &root)) && root &&
        ILIsParent(root, item, TRUE) && SUCCEEDED(SHGetNameFromIDList(item, SIGDN_PARENTRELATIVEPARSING, &name)) &&
        name)
        id = name;
    CoTaskMemFree(name);
    CoTaskMemFree(root);
    CoTaskMemFree(item);
    return id;
}

// Optional first slot of the same shell resolver used by the compatibility popup. A plain shortcut
// can have a registered app ID even without an explicit property on the .lnk itself.
inline std::wstring ResolvedId(const std::wstring& path) {
    struct Resolver : IUnknown {
        virtual HRESULT STDMETHODCALLTYPE GetAppIDForShortcut(IShellItem*, PWSTR*) = 0;
    };
    constexpr GUID cls = {0x660b90c8, 0x73a9, 0x4b58, {0x8c, 0xae, 0x35, 0x5b, 0x7f, 0x55, 0x34, 0x1b}};
    constexpr GUID iid = {0xde25675a, 0x72de, 0x44b4, {0x93, 0x73, 0x05, 0x17, 0x04, 0x50, 0xc1, 0x40}};
    ComPtr<Resolver> resolver;
    ComPtr<IShellItem> item;
    PWSTR name = nullptr;
    std::wstring id;
    if (SUCCEEDED(CoCreateInstance(cls, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER, iid,
                                   reinterpret_cast<void**>(resolver.GetAddressOf()))) &&
        resolver && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
        SUCCEEDED(resolver->GetAppIDForShortcut(item.Get(), &name)) && name)
        id = name;
    CoTaskMemFree(name);
    return id;
}

inline bool ReadShortcut(const std::wstring& path, Shortcut& item) {
    if (path.size() < 5 || _wcsicmp(path.c_str() + path.size() - 4, L".lnk")) return false;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)))
        return false;
    wchar_t target[4096]{};
    WIN32_FIND_DATAW data{};
    if (link->GetPath(target, ARRAYSIZE(target), &data, 0) == S_OK && *target) {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || !Program(target)) return false;
        item.target = target;
    } else {
        item.appsItem = AppsItem(link.Get());
        // A shell namespace shortcut can have a recorded app ID but no filesystem or AppsFolder child.
        if (item.appsItem.empty() && item.recorded.empty()) return false;
    }
    ComPtr<IPropertyStore> store;
    PROPVARIANT value{};
    if (SUCCEEDED(link.As(&store)) && SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &value)) &&
        value.vt == VT_LPWSTR && value.pwszVal)
        item.explicitId = value.pwszVal;
    PropVariantClear(&value);
    wchar_t arguments[INFOTIPSIZE]{};
    item.arguments = link->GetArguments(arguments, ARRAYSIZE(arguments)) != S_OK || *arguments;
    return true;
}

// The pair came from one pinned item, not a search for shortcuts with a matching host.
// A package must identify itself through its AppsFolder child, never a shared frame executable.
inline bool MatchesPin(const Shortcut& item, const std::wstring& id) {
    const auto key = Key(id);
    const auto declared = Named(item.explicitId);
    if (key.empty() || (!item.explicitId.empty() && declared.empty())) return false;
    if (!item.appsItem.empty())
        return pins::Same(Key(item.appsItem), key) && (declared.empty() || pins::Same(declared, key));
    if (declared.contains(L'!')) return false;
    if (Program(key)) return pins::Same(Key(item.target), key);
    return !Named(key).empty() && !key.contains(L'!') && (declared.empty() || pins::Same(declared, key));
}

inline std::vector<std::wstring> ItemKeys(const std::wstring& path, const std::wstring& recorded) {
    Shortcut item{.recorded = recorded};
    if (!ReadShortcut(path, item)) return {};
    if (!item.arguments && item.appsItem.empty() && item.explicitId.empty() && Named(recorded).empty())
        item.resolved = ResolvedId(path);
    return Keys(item);
}

}  // namespace own::identity
