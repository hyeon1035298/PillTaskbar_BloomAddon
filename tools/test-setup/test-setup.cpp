// SPDX-License-Identifier: GPL-3.0-only
//
// One file that puts a test build of an add-on into a tester's Bloom, made by
// tools/make-test-setup.sh. The build's files are compiled in (payload.h, #embed).
// It goes where Bloom keeps downloaded versions, <local>\Bloom\addon-downloads\<id>\<version>:
// Bloom runs the highest version there (AddonStore.SourceDir), so a later release
// takes over by itself. Bloom quits first and starts again afterwards, which stops
// the running version and starts this one. Run again, it offers to take the test
// build away, and Bloom goes back to the version it had. What it did goes into
// test-setup.log beside the add-on's runtime.log, for the tester to send with it.

#include <windows.h>
#include <tlhelp32.h>

#include <string>
#include <vector>

#include "payload.h"  // kAddonId, kAddonVersion, kFiles

// The name Bloom runs under. A check of this setup builds it with another
// (-DBLOOM_EXE='L"FakeBloom.exe"'), so the Bloom running on that PC is never asked to quit.
#ifndef BLOOM_EXE
#define BLOOM_EXE L"Bloom.exe"
#endif

namespace {

constexpr wchar_t kTitle[] = L"PillTaskbar 시험판";
constexpr DWORD kQuitWaitMs = 20000;  // Bloom saves on --quit; after this it is ended

std::wstring g_log;  // test-setup.log once the add-on's folder is known

// One line into test-setup.log (UTF-8, with the time). Nothing when it can't be written.
void Note(const std::wstring& line) {
    if (g_log.empty()) {
        return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t stamp[32];
    wsprintfW(stamp, L"%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring text = stamp + line + L"\r\n";
    int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string bytes(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), bytes.data(), size, nullptr, nullptr);
    HANDLE f = CreateFileW(g_log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(f, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
    CloseHandle(f);
}

std::wstring Num(unsigned long n) {
    wchar_t buf[16];
    wsprintfW(buf, L"%lu", n);
    return buf;
}

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(buf, n) : std::wstring();
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

int Ask(const std::wstring& text, UINT flags) {
    return MessageBoxW(nullptr, text.c_str(), kTitle, flags | MB_SETFOREGROUND);
}

// A running Bloom.exe: held open (null when it can't be opened) to wait for its end.
struct Proc {
    DWORD pid;
    HANDLE handle;
    std::wstring path;
};

// Every running Bloom.exe, wherever it was started from (the setup's install, a local
// one, the portable zip). Waiting and reading its path is allowed even on one run as
// administrator; ending it is not, so that is asked for only when it is needed.
std::vector<Proc> RunningBlooms() {
    std::vector<Proc> found;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return found;
    }
    DWORD session = 0, theirs = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    PROCESSENTRY32W pe{.dwSize = sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        // another signed-in user's Bloom is theirs
        if (_wcsicmp(pe.szExeFile, BLOOM_EXE) != 0 ||
            (ProcessIdToSessionId(pe.th32ProcessID, &theirs) && theirs != session)) {
            continue;
        }
        Proc p{pe.th32ProcessID,
               OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pe.th32ProcessID),
               {}};
        wchar_t path[MAX_PATH];
        DWORD size = MAX_PATH;
        if (p.handle && QueryFullProcessImageNameW(p.handle, 0, path, &size)) {
            p.path.assign(path, size);
        }
        found.push_back(p);
    }
    CloseHandle(snap);
    return found;
}

// The Bloom to ask and start: the one running, else the setup's install, else a
// local one (Bloom's tools\install.ps1).
std::wstring BloomExe(const std::wstring& local, const std::vector<Proc>& running) {
    for (const auto& p : running) {
        if (!p.path.empty()) {
            return p.path;
        }
    }
    for (const wchar_t* sub : {L"\\BloomLauncher\\current\\" BLOOM_EXE, L"\\Programs\\Bloom\\" BLOOM_EXE}) {
        if (Exists(local + sub)) {
            return local + sub;
        }
    }
    return {};
}

bool Start(const std::wstring& exe, const wchar_t* args, HANDLE* process = nullptr) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    STARTUPINFOW si{.cb = sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    if (process) {
        *process = pi.hProcess;
    } else {
        CloseHandle(pi.hProcess);
    }
    return true;
}

// Bloom asked to quit as its own install script asks it (--quit: it saves and asks
// nothing), and each one still there after kQuitWaitMs ended. False when one stays:
// a Bloom run as administrator hears neither from here.
bool QuitBloom(const std::wstring& exe, const std::vector<Proc>& running) {
    if (running.empty()) {
        Note(L"quit: no Bloom running");
        return true;
    }
    HANDLE asker = nullptr;
    if (Start(exe, L"--quit", &asker)) {
        WaitForSingleObject(asker, kQuitWaitMs);
        CloseHandle(asker);
        Note(L"quit: asked " + exe);
    } else {
        Note(L"quit: --quit not started, error " + Num(GetLastError()));
    }
    ULONGLONG until = GetTickCount64() + kQuitWaitMs;
    bool all = true;
    for (const auto& p : running) {
        std::wstring who = L"quit: pid " + Num(p.pid);
        if (!p.handle) {
            Note(who + L" not opened, left running");
            all = false;
            continue;
        }
        ULONGLONG now = GetTickCount64();
        if (WaitForSingleObject(p.handle, now < until ? (DWORD)(until - now) : 0) == WAIT_OBJECT_0) {
            Note(who + L" ended");
        } else {
            HANDLE end = OpenProcess(PROCESS_TERMINATE, FALSE, p.pid);
            DWORD error = end ? 0 : GetLastError();
            if (end && TerminateProcess(end, 1) && WaitForSingleObject(p.handle, 5000) == WAIT_OBJECT_0) {
                Note(who + L" ended by force");
            } else {
                Note(who + L" still running, error " + Num(error ? error : GetLastError()));
                all = false;
            }
            if (end) {
                CloseHandle(end);
            }
        }
        CloseHandle(p.handle);
    }
    return all;
}

// A version folder and the files in it (it has no subfolders).
bool RemoveFolder(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                std::wstring f = dir + L"\\" + fd.cFileName;
                SetFileAttributesW(f.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(f.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(dir.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool WriteAll(const std::wstring& path, const unsigned char* data, size_t size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    bool ok = WriteFile(f, data, (DWORD)size, &written, nullptr) && written == size;
    CloseHandle(f);
    return ok;
}

// Into a staging folder beside the target, then renamed in: Bloom never finds half a
// version. Returns 0 or the error.
DWORD Install(const std::wstring& target) {
    std::wstring staging = target + L".tmp";
    RemoveFolder(staging);
    if (!CreateDirectoryW(staging.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return GetLastError();
    }
    for (const auto& file : kFiles) {
        if (!WriteAll(staging + L"\\" + file.name, file.data, file.size)) {
            DWORD error = GetLastError();
            RemoveFolder(staging);
            return error ? error : ERROR_WRITE_FAULT;
        }
    }
    if (Exists(target) && !RemoveFolder(target)) {
        DWORD error = GetLastError();
        RemoveFolder(staging);
        return error;
    }
    if (!MoveFileW(staging.c_str(), target.c_str())) {
        DWORD error = GetLastError();
        RemoveFolder(staging);
        return error;
    }
    return 0;
}

// A test build's folder: a version ending in -t and digits (0.4.6-t01).
bool IsTestBuild(const std::wstring& name) {
    size_t t = name.rfind(L"-t");
    if (t == std::wstring::npos || t + 2 >= name.size()) {
        return false;
    }
    for (size_t i = t + 2; i < name.size(); i++) {
        if (name[i] < L'0' || name[i] > L'9') {
            return false;
        }
    }
    return true;
}

// The test builds in `downloads` other than `keep` (an earlier setup's), so the one
// put in runs alone and taking it away leaves Bloom on its release. 0 or the first error.
DWORD RemoveOtherTests(const std::wstring& downloads, const std::wstring& keep) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((downloads + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    DWORD first = 0;
    do {
        std::wstring name = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsTestBuild(name) || name == keep) {
            continue;
        }
        DWORD error = RemoveFolder(downloads + L"\\" + name) ? 0 : GetLastError();
        Note(L"removed test build " + name + (error ? L", error " + Num(error) : L""));
        if (error && !first) {
            first = error;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return first;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::wstring local = Env(L"LOCALAPPDATA");
    std::wstring data = local + L"\\Bloom";
    std::wstring addon = data + L"\\addons\\" + kAddonId;
    auto running = RunningBlooms();
    std::wstring exe = local.empty() ? std::wstring() : BloomExe(local, running);
    if (!local.empty() && Exists(addon)) {
        g_log = addon + L"\\test-setup.log";
    }
    Note(std::wstring(L"test-setup ") + kAddonVersion + L", Bloom " + (exe.empty() ? L"not found" : exe));
    for (const auto& p : running) {
        Note(L"running: pid " + Num(p.pid) + L" " + (p.path.empty() ? L"(path not read)" : p.path));
    }
    if (exe.empty() || !Exists(addon)) {
        Ask(L"Bloom이나 PillTaskbar 애드온을 찾지 못했습니다.\n\nBloom 설정에서 PillTaskbar를 켠 뒤 다시 실행해 "
            L"주세요.",
            MB_OK | MB_ICONWARNING);
        return 1;
    }
    std::wstring downloads = data + L"\\addon-downloads\\" + kAddonId;
    std::wstring target = downloads + L"\\" + kAddonVersion;

    bool remove = false;
    if (Exists(target)) {
        int answer = Ask(std::wstring(L"PillTaskbar 시험판 ") + kAddonVersion +
                             L"이 이미 설치되어 있습니다.\n\n예를 누르면 다시 설치합니다.\n아니요를 누르면 시험판을 "
                             L"모두 지우고 원래 버전으로 돌아갑니다.",
                         MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL) {
            Note(L"cancelled");
            return 0;
        }
        remove = answer == IDNO;
    } else if (Ask(std::wstring(L"PillTaskbar 시험판 ") + kAddonVersion +
                       L"을 설치할까요?\n\nBloom이 잠시 종료되었다가 다시 시작됩니다.",
                   MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) {
        Note(L"cancelled");
        return 0;
    }

    bool quit = QuitBloom(exe, running);
    DWORD error = 0;
    if (remove) {
        error = RemoveOtherTests(downloads, L"");  // this one too
    } else {
        CreateDirectoryW((data + L"\\addon-downloads").c_str(), nullptr);
        CreateDirectoryW(downloads.c_str(), nullptr);
        error = Install(target);
        if (!error) {
            error = RemoveOtherTests(downloads, kAddonVersion);
        }
    }
    Note(std::wstring(remove ? L"remove: " : L"install: ") + (error ? L"error " + Num(error) : L"done"));
    // Back in the tray as at sign-in (--autostart), whatever happened above; not while
    // the old one still runs, which this start would only hand over to.
    bool started = quit && Start(exe, L"--autostart");
    Note(!quit     ? L"start: skipped, Bloom still running"
         : started ? L"start: --autostart"
                   : L"start: failed, error " + Num(GetLastError()));

    std::wstring files =
        L"\n\n작업표시줄을 확인한 뒤 아래 폴더의 runtime.log와 test-setup.log를 보내 주세요. 이 창에서 "
        L"Ctrl+C를 누르면 내용이 복사됩니다.\n\n" +
        addon;
    std::wstring text;
    if (error) {
        text = std::wstring(remove ? L"시험판을 지우지 못했습니다" : L"시험판을 설치하지 못했습니다") + L" (오류 " +
               Num(error) + L")." + files;
    } else if (!quit) {
        text = std::wstring(remove ? L"시험판을 지웠지만" : L"시험판을 설치했지만") +
               L" 실행 중인 Bloom을 끄지 못했습니다. Bloom이 관리자 권한으로 실행 중일 수 있습니다.\n\nBloom을 "
               L"종료했다가 다시 켜 주세요. PC를 다시 시작해도 됩니다." +
               (remove ? L"" : L" 그때 시험판이 적용됩니다." + files);
    } else if (remove) {
        text = L"시험판을 지웠습니다. Bloom이 원래 버전으로 다시 시작됩니다.";
    } else {
        text = L"설치했습니다. Bloom이 다시 시작되면 작업표시줄이 바뀝니다." + files;
    }
    if (quit && !started) {
        text += L"\n\nBloom을 다시 시작하지 못했습니다. 시작 메뉴에서 Bloom을 직접 열어 주세요.";
    }
    Ask(text, MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
    return error ? 1 : 0;
}
