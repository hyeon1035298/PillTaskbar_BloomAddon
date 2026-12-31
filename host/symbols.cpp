// SPDX-License-Identifier: GPL-3.0-only

#include "symbols.h"

#include <dbghelp.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "addon_protocol.h"
#include "ported.h"
#include "sysdll.h"
#include "util.h"

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

namespace host {

// --- RSDS ---

namespace {

// A read-only view of a file, so bounds can be checked against its real size.
struct FileView {
    Handle file, mapping;
    const BYTE* base = nullptr;
    uint64_t size = 0;
    ~FileView() {
        if (base) UnmapViewOfFile(base);
    }
    bool Open(const std::wstring& path) {
        file.Reset(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, 0, nullptr));
        LARGE_INTEGER li;
        if (!file || !GetFileSizeEx(file.get(), &li) || li.QuadPart == 0) return false;
        size = (uint64_t)li.QuadPart;
        mapping.Reset(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
        if (!mapping) return false;
        base = (const BYTE*)MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0);
        return base != nullptr;
    }
    template <typename T>
    const T* At(uint64_t off, uint64_t count = 1) const {
        if (off > size || sizeof(T) * count > size - off) return nullptr;
        return (const T*)(base + off);
    }
};

}  // namespace

bool ReadCodeView(const std::wstring& path, CodeView& out) {
    FileView f;
    if (!f.Open(path)) return false;
    auto* dos = f.At<IMAGE_DOS_HEADER>(0);
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = f.At<IMAGE_NT_HEADERS64>((uint64_t)dos->e_lfanew);
    if (!nt || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return false;
    out.timeDateStamp = nt->FileHeader.TimeDateStamp;
    out.sizeOfImage = nt->OptionalHeader.SizeOfImage;
    out.sizeOfHeaders = nt->OptionalHeader.SizeOfHeaders;
    uint64_t secOff = (uint64_t)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                      nt->FileHeader.SizeOfOptionalHeader;
    auto* sec = f.At<IMAGE_SECTION_HEADER>(secOff, nt->FileHeader.NumberOfSections);
    if (!sec) return false;
    auto rvaToOff = [&](DWORD rva) -> uint64_t {
        for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
            DWORD span = std::max(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
            if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + span)
                return (uint64_t)rva - sec[i].VirtualAddress + sec[i].PointerToRawData;
        }
        return 0;
    };
    if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_DEBUG) return false;
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    uint64_t off = rvaToOff(dir.VirtualAddress);
    size_t count = dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    auto* dbg = off ? f.At<IMAGE_DEBUG_DIRECTORY>(off, count) : nullptr;
    if (!dbg) return false;
    for (size_t i = 0; i < count; i++) {
        if (dbg[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || dbg[i].SizeOfData < 25) continue;
        const char* cv = f.At<char>(dbg[i].PointerToRawData, dbg[i].SizeOfData);
        if (!cv || memcmp(cv, "RSDS", 4) != 0) continue;
        memcpy(&out.guid, cv + 4, sizeof(GUID));
        memcpy(&out.age, cv + 20, sizeof(DWORD));
        std::string name(cv + 24, strnlen(cv + 24, dbg[i].SizeOfData - 24));
        out.pdbName = FileName(Widen(name));
        return !out.pdbName.empty();
    }
    return false;
}

std::wstring PdbId(const CodeView& cv) {
    const GUID& g = cv.guid;
    return Format(L"%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%lX", g.Data1, g.Data2, g.Data3, g.Data4[0],
                  g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7], cv.age);
}

std::wstring BinaryKey(DWORD timeDateStamp, DWORD sizeOfImage) {
    return Format(L"%08lX%lX", timeDateStamp, sizeOfImage);
}

bool ParseBinaryKey(const std::wstring& key, DWORD& timeDateStamp, DWORD& sizeOfImage) {
    if (key.size() < 9 || key.size() > 16 || !std::all_of(key.begin(), key.end(), iswxdigit)) return false;
    timeDateStamp = (DWORD)wcstoul(key.substr(0, 8).c_str(), nullptr, 16);
    sizeOfImage = (DWORD)wcstoul(key.substr(8).c_str(), nullptr, 16);
    return true;
}

std::wstring FileVersion::Text() const {
    return Format(L"%u.%u.%u.%u", part[0], part[1], part[2], part[3]);
}

bool ParseFileVersion(const std::wstring& text, FileVersion& out) {
    unsigned a, b, c, d;
    wchar_t tail;
    if (swscanf(text.c_str(), L"%u.%u.%u.%u%lc", &a, &b, &c, &d, &tail) != 4 || a > 0xFFFF || b > 0xFFFF ||
        c > 0xFFFF || d > 0xFFFF)
        return false;
    out = FileVersion{{(uint16_t)a, (uint16_t)b, (uint16_t)c, (uint16_t)d}, true};
    return true;
}

bool ReadFileVersion(const std::wstring& path, FileVersion& out) {
    // The resource itself, not GetFileVersionInfo: version.dll reports some system
    // files (kernel32.dll) as 6.2 to a process without a supportedOS manifest.
    HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!m) return false;
    bool ok = false;
    HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
    DWORD size = r ? SizeofResource(m, r) : 0;
    HGLOBAL g = r ? LoadResource(m, r) : nullptr;
    const BYTE* p = g ? (const BYTE*)LockResource(g) : nullptr;
    // VS_VERSIONINFO: three WORDs, L"VS_VERSION_INFO", padding, then VS_FIXEDFILEINFO.
    for (DWORD off = 0; p && !ok && off + sizeof(VS_FIXEDFILEINFO) <= size && off < 128; off += 4) {
        VS_FIXEDFILEINFO fi;
        memcpy(&fi, p + off, sizeof(fi));
        if (fi.dwSignature != 0xFEEF04BD) continue;
        out = FileVersion{{HIWORD(fi.dwFileVersionMS), LOWORD(fi.dwFileVersionMS), HIWORD(fi.dwFileVersionLS),
                           LOWORD(fi.dwFileVersionLS)},
                          true};
        ok = true;
    }
    FreeLibrary(m);
    return ok;
}

