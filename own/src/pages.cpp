// SPDX-License-Identifier: GPL-3.0-only
#include "pages.h"

#include <chrono>
#include <future>
#include <memory>
#include <utility>
#include <vector>

#include "../../host/util.h"
#include "chat_request.h"
#include "lineage.h"
#include "popups.h"
#include "process.h"

namespace own::pages {

namespace {

// A light dismiss may finish between button down and the click. A page on another monitor is not a toggle.
std::vector<std::pair<HMONITOR, std::wstring>> g_open;
// The bar's UI thread owns the handles. More than one monitor can have a live usage page.
std::vector<host::Handle> g_usage;

// The bar alone owns the writer. Closing it without sending a request retires the spare,
// even if the bar exited unexpectedly. Each page keeps its own PID, tickets and workers.
struct Spare {
    host::Handle process, writer;
    DWORD createError = MAXDWORD;
};
std::future<Spare> g_starting;
Spare g_spare;
DWORD g_lastPrepare = MAXDWORD;

struct Preparation {
    std::wstring program = popups::PagesProgram(), data;
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    std::promise<Spare> result;
};

DWORD WINAPI PreparePage(void* data) {
    std::unique_ptr<Preparation> job(static_cast<Preparation*>(data));
    HANDLE read, write;
    Spare spare;
    if (CreatePipe(&read, &write, nullptr, kPageCommandBytes)) {
        host::Handle reader(read);
        spare.writer.Reset(write);
        const auto arguments =
            L"--wait " + std::to_wstring(UINT_PTR(read)) + L" \"" + job->data + L"\" " + std::to_wstring(job->dpi);
        spare.process.Reset(lineage::Inherit(read, job->program, arguments, nullptr, &spare.createError));
    }
    job->result.set_value(std::move(spare));
    return 0;
}

void CollectSpare() {
    if (g_starting.valid() && g_starting.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        g_spare = g_starting.get();
        g_lastPrepare = g_spare.createError;
    }
    if (!g_spare.process || WaitForSingleObject(g_spare.process.get(), 0) != WAIT_TIMEOUT) g_spare = {};
}

bool Ready(DWORD process) {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, kPageClass, nullptr));) {
        DWORD pid = 0;
        if (GetWindowThreadProcessId(w, &pid) && pid == process && IsWindowVisible(w)) return true;
    }
    return false;
}

host::Handle StartPage(const std::wstring& arguments, FolderPress* press) {
    CollectSpare();
    if (press) {
        press->prepare = g_lastPrepare;
        press->route = g_starting.valid() ? L"cold-pending" : L"cold";
    }
    if (g_spare.process) {
        auto spare = std::exchange(g_spare, {});
        if (press) press->route = Ready(GetProcessId(spare.process.get())) ? L"ready" : L"loading";
        const auto line = L"PillPages " + arguments;
        const size_t bytes = (line.size() + 1) * sizeof(wchar_t);
        DWORD sent = 0;
        if (press) press->sent = folder_timing::Now();
        if (bytes <= kPageCommandBytes && WriteFile(spare.writer.get(), line.c_str(), DWORD(bytes), &sent, nullptr) &&
            sent == bytes)
            return std::move(spare.process);
        if (press) press->route = L"retry";
    }
    if (press) press->sent = folder_timing::Now();
    return host::Handle(StartProgram(popups::PagesProgram(), arguments));
}

bool UsageAnchor(HWND pill) {
    wchar_t name[ARRAYSIZE(kPillClass) + 1];
    return GetWindowThreadProcessId(pill, nullptr) == GetCurrentThreadId() &&
           GetClassNameW(pill, name, ARRAYSIZE(name)) && !wcscmp(name, kPillClass);
}

std::wstring TitleOf(Page page, const std::wstring& name) {
    return std::to_wstring(int(page)) + L" " + name;
}

std::wstring Caption(HWND page) {
    std::wstring title(GetWindowTextLengthW(page) + 1, L'\0');
    title.resize(GetWindowTextW(page, title.data(), int(title.size())));
    return title;
}

}  // namespace

void FolderPress::Begin(const std::wstring& id, DWORD release, DWORD held) {
    pressed = folder_timing::Now();
    sent = 0;
    folder = folder_timing::Tag(id);
    CollectSpare();
    start = release;
    hold = held;
    prepare = g_lastPrepare;
    route = L"lookup";
}

void FolderPress::Repeated() const {
    FolderPress copy = *this;
    copy.hold = 0;
    copy.start = GetTickCount();
    copy.Finish(L"already-opening", copy.start);
}

void FolderPress::Finish(PCWSTR outcome, DWORD tick, const folder_timing::Timing& timing) {
    if (!route) return;
    host::Log(L"folder route=%ls prepare=%ls outcome=%ls hold=%lu ms=%lu folder=%04x%ls", route,
              prepare == MAXDWORD ? L"none" : std::to_wstring(prepare).c_str(), outcome, hold, tick - start, folder,
              timing.Text(pressed, sent).c_str());
    route = nullptr;
}

