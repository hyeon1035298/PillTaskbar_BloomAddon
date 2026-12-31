// SPDX-License-Identifier: GPL-3.0-only
// What the add-on's source calls of its runtime, for a program that shows its pages and nothing else: it reads
// settings; hooks, symbols and stored values are not there.
#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <string>

#include "pill_runtime_api.h"
#include "values.h"

namespace pages {
// The defaults of the settings block, in the unit with the add-on's source.
const PillAddonDefault* Defaults(size_t& count);
}  // namespace pages

namespace {

const PillAddonDefault* DefaultOf(const std::wstring& name) {
    size_t count;
    const PillAddonDefault* first = pages::Defaults(count);
    const auto* found = std::find_if(first, first + count, [&](const PillAddonDefault& d) { return name == d.name; });
    return found == first + count ? nullptr : found;
}

std::wstring NameOf(PCWSTR format, va_list args) {
    wchar_t name[256];
    _vsnwprintf_s(name, _TRUNCATE, format, args);
    return name;
}

}  // namespace

BOOL PillRt_IsLogEnabled() {
    return FALSE;
}
void PillRt_Log(PCWSTR, va_list) {}
int PillRt_GetIntSetting(PCWSTR format, va_list args) {
    const std::wstring name = NameOf(format, args);
    if (auto value = pages::Value(name)) return _wtoi(value->c_str());
    const auto* d = DefaultOf(name);
    return d ? d->intValue : 0;
}
PCWSTR PillRt_GetStringSetting(PCWSTR format, va_list args) {
    const std::wstring name = NameOf(format, args);
    if (auto value = pages::Value(name)) return _wcsdup(value->c_str());
    const auto* d = DefaultOf(name);
    return _wcsdup(d && d->stringValue ? d->stringValue : L"");
}
void PillRt_FreeStringSetting(PCWSTR string) {
    free(const_cast<PWSTR>(string));
}
size_t PillRt_GetModStoragePath(PWSTR buffer, size_t chars) {
    if (pages::Folder().size() >= chars) return 0;
    wcscpy(buffer, pages::Folder().c_str());
    return pages::Folder().size();
}
BOOL PillRt_SetFunctionHook(void*, void*, void**) {
    return FALSE;
}
BOOL PillRt_RemoveFunctionHook(void*) {
    return FALSE;
}
BOOL PillRt_ApplyHookOperations() {
    return FALSE;
}
BOOL PillRt_HookSymbols(HMODULE, const WH_SYMBOL_HOOK*, size_t, const WH_HOOK_SYMBOLS_OPTIONS*) {
    return FALSE;
}
BOOL PillRt_Disasm(void*, WH_DISASM_RESULT*) {
    return FALSE;
}
int PillRt_GetIntValue(PCWSTR, int fallback) {
    return fallback;
}
BOOL PillRt_SetIntValue(PCWSTR, int) {
    return FALSE;
}
size_t PillRt_GetStringValue(PCWSTR, PWSTR buffer, size_t chars) {
    if (chars) *buffer = 0;
    return 0;
}
BOOL PillRt_SetStringValue(PCWSTR, PCWSTR) {
    return FALSE;
}
size_t PillRt_GetBinaryValue(PCWSTR, void*, size_t) {
    return 0;
}
BOOL PillRt_SetBinaryValue(PCWSTR, const void*, size_t) {
    return FALSE;
}
BOOL PillRt_DeleteValue(PCWSTR) {
    return FALSE;
}
HANDLE PillRt_FindFirstSymbol(HMODULE, const WH_FIND_SYMBOL_OPTIONS*, WH_FIND_SYMBOL*) {
    return nullptr;
}
BOOL PillRt_FindNextSymbol(HANDLE, WH_FIND_SYMBOL*) {
    return FALSE;
}
void PillRt_FindCloseSymbol(HANDLE) {}
const WH_URL_CONTENT* PillRt_GetUrlContent(PCWSTR, const WH_GET_URL_CONTENT_OPTIONS*) {
    return nullptr;
}
void PillRt_FreeUrlContent(const WH_URL_CONTENT*) {}