std::wstring FixPtr64(std::wstring name) {
    // msdia keeps the space after a member function's cv-qualifier ("(void)const "),
    // so those two lose only "__ptr64"; every other " __ptr64" goes with its space.
    ReplaceAll(name, L"const __ptr64", L"const ");
    ReplaceAll(name, L"volatile __ptr64", L"volatile ");
    ReplaceAll(name, L" __ptr64", L"");
    return name;
}

// --- offsets files ---

std::string FormatOffsets(const OffsetsFile& f) {
    std::wstring s = Format(L"1#%ls#%lu-%lu", f.module.c_str(), f.timeDateStamp, f.sizeOfImage);
    for (auto& [name, rva] : f.entries) {
        s += L'#';
        s += name;
        s += L'#';
        if (rva) s += std::to_wstring(*rva);
    }
    return Narrow(s);
}

bool ParseOffsets(const std::string& utf8, OffsetsFile& out) {
    std::wstring text = Widen(utf8);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) text.pop_back();
    std::vector<std::wstring> parts;
    for (size_t start = 0;;) {
        size_t p = text.find(L'#', start);
        parts.push_back(text.substr(start, p == std::wstring::npos ? std::wstring::npos : p - start));
        if (p == std::wstring::npos) break;
        start = p + 1;
    }
    if (parts.size() < 3 || parts[0] != L"1" || (parts.size() - 3) % 2 != 0) return false;
    OffsetsFile f;
    f.module = parts[1];
    unsigned long stamp, size;
    wchar_t tail;
    if (swscanf(parts[2].c_str(), L"%lu-%lu%lc", &stamp, &size, &tail) != 2) return false;
    f.timeDateStamp = stamp;
    f.sizeOfImage = size;
    for (size_t i = 3; i + 1 < parts.size(); i += 2) {
        std::optional<DWORD> rva;
        if (!parts[i + 1].empty()) {
            wchar_t* end = nullptr;
            unsigned long long v = wcstoull(parts[i + 1].c_str(), &end, 10);
            if (!end || *end || v > 0xFFFFFFFFull) return false;
            rva = (DWORD)v;
        }
        f.entries.emplace_back(parts[i], rva);
    }
    out = std::move(f);
    return true;
}

std::wstring OffsetsFileName(const std::wstring& module, const CodeView& cv) {
    return Lower(module) + L"_" + PdbId(cv) + L".txt";
}

bool OffsetsMatch(const OffsetsFile& f, const std::wstring& module, const CodeView& cv,
                  const std::vector<std::wstring>& names) {
    if (f.module != Lower(module) || f.timeDateStamp != cv.timeDateStamp || f.sizeOfImage != cv.sizeOfImage)
        return false;
    std::unordered_set<std::wstring> have;
    for (auto& [name, rva] : f.entries) {
        if (rva && *rva >= cv.sizeOfImage) return false;
        have.insert(name);
    }
    for (auto& n : names)
        if (!have.count(n)) return false;
    return true;
}

// --- module list ---