void Prepare(const std::wstring& data, UINT dpi, bool retry) {
    // The clock can replace a failed or exited spare twice between explicit requests.
    static unsigned retries = 0;
    if (!retry) retries = 0;
    CollectSpare();
    if (g_starting.valid() || g_spare.process) return;
    if (retry) {
        if (retries >= 2) return;
        ++retries;
    }
    // Post both handles as one result. No pill, including a retiring one, waits for CreateProcess.
    auto* job = new Preparation;
    job->data = data;
    job->dpi = dpi;
    g_starting = job->result.get_future();
    if (!QueueUserWorkItem(PreparePage, job, WT_EXECUTEDEFAULT)) {
        delete job;
        g_starting = {};
    }
}

bool UsageChild(DWORD pid) {
    for (const auto& child : g_usage)
        if (pid && GetProcessId(child.get()) == pid && WaitForSingleObject(child.get(), 0) == WAIT_TIMEOUT) return true;
    return false;
}

void ReapUsage() {
    std::erase_if(g_usage, [](const auto& child) { return WaitForSingleObject(child.get(), 0) != WAIT_TIMEOUT; });
}

void Pressed() {
    g_open.clear();
    popups::VisitOpen(popups::kPage, nullptr, 0, [](HWND page, HMONITOR screen) {
        // One that is on its way out counts as closed: this press opens it again.
        if (!GetPropW(page, popups::kLeaving)) g_open.emplace_back(screen, Caption(page));
        return false;
    });
}

DWORD Open(HWND bar,
           const Options& options,
           Page page,
           Edge edge,
           RECT button,
           const std::wstring& what,
           const std::wstring& name,
           FolderPress* press,
           const std::wstring& windows) {
    ReapUsage();
    // A notification is not a second press. It must never toggle a live page closed.
    const bool show = page == Page::kShowUsage;
    if (show) page = Page::kUsage;
    const std::wstring title = TitleOf(page, name);
    const HMONITOR monitor = MonitorFromRect(&button, MONITOR_DEFAULTTONEAREST);
    const auto pressed = std::exchange(g_open, {});
    if (!monitor || !bar) return 0;
    DWORD existing = 0;
    if (popups::VisitOpen(popups::kPage, monitor, 0, [&](HWND window, HMONITOR screen) {
            if (Caption(window) != title || GetPropW(window, popups::kLeaving)) return false;
            if (show) {
                if (GetPropW(window, chat_request::kPill) != bar) return false;
                GetWindowThreadProcessId(window, &existing);
                return true;
            }
            popups::RequestClose(window, screen);
            return true;
        })) {
        if (press) press->Finish(L"toggle");
        return existing;
    }
    // A chat notification has no button press and may reuse the matching page above.
    if (show) popups::Close(monitor);
    for (const auto& [screen, before] : pressed)
        if (!show && screen == monitor && before == title) {
            if (press) press->Finish(L"toggle");
            return 0;
        }
    constexpr const wchar_t* kPages[] = {L"folder", L"folder-menu", L"app", L"usage", L"song", L"call"};
    constexpr const wchar_t* kEdges[] = {L"bottom", L"top", L"left", L"right"};
    std::wstring arguments = std::wstring(kPages[int(page)]) + L" " + kEdges[int(edge)];
    for (LONG n : {button.left, button.top, button.right, button.bottom}) arguments += L" " + std::to_wstring(n);
    arguments += L" \"" + options.data + L"\" \"" + options.usageFile + L"\" \"" + title + L"\" \"" + what + L"\"";
    arguments += L" " + std::to_wstring(UINT_PTR(bar)) + L" " + std::to_wstring(GetCurrentProcessId());
    // A cold helper can outlive the press that requested it. Publish the ticket before
    // either the pipe write or CreateProcess lets the helper examine its owner.
    static UINT_PTR ticket = 0;
    if (!SetPropW(bar, popups::kTicket, HANDLE(++ticket))) return 0;
    arguments += L" " + std::to_wstring(ticket);
    // A cold start has the quoted program in front. Without the list the page looks for the windows itself.
    constexpr size_t kProgramChars = MAX_PATH + 3;
    if (!windows.empty() && arguments.size() + windows.size() + 3 < kPageCommandChars - kProgramChars)
        arguments += L" \"" + windows + L"\"";
    host::Handle process = StartPage(arguments, press);
    if (!process) {
        RemovePropW(bar, popups::kTicket);
        return 0;
    }
    // Only the page started by this press may take the keyboard.
    const DWORD pid = GetProcessId(process.get());
    if (pid && page == Page::kUsage && UsageAnchor(bar)) g_usage.push_back(std::move(process));
    if (pid) AllowSetForegroundWindow(pid);
    return pid;
}

}  // namespace own::pages
