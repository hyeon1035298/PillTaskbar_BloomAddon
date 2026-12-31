// SPDX-License-Identifier: GPL-3.0-only
// The pill taskbar as a program of its own. It puts no code into another process, needs no symbols and downloads
// nothing.
//
// Usage: PillBar.exe [options]     show the taskbar; an instance that runs already hands over to this one
//        PillBar.exe --stop        give Windows its taskbar back and leave
//        PillBar.exe --unveil      give Windows its taskbar back, whatever became of the other processes
//        --owner <pid>             leave when the add-on host ends
//        PillBar.exe --probe       read Windows' taskbar and say how much of it was understood
// It is set up by the add-on's own settings (settings.h). Options go over them:
//        --bloom-local <folder>    another Bloom's local folder, with the add-on's settings in it
//        --data <folder>           other settings than the installed add-on's; ai-usage.json is in it too
//        --edge bottom|top|left|right  --style default|dew  --light  --no-glass  --hide  --pin id;id;...  --no-ask
//        drills add --no-launch and --picture file.bmp
// Used by the program itself: --fetch <size> <folders> [ids], --deaths <count>
//
// Starting, stopping and restoring on the interactive desktop all require --live.
#include <windows.h>
#include <shellapi.h>

#include <functional>
#include <string>
#include <vector>

#include "../../host/util.h"
#include "addon_protocol.h"
#include "bar.h"
#include "fetch.h"
#include "guard.h"
#include "names.h"
#include "process.h"
#include "settings.h"
#include "windows_bar.h"

namespace {

bool NeedsLive() {
    const std::wstring name = own::DesktopName();
    if (name.empty() || !_wcsicmp(name.c_str(), own::kDesktop)) return true;
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return true;
    wchar_t visible[128];
    DWORD needed;
    const bool same = !GetUserObjectInformationW(input, UOI_NAME, visible, sizeof(visible), &needed) ||
                      !_wcsicmp(name.c_str(), visible);
    CloseDesktop(input);
    return same;
}

DWORD OwnerId(const std::wstring& value) {
    DWORD result = 0;
    for (wchar_t ch : value) {
        if (ch < L'0' || ch > L'9') return 0;
        const DWORD digit = DWORD(ch - L'0');
        if (result > (MAXDWORD - digit) / 10) return 0;
        result = result * 10 + digit;
    }
    return result;
}

std::vector<std::wstring> Split(const std::wstring& text) {
    std::vector<std::wstring> parts;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find(L';', at);
        if (end == text.npos) end = text.size();
        if (end > at) parts.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return parts;
}

}  // namespace

int main() {
    int count = 0;
    wchar_t** given = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!given) return own::kFailed;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    own::Start start;
    int fetchSize = 0;
    bool live = false, stop = false, unveil = false;
    std::vector<std::wstring> rest;
    std::vector<std::function<void(own::Options&)>> changes;  // what the command line says of the settings
    std::wstring data, bloomLocal;
    for (int i = 1; i < count; i++) {
        const std::wstring a = given[i];
        auto next = [&] { return i + 1 < count ? std::wstring(given[++i]) : std::wstring(); };
        std::wstring kept = a;
        auto quoted = [&] {
            const std::wstring value = next();
            kept += L" \"" + value + L"\"";
            return value;
        };
        if (a == L"--probe") return own::fetch::Probe();
        if (a == L"--stop" || a == L"--unveil") {
            stop |= a == L"--stop";
            unveil |= a == L"--unveil";
            continue;
        }
        if (a == L"--deaths") {
            start.deaths = _wtoi(next().c_str());
            continue;
        }
        if (a == L"--fetch") {
            fetchSize = _wtoi(next().c_str());
            continue;
        }
        if (a == L"--owner") {
            if (start.owner || !(start.owner = OwnerId(next())) || start.owner == GetCurrentProcessId())
                return own::kRefused;
            kept += L" " + std::to_wstring(start.owner);
        } else if (a == L"--data")
            data = quoted();
        else if (a == L"--bloom-local")
            bloomLocal = quoted();
        else if (a == L"--edge")
            changes.push_back([edge = quoted()](own::Options& o) {
                o.windowsEdge = edge == L"windows";
                o.edge = own::EdgeNamed(edge);
            });
        else if (a == L"--style")
            changes.push_back(
                [style = bloom::StyleOf(std::wstring_view(quoted()))](own::Options& o) { o.style = style; });
        else if (a == L"--picture")
            changes.push_back([file = quoted()](own::Options& o) { o.picture = file; });
        else if (a == L"--pin")
            start.pinned = Split(quoted());
        else if (a == L"--light")
            changes.push_back([](own::Options& o) { o.dark = false; });
        else if (a == L"--no-glass")
            changes.push_back([](own::Options& o) { o.glass = false; });
        else if (a == L"--hide")
            changes.push_back([](own::Options& o) { o.hides = true; });
        else if (a == L"--no-launch")
            changes.push_back([](own::Options& o) { o.launches = false; });
        else if (a == L"--no-ask")
            start.askForIcons = false;
        else if (a == L"--live")
            live = true;
        else {
            rest.push_back(a);
            continue;
        }
        start.arguments += (start.arguments.empty() ? L"" : L" ") + kept;
    }
    LocalFree(given);
    if (stop || unveil) {
        if ((!live && NeedsLive()) || (stop && unveil) || fetchSize) return own::kRefused;
        if (unveil) return own::windows_bar::BringBack() ? own::kStopped : own::kFailed;
        HWND running = own::FindRunning();
        DWORD pid = 0;
        if (!running || !GetWindowThreadProcessId(running, &pid)) return own::kFailed;
        own::guard::RequestStop(pid);
        return PostMessageW(running, own::kMsgStop, 0, 0) ? own::kStopped : own::kFailed;
    }
    if (fetchSize) {
        const std::wstring folders = rest.empty() ? L"" : rest.front();
        if (!rest.empty()) rest.erase(rest.begin());
        return own::fetch::Run(fetchSize, folders, rest);
    }
    if (!live && NeedsLive()) return own::kRefused;
    start.read = [live, data, bloomLocal, changes] {
        own::Options options;
        options.roaming = live && data.empty();
        own::settings::Locate(options, bloomLocal);
        if (!data.empty()) {
            options.data = data;
            options.usageFile = data + L"\\ai-usage.json";
        }
        own::settings::Read(options);
        for (const auto& change : changes) change(options);
        return options;
    };
    start.options = start.read();
    if (!start.options.data.empty()) host::OpenLog(start.options.data, addon::kRuntimeLog);
    return own::RunBar(start);
}