std::vector<SymbolModule> AddonModules(const std::vector<std::wstring>& explorerModules) {
    wchar_t sys[MAX_PATH], win[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    GetWindowsDirectoryW(win, MAX_PATH);
    std::wstring coreDir = JoinPath(win, L"SystemApps\\MicrosoftWindows.Client.Core_cw5n1h2txyewy");
    std::vector<SymbolModule> mods;
    for (const auto& m : addon::kSymbolModules) {
        SymbolModule s{m.name, JoinPath(m.inPackage ? coreDir : std::wstring(sys), m.name)};
        // A System32 module always loads from there; a package module lives in a
        // folder whose name can change, so a loaded copy wins.
        if (m.inPackage)
            for (auto& p : explorerModules)
                if (EqualsNoCase(FileName(p), s.name)) {
                    s.path = p;
                    break;
                }
        mods.push_back(std::move(s));
    }
    return mods;
}

bool ReadSymbolList(const std::wstring& path, std::vector<std::wstring>& names) {
    std::string bytes;
    if (!ReadFileBytes(path, bytes)) return false;
    std::wstring text = Widen(bytes);
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    names.clear();
    size_t start = 0;
    while (start <= text.size()) {
        size_t p = text.find(L'\n', start);
        std::wstring line = text.substr(start, p == std::wstring::npos ? std::wstring::npos : p - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (!line.empty()) names.push_back(line);
        if (p == std::wstring::npos) break;
        start = p + 1;
    }
    return true;
}

// --- dbghelp ---

namespace {

// System32's dbghelp only: an app-local or PATH copy could be any version, and the
// name rules above were checked against this one.
class DbgHelp {
public:
    bool Load() {
        if (dll_.loaded()) return undecorate != nullptr;
        if (!dll_.Load()) return false;
        return dll_.Get(setOptions, "SymSetOptions") && dll_.Get(initialize, "SymInitializeW") &&
               dll_.Get(loadModule, "SymLoadModuleExW") && dll_.Get(enumSymbols, "SymEnumSymbolsW") &&
               dll_.Get(moduleInfo, "SymGetModuleInfoW64") && dll_.Get(unloadModule, "SymUnloadModule64") &&
               dll_.Get(cleanup, "SymCleanup") && dll_.Get(undecorate, "UnDecorateSymbolNameW");
    }
    // Lets dbghelp.dll go while no PDB is being read; the next Load brings it back.
    void Unload() {
        dll_.Free();
        setOptions = nullptr;
        initialize = nullptr;
        loadModule = nullptr;
        enumSymbols = nullptr;
        moduleInfo = nullptr;
        unloadModule = nullptr;
        cleanup = nullptr;
        undecorate = nullptr;
    }

    decltype(&SymSetOptions) setOptions = nullptr;
    decltype(&SymInitializeW) initialize = nullptr;
    decltype(&SymLoadModuleExW) loadModule = nullptr;
    decltype(&SymEnumSymbolsW) enumSymbols = nullptr;
    decltype(&SymGetModuleInfoW64) moduleInfo = nullptr;
    decltype(&SymUnloadModule64) unloadModule = nullptr;
    decltype(&SymCleanup) cleanup = nullptr;
    decltype(&UnDecorateSymbolNameW) undecorate = nullptr;

private:
    SystemDll dll_{L"dbghelp.dll"};
};

DbgHelp g_dbghelp;

struct EnumContext {
    DbgHelp* dbg;
    ULONG64 base;
    const PublicFn* onPublic;
    size_t count = 0;
    bool stopped = false;
};

BOOL CALLBACK OnSymbol(PSYMBOL_INFOW si, ULONG, PVOID ctxPtr) {
    auto* ctx = (EnumContext*)ctxPtr;
    ctx->count++;
    std::wstring name(si->Name, si->NameLen);
    if (!name.empty() && name[0] == L'?') {
        // UNDNAME_32_BIT_DECODE | UNDNAME_NO_PTR64, what msdia's get_undecoratedName uses.
        wchar_t out[8192];
        if (!ctx->dbg->undecorate(name.c_str(), out, ARRAYSIZE(out), 0x20800)) return TRUE;
        name = FixPtr64(out);
    }
    // An address below the base or more than 4 GB past it is no RVA of this image.
    if (si->Address < ctx->base || si->Address - ctx->base > 0xFFFFFFFFull) return TRUE;
    if ((*ctx->onPublic)(name, (DWORD)(si->Address - ctx->base))) return TRUE;
    ctx->stopped = true;
    return FALSE;
}

}  // namespace

bool EnumPublics(const std::wstring& path, const CodeView& cv, const std::wstring& pdbPath,
                 const PublicFn& onPublic, std::wstring& error, size_t* count, bool* stopped) {
    if (count) *count = 0;
    if (stopped) *stopped = false;
    if (!g_dbghelp.Load()) {
        error = Format(L"dbghelp.dll from System32 did not load (%lu)", GetLastError());
        return false;
    }
    DbgHelp& d = g_dbghelp;
    // Publics only: the mod's names are all public symbols, and this keeps Windhawk's
    // order (publics first) when one name has two addresses.
    d.setOptions(SYMOPT_PUBLICS_ONLY | SYMOPT_EXACT_SYMBOLS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS |
                 SYMOPT_IGNORE_NT_SYMPATH | SYMOPT_DEFERRED_LOADS);
    // No live process: the handle is only a key for dbghelp's own bookkeeping.
    HANDLE proc = (HANDLE)(ULONG_PTR)0x50544831;
    if (!d.initialize(proc, DirName(pdbPath).c_str(), FALSE)) {
        error = Format(L"SymInitialize failed (%lu)", GetLastError());
        return false;
    }
    const ULONG64 base = 0x180000000ull;  // any base; RVAs are taken relative to it
    bool ok = false;
    if (d.loadModule(proc, nullptr, path.c_str(), nullptr, base, cv.sizeOfImage, nullptr, 0)) {
        EnumContext ctx{&d, base, &onPublic};
        d.enumSymbols(proc, base, L"*", OnSymbol, &ctx);
        IMAGEHLP_MODULEW64 mi{};
        mi.SizeOfStruct = sizeof(mi);
        bool infoOk = d.moduleInfo(proc, base, &mi);
        ok = infoOk && mi.SymType == SymPdb && memcmp(&mi.PdbSig70, &cv.guid, sizeof(GUID)) == 0 &&
             mi.PdbAge == cv.age;
        if (!ok) error = Format(L"dbghelp did not load the matching PDB (type %d)", infoOk ? (int)mi.SymType : -1);
        if (count) *count = ctx.count;
        if (stopped) *stopped = ctx.stopped;
        d.unloadModule(proc, base);
    } else {
        error = Format(L"SymLoadModuleEx failed (%lu)", GetLastError());
    }
    d.cleanup(proc);
    return ok;
}

namespace {

bool Resolve(const SymbolModule& m, const CodeView& cv, const std::wstring& pdbPath,
             const std::unordered_set<std::wstring>* wanted, std::unordered_map<std::wstring, DWORD>& found,
             std::vector<std::pair<DWORD, std::wstring>>* dump) {
    std::unordered_map<std::wstring, DWORD> hits;  // first match wins, enumeration order
    std::unordered_set<std::wstring> dumped;
    size_t count = 0;
    std::wstring error;
    bool ok = EnumPublics(m.path, cv, pdbPath, [&](std::wstring& name, DWORD rva) {
        if (!wanted || wanted->count(name)) hits.emplace(name, rva);
        if (dump && dumped.insert(name).second) dump->emplace_back(rva, name);
        return true;
    }, error, &count);
    if (!ok) {
        Log(L"%ls: %ls", m.name.c_str(), error.c_str());
        return false;
    }
    if (wanted)
        Log(L"%ls: %zu public symbols, %zu of %zu names found", m.name.c_str(), count, hits.size(), wanted->size());
    else
        Log(L"%ls: %zu public symbols, %zu names", m.name.c_str(), count, hits.size());
    found = std::move(hits);
    return true;
}

// winhttp.dll, wanted only while a file comes from the symbol server (sysdll.h).
struct WinHttp {
    decltype(&WinHttpOpen) open = nullptr;
    decltype(&WinHttpCloseHandle) closeHandle = nullptr;
    decltype(&WinHttpSetTimeouts) setTimeouts = nullptr;
    decltype(&WinHttpSetOption) setOption = nullptr;
    decltype(&WinHttpConnect) connect = nullptr;
    decltype(&WinHttpOpenRequest) openRequest = nullptr;
    decltype(&WinHttpSendRequest) sendRequest = nullptr;
    decltype(&WinHttpReceiveResponse) receiveResponse = nullptr;
    decltype(&WinHttpQueryHeaders) queryHeaders = nullptr;
    decltype(&WinHttpReadData) readData = nullptr;
    bool ok = false;  // loaded, with every function above

    WinHttp() {
        SystemDll dll(L"winhttp.dll");
        ok = dll.Load() && dll.Get(open, "WinHttpOpen") && dll.Get(closeHandle, "WinHttpCloseHandle") &&
             dll.Get(setTimeouts, "WinHttpSetTimeouts") && dll.Get(setOption, "WinHttpSetOption") &&
             dll.Get(connect, "WinHttpConnect") && dll.Get(openRequest, "WinHttpOpenRequest") &&
             dll.Get(sendRequest, "WinHttpSendRequest") && dll.Get(receiveResponse, "WinHttpReceiveResponse") &&
             dll.Get(queryHeaders, "WinHttpQueryHeaders") && dll.Get(readData, "WinHttpReadData");
    }
};

// Loaded at the first download and kept from then on.
const WinHttp& Http() {
    static const WinHttp http;
    return http;
}

// A handle Http().open, connect or openRequest gave.
struct Internet {
    HINTERNET h = nullptr;
    explicit Internet(HINTERNET v) : h(v) {}
    ~Internet() {
        if (h) Http().closeHandle(h);
    }
    explicit operator bool() const { return h != nullptr; }
};

bool WriteDump(const std::wstring& dir, const std::wstring& module,
               std::vector<std::pair<DWORD, std::wstring>>& names) {
    std::sort(names.begin(), names.end());
    std::wstring text;
    for (auto& [rva, n] : names) text += Format(L"%lx\t", rva) + n + L"\n";
    CreateDirs(dir);
    return WriteFileAtomic(JoinPath(dir, L"names-" + module + L".txt"), Narrow(text));
}

}  // namespace

// --- download ---

Download DownloadForStatus(DWORD httpStatus) {
    if (httpStatus == 200) return Download::Ok;
    if (httpStatus == 404) return Download::NotFound;
    return Download::Failed;
}

// The server answers with a redirect to a signed storage URL; WinHTTP follows it and
// nothing keeps that URL.
Download DownloadSymbolFile(const std::wstring& file,
                            const std::wstring& key,
                            const std::wstring& dest,
                            uint64_t maxBytes,
                            uint64_t doneBefore,
                            const ProgressFn& progress,
                            uint64_t& bytes,
                            const HttpTimeouts& timeouts) {
    bytes = 0;
    const ULONGLONG start = GetTickCount64();
    const WinHttp& http = Http();
    if (!http.ok) {
        Log(L"%ls: winhttp.dll from System32 did not load", file.c_str());
        return Download::Failed;
    }
    std::wstring agent = std::wstring(ADDON_NAME L"Host/") + addon::kVersion;
    Internet session(http.open(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session)  // Windows before 8.1 has no automatic proxy type
        session.h = http.open(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return Download::Failed;
    http.setTimeouts(session.h, timeouts.resolveMs, timeouts.connectMs, timeouts.sendMs, timeouts.receiveMs);
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    http.setOption(session.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    Internet conn(http.connect(session.h, L"msdl.microsoft.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!conn) return Download::Failed;
    std::wstring path = L"/download/symbols/" + file + L"/" + key + L"/" + file;
    Internet req(http.openRequest(conn.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req) return Download::Failed;
    if (!http.sendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !http.receiveResponse(req.h, nullptr)) {
        Log(L"%ls: request failed (%lu)", file.c_str(), GetLastError());
        return Download::Failed;
    }
    DWORD status = 0, len = sizeof(status);
    http.queryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                      &status, &len, WINHTTP_NO_HEADER_INDEX);
    if (Download d = DownloadForStatus(status); d != Download::Ok) {
        Log(L"%ls/%ls: server answered %lu", file.c_str(), key.c_str(), status);
        return d;
    }
    // The file is there, so what follows is a download whichever limits reached the server: its body is read
    // with the download's own wait between pieces (a check that finds the file turns into its download).
    DWORD bodyWaitMs = static_cast<DWORD>(kDownloadTimeouts.receiveMs);
    http.setOption(req.h, WINHTTP_OPTION_RECEIVE_TIMEOUT, &bodyWaitMs, sizeof(bodyWaitMs));
    uint64_t total = 0;
    wchar_t lenText[32];
    len = sizeof(lenText);
    if (http.queryHeaders(req.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenText, &len,
                          WINHTTP_NO_HEADER_INDEX))
        total = wcstoull(lenText, nullptr, 10);
    if (total > maxBytes) {
        Log(L"%ls/%ls: %llu bytes is more than the %llu this file may be", file.c_str(), key.c_str(), total,
            maxBytes);
        return Download::Failed;
    }

    std::wstring part = dest + L".part";
    Download result = Download::Ok;
    {
        Handle out(CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!out) {
            Log(L"%ls: could not create %ls (%zu characters) (%lu)", file.c_str(), part.c_str(), part.size(),
                GetLastError());
            return Download::Failed;
        }
        std::vector<char> buf(256 * 1024);
        ULONGLONG windowStart = GetTickCount64();
        uint64_t windowBytes = 0;
        while (true) {
            DWORD got = 0;
            if (!http.readData(req.h, buf.data(), (DWORD)buf.size(), &got)) {
                Log(L"%ls: read failed after %llu bytes (%lu)", file.c_str(), bytes, GetLastError());
                result = Download::Failed;
                break;
            }
            if (got == 0) break;
            if (bytes + got > maxBytes) {
                Log(L"%ls/%ls: more than the %llu bytes this file may be; stopped", file.c_str(), key.c_str(),
                    maxBytes);
                result = Download::Failed;
                break;
            }
            windowBytes += got;
            if (ULONGLONG now = GetTickCount64(); now - windowStart >= kDownloadWindowMs) {
                if (windowBytes < kDownloadMinWindowBytes) {
                    Log(L"%ls/%ls: %llu bytes in the last %llu s, after %llu s and %llu bytes; stalled, stopped",
                        file.c_str(), key.c_str(), windowBytes, (now - windowStart) / 1000, (now - start) / 1000,
                        bytes);
                    result = Download::Failed;
                    break;
                }
                windowStart = now;
                windowBytes = 0;
            }
            DWORD written = 0;
            if (!WriteFile(out.get(), buf.data(), got, &written, nullptr) || written != got) {
                Log(L"%ls: could not write %ls after %llu bytes (%lu)", file.c_str(), part.c_str(), bytes,
                    GetLastError());
                result = Download::Failed;
                break;
            }
            bytes += got;
            if (progress && !progress(doneBefore + bytes, doneBefore + std::max(total, bytes))) {
                result = Download::Stopped;
                break;
            }
        }
        if (result == Download::Ok && total && bytes != total) {
            Log(L"%ls: got %llu of %llu bytes", file.c_str(), bytes, total);
            result = Download::Failed;
        }
    }
    if (result == Download::Ok && !MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        Log(L"%ls: could not move it to %ls (%zu characters) (%lu)", file.c_str(), dest.c_str(), dest.size(),
            GetLastError());
        result = Download::Failed;
    }
    if (result != Download::Ok) {
        DeleteFileW(part.c_str());
        return result;
    }
    return Download::Ok;
}

std::wstring WindhawkSymbolsDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    std::wstring root = n && n < MAX_PATH ? buf : L"C:\\ProgramData";
    return JoinPath(root, L"Windhawk\\Engine\\Symbols");
}

// --- preparing ---

std::wstring SymbolReport::Source() const {
    if (modules.empty()) return {};
    size_t missing = 0;
    bool provisional = false, incomplete = false;
    for (const auto& m : modules) {
        if (!m.Ready()) ++missing;
        incomplete |= m.incompleteRoot;
        provisional |= m.ported;
    }
    if (missing == modules.size()) return L"none";
    if (missing || incomplete) return L"partial";
    return provisional ? L"ported" : L"pdb";
}

std::vector<std::wstring> SymbolReport::PortedKeys() const {
    std::vector<std::wstring> keys;
    for (auto& m : modules)
        if (m.exit == addon::kExitOk && m.ported) keys.push_back(m.key);
    return keys;
}

std::wstring SymbolReport::PortedFrom() const {
    std::vector<std::wstring> seen;
    std::wstring out;
    for (auto& m : modules) {
        if (m.exit != addon::kExitOk || !m.ported || m.portedFrom.empty()) continue;
        if (std::find(seen.begin(), seen.end(), m.portedFrom) != seen.end()) continue;
        seen.push_back(m.portedFrom);
        if (!out.empty()) out += L',';
        out += m.portedFrom;
    }
    return out;
}

int WorstExit(int a, int b) {
    // Something unexpected first, then a module that is not there at all, then one
    // whose symbols could not be had (worth another try later).
    auto rank = [](int c) {
        switch (c) {
            case addon::kExitOk: return 0;
            case addon::kExitDownload: return 1;
            case addon::kExitNoSymbols: return 2;
            default: return 3;
        }
    };
    return rank(b) > rank(a) ? b : a;
}

namespace {

struct PdbLookup {
    Download result = Download::Failed;
    std::wstring path;
    bool ours = false;  // in the host's own folder: deleted once used
};

bool Simulated404(const SymbolOptions& opt, const SymbolModule& m) {
    // "*": every module, as for a build Microsoft has not published yet.
    return opt.simulate404 == L"*" || (!opt.simulate404.empty() && EqualsNoCase(opt.simulate404, m.name));
}

// Own cache, then Windhawk's (read only), then the symbol server.
PdbLookup FindPdb(const SymbolOptions& opt,
                  const SymbolModule& m,
                  const CodeView& cv,
                  uint64_t& downloaded,
                  const HttpTimeouts& timeouts = kDownloadTimeouts) {
    PdbLookup r;
    std::wstring id = PdbId(cv);
    if (Simulated404(opt, m)) {
        Log(L"%ls: %ls/%ls treated as not published (--simulate-404)", m.name.c_str(), cv.pdbName.c_str(),
            id.c_str());
        r.result = Download::NotFound;
        return r;
    }
    std::wstring ownDir = JoinPath(JoinPath(JoinPath(opt.dataDir, addon::kSymbolsDir), cv.pdbName), id);
    r.path = JoinPath(ownDir, cv.pdbName);
    if (FileExists(r.path)) {
        r.result = Download::Ok;
        r.ours = true;
        return r;
    }
    std::wstring wh = JoinPath(JoinPath(JoinPath(WindhawkSymbolsDir(), cv.pdbName), id), cv.pdbName);
    if (!opt.noWindhawkCache && FileExists(wh)) {
        Log(L"%ls: using Windhawk's cached %ls", m.name.c_str(), cv.pdbName.c_str());
        r.path = wh;
        r.result = Download::Ok;
        return r;
    }
    if (opt.noDownload) {
        Log(L"%ls: %ls/%ls not cached and downloads are off", m.name.c_str(), cv.pdbName.c_str(), id.c_str());
        r.result = Download::Failed;
        return r;
    }
    CreateDirs(ownDir);
    auto t0 = std::chrono::steady_clock::now();
    uint64_t bytes = 0;
    r.result = DownloadSymbolFile(cv.pdbName, id, r.path, kMaxPdbBytes, downloaded, opt.progress, bytes, timeouts);
    if (r.result != Download::Ok) {
        RemoveEmptyDirsUpTo(ownDir, opt.dataDir);
        return r;
    }
    downloaded += bytes;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
    Log(L"%ls: downloaded %ls, %llu bytes in %lld ms", m.name.c_str(), cv.pdbName.c_str(), bytes,
        (long long)ms.count());
    r.ours = true;
    return r;
}

// A PDB in our own folder only ever came from the symbol server; once the offsets
// exist it is not needed. A broken one goes too, so the next try downloads it again.
void DropOwnPdb(const PdbLookup& p, const std::wstring& dataDir) {
    if (!p.ours) return;
    DeleteFileW(p.path.c_str());
    RemoveEmptyDirsUpTo(DirName(p.path), dataDir);
}

// The files that only mean something while this build has no real offsets.
void DropPortFiles(const std::wstring& offsetsDir, const std::wstring& key) {
    for (const wchar_t* ext : {kPortedExt, kPortFailExt, kQuarantinedExt})
        DeleteFileW(JoinPath(offsetsDir, key + ext).c_str());
}

class Preparer {
public:
    Preparer(const SymbolOptions& opt, const std::vector<std::wstring>& names)
        : opt_(opt), names_(names), wanted_(names.begin(), names.end()),
          offsetsDir_(JoinPath(opt.dataDir, addon::kOffsetsDir)) {
        // Only its deny lines matter here; the porter reports a broken file.
        ReadPortSources(DirName(opt.symbolList), sources_);
    }

    // kExitOk or this module's failure; kSymbolsStopped to stop.
    int Module(const SymbolModule& m, ModuleReport& rep);

    uint64_t downloaded = 0;
    bool pdbMissing = false;   // a 404 that porting did not cover
    bool portCrashed = false;  // a 404 on a build that is quarantined

private:
    int Real(const SymbolModule& m,
             const CodeView& cv,
             const PdbLookup& pdb,
             const std::wstring& offPath,
             const OffsetsFile* ported,
             ModuleReport& rep);
    int ProbePorted(const SymbolModule& m, const CodeView& cv, const std::wstring& offPath,
                    const OffsetsFile& ported, ModuleReport& rep);
    int Port(const SymbolModule& m, const CodeView& cv, ModuleReport& rep);
    void Describe(const OffsetsFile& table, ModuleReport& rep) const;

    const SymbolOptions& opt_;
    const std::vector<std::wstring>& names_;
    std::unordered_set<std::wstring> wanted_;
    std::wstring offsetsDir_;
    PortSources sources_;
    bool probeOutOfReach_ = false;  // a real-PDB check failed on the network in this run
};

void Preparer::Describe(const OffsetsFile& table, ModuleReport& rep) const {
    if (!PillSymbolModule(rep.module)) return;
    rep.unavailable =
        std::none_of(table.entries.begin(), table.entries.end(), [](const auto& e) { return e.second.has_value(); });
    if (EqualsNoCase(rep.module, L"Taskbar.View.dll")) {
        // A generic WinRT helper in both images does not identify a tray.
        rep.embeddedTray = std::any_of(table.entries.begin(), table.entries.end(), [](const auto& e) {
            return e.second && e.first.contains(L"winrt::SystemTray::implementation::");
        });
    } else if (EqualsNoCase(rep.module, L"taskbar.dll")) {
        // Only the primary root has mandatory names. Never promote an
        // optional alternate to a requirement, or look for it in every DLL.
        std::string meta;
        if (!ReadFileBytes(JoinPath(DirName(opt_.symbolList), kSymbolsMeta), meta)) return;
        auto required = ParseSymbolsMeta(meta, names_);
        rep.incompleteRoot = false;
        for (size_t i = 0; i < names_.size(); ++i) {
            if (required[i] && std::none_of(table.entries.begin(), table.entries.end(),
                                            [&](const auto& e) { return e.first == names_[i] && e.second; })) {
                rep.incompleteRoot = true;
                break;
            }
        }
    }
}

int Preparer::Module(const SymbolModule& m, ModuleReport& rep) {
    rep.module = m.name;
    CodeView cv;
    DWORD attributes = GetFileAttributesW(m.path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        DWORD err = GetLastError();
        // Missing XAML package components are normal. Without taskbar.dll
        // itself only independent features remain. An inaccessible or
        // malformed DLL is not an absent module.
        if (attributes == INVALID_FILE_ATTRIBUTES && (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) &&
            PillSymbolModule(m.name)) {
            rep.unavailable = EqualsNoCase(m.name, L"taskbar.dll");
            Log(L"%ls: not packaged separately; skipping", m.name.c_str());
            return addon::kExitOk;
        }
        Log(L"%ls: not found at %ls", m.name.c_str(), m.path.c_str());
        return addon::kExitNoSymbols;
    }
    if (!ReadCodeView(m.path, cv)) {
        Log(L"%ls: no RSDS record", m.name.c_str());
        return addon::kExitNoSymbols;
    }
    rep.key = ModuleKey(m.name, cv);
    std::wstring offPath = JoinPath(offsetsDir_, OffsetsFileName(m.name, cv));
    std::string existing;
    OffsetsFile old;
    if (opt_.dumpDir.empty() && ReadFileBytes(offPath, existing) && ParseOffsets(existing, old) &&
        OffsetsMatch(old, m.name, cv, names_)) {
        std::wstring stale = PortedStale(offsetsDir_, rep.key, m.name, sources_);
        if (stale.empty()) {
            Describe(old, rep);
            if (!FileExists(JoinPath(offsetsDir_, rep.key + kPortedExt))) {
                Log(L"%ls: offsets for %ls already there", m.name.c_str(), PdbId(cv).c_str());
                return addon::kExitOk;
            }
            return ProbePorted(m, cv, offPath, old, rep);
        }
        // Ported offsets the host no longer trusts go, and the module is resolved or
        // ported again as if they had never been written.
        Log(L"%ls: dropping the ported offsets for %ls: %ls", m.name.c_str(), PdbId(cv).c_str(), stale.c_str());
        if (!DropPorted(offsetsDir_, rep.key)) {
            Log(L"%ls: could not delete them (%lu)", m.name.c_str(), GetLastError());
            return addon::kExitDownload;
        }
    }

    PdbLookup pdb = FindPdb(opt_, m, cv, downloaded);
    switch (pdb.result) {
        case Download::Ok:
            return Real(m, cv, pdb, offPath, nullptr, rep);
        case Download::Stopped: return kSymbolsStopped;
        case Download::Failed: return addon::kExitDownload;
        case Download::NotFound:
            if (opt_.deferOptionalPort && PillSymbolModule(m.name) && !EqualsNoCase(m.name, L"taskbar.dll")) {
                pdbMissing = true;
                return addon::kExitDownload;
            }
            return Port(m, cv, rep);
    }
    return addon::kExitError;
}

// Writes the module's real offsets; ported, when given, is what they replace.
int Preparer::Real(const SymbolModule& m,
                   const CodeView& cv,
                   const PdbLookup& pdb,
                   const std::wstring& offPath,
                   const OffsetsFile* ported,
                   ModuleReport& rep) {
    std::unordered_map<std::wstring, DWORD> found;
    std::vector<std::pair<DWORD, std::wstring>> dump;
    bool ok = Resolve(m, cv, pdb.path, &wanted_, found, opt_.dumpDir.empty() ? nullptr : &dump);
    OffsetsFile out;
    if (ok) {
        out.module = Lower(m.name);
        out.timeDateStamp = cv.timeDateStamp;
        out.sizeOfImage = cv.sizeOfImage;
        for (auto& n : names_) {
            auto it = found.find(n);
            out.entries.emplace_back(n, it == found.end() ? std::nullopt : std::optional<DWORD>(it->second));
        }
        ok = WriteFileAtomic(offPath, FormatOffsets(out));
        if (!ok) Log(L"%ls: could not write its offsets file (%lu)", m.name.c_str(), GetLastError());
    }
    if (ok) {
        Describe(out, rep);
        if (ported) {
            size_t differ = 0;
            Log(L"%ls: the real PDB is out; port diff: %ls", m.name.c_str(), PortDiff(*ported, out, differ).c_str());
        }
        // Real offsets first, then the sidecar goes: a stop in between leaves an extra
        // sidecar, which only makes the next start ask for the PDB once more.
        DropPortFiles(offsetsDir_, ModuleKey(m.name, cv));
    }
    if (ok && !opt_.dumpDir.empty() && !WriteDump(opt_.dumpDir, m.name, dump))
        Log(L"%ls: could not write the name dump", m.name.c_str());
    DropOwnPdb(pdb, opt_.dataDir);
    return ok ? addon::kExitOk : addon::kExitError;
}

// Ported offsets that cover every name stay in use until the real PDB turns up, which
// is asked for at most every kPortProbeInterval.
int Preparer::ProbePorted(const SymbolModule& m, const CodeView& cv, const std::wstring& offPath,
                          const OffsetsFile& ported, ModuleReport& rep) {
    std::wstring sidecarPath = JoinPath(offsetsDir_, rep.key + kPortedExt);
    std::string text;
    Sidecar sc;
    bool known = ReadFileBytes(sidecarPath, text) && ParseSidecar(text, sc);
    rep.ported = true;
    rep.portedFrom = known ? sc.sourceVersion : L"";
    uint64_t now = NowTicks();
    if ((known && !ProbeDue(sc, now)) || opt_.noDownload) {
        Log(L"%ls: ported offsets for %ls (from %ls) already there", m.name.c_str(), PdbId(cv).c_str(),
            rep.portedFrom.empty() ? L"?" : rep.portedFrom.c_str());
        return addon::kExitOk;
    }
    // A server out of reach for one module is not waited on again for the next: those
    // keep their ported offsets and are asked for at the next start.
    if (probeOutOfReach_) {
        Log(L"%ls: the symbol server was out of reach just now; keeping the ported offsets", m.name.c_str());
        return addon::kExitOk;
    }
    PdbLookup pdb = FindPdb(opt_, m, cv, downloaded, kProbeTimeouts);
    if (pdb.result == Download::Stopped) return kSymbolsStopped;
    if (pdb.result == Download::Ok) {
        if (Real(m, cv, pdb, offPath, &ported, rep) == addon::kExitOk) {
            rep.ported = false;
            rep.portedFrom.clear();
            return addon::kExitOk;
        }
        Log(L"%ls: the real PDB did not resolve; keeping the ported offsets", m.name.c_str());
    } else {
        if (pdb.result == Download::Failed) probeOutOfReach_ = true;
        Log(L"%ls: the real PDB is still %ls; keeping the ported offsets", m.name.c_str(),
            pdb.result == Download::NotFound ? L"not published" : L"out of reach");
    }
    // A simulated 404 says nothing about the server: the next start asks again.
    if (known && !Simulated404(opt_, m)) {
        sc.lastProbe = now;
        if (!WriteFileAtomic(sidecarPath, FormatSidecar(sc)))
            Log(L"%ls: could not update its sidecar", m.name.c_str());
    }
    return addon::kExitOk;
}

int Preparer::Port(const SymbolModule& m, const CodeView& cv, ModuleReport& rep) {
    PortRequest req;
    req.dataDir = opt_.dataDir;
    req.exeDir = DirName(opt_.symbolList);
    req.module = m;
    req.cv = cv;
    req.names = names_;
    req.noDownload = opt_.noDownload;
    req.noWindhawkCache = opt_.noWindhawkCache;
    req.simulated = Simulated404(opt_, m);
    req.progress = opt_.progress;
    req.idle = opt_.idle;
    req.downloaded = &downloaded;
    PortReport pr;
    PortStatus st = PortModule(req, pr);
    if (!pr.detail.empty()) Log(L"%ls: %ls", m.name.c_str(), pr.detail.c_str());
    switch (st) {
        case PortStatus::Written:
            Describe(pr.table, rep);
            rep.ported = true;
            rep.portedFrom = pr.sourceVersion;
            return addon::kExitOk;
        case PortStatus::Stopped: return kSymbolsStopped;
        case PortStatus::Failed: return addon::kExitDownload;
        case PortStatus::Quarantined:
            portCrashed = true;
            return addon::kExitDownload;
        case PortStatus::SourceOffline:
        case PortStatus::Unported:
        case PortStatus::Skipped:
            // Only a confirmed 404 is eligible. Never let a stale file (for
            // example a table from an older mod) reach the runtime unguarded.
            if (!opt_.noDownload && PillSymbolModule(m.name) &&
                GetFileAttributesW(JoinPath(offsetsDir_, rep.key + L".txt").c_str()) == INVALID_FILE_ATTRIBUTES &&
                GetLastError() == ERROR_FILE_NOT_FOUND) {
                rep.unavailable = true;
                rep.retryPdb = true;
                Log(L"%ls: no published or proven addresses; independent features only", m.name.c_str());
                return addon::kExitOk;
            }
            if (st != PortStatus::SourceOffline) pdbMissing = true;
            return addon::kExitDownload;
    }
    return addon::kExitError;
}

}  // namespace

int PrepareSymbols(const SymbolOptions& opt, SymbolReport* report) {
    SymbolReport local;
    SymbolReport& rep = report ? *report : local;
    rep = SymbolReport{};
    // dbghelp.dll is wanted only while a PDB is read, which is over when this returns
    // (often without it ever loading: the offsets are there already). A porting worker
    // left running after a stop may still be inside it; then it stays.
    struct DbgHelpDone {
        ~DbgHelpDone() {
            if (!PortWorkerLeftRunning()) g_dbghelp.Unload();
        }
    } dbgHelpDone;
    // An add-on that hooks no symbols names no modules or lists no names: nothing to
    // look up, download or write, and the report stays empty.
    if (opt.modules.empty()) {
        Log(L"no symbol modules; symbols skipped");
        return addon::kExitOk;
    }
    std::vector<std::wstring> names;
    if (!ReadSymbolList(opt.symbolList, names)) {
        Log(L"%ls is missing", addon::kSymbolList);
        return addon::kExitError;
    }
    if (names.empty()) {
        Log(L"%ls lists no symbols; symbols skipped", addon::kSymbolList);
        return addon::kExitOk;
    }
    if (!CreateDirs(JoinPath(opt.dataDir, addon::kOffsetsDir))) {
        Log(L"could not create the offsets folder (%lu)", GetLastError());
        return addon::kExitError;
    }
    // Every module is tried even after one fails, so what is published gets its
    // offsets now and only the rest waits.
    Preparer p(opt, names);
    int worst = addon::kExitOk;
    bool plainDownload = false;  // a module failed on the network, not on a 404
    for (const SymbolModule& m : opt.modules) {
        ModuleReport mr;
        bool missingBefore = p.pdbMissing, crashedBefore = p.portCrashed;
        int r = p.Module(m, mr);
        if (r == kSymbolsStopped) return kSymbolsStopped;
        if (r == addon::kExitOk && mr.key.empty() && !mr.unavailable) continue;  // absent package component
        mr.exit = r;
        if (r == addon::kExitDownload && p.pdbMissing == missingBefore && p.portCrashed == crashedBefore)
            plainDownload = true;
        rep.modules.push_back(std::move(mr));
        worst = WorstExit(worst, r);
    }
    // The reason that helps most: a quarantine stays until Microsoft publishes, a
    // network failure the user can fix, a missing PDB only waits.
    if (worst == addon::kExitDownload)
        rep.reason = p.portCrashed ? L"portCrashed" : plainDownload ? L"" : p.pdbMissing ? L"pdbMissing" : L"";
    if (opt.progress && p.downloaded) opt.progress(p.downloaded, p.downloaded);
    return worst;
}

}  // namespace host
