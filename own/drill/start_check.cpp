// SPDX-License-Identifier: GPL-3.0-only
// The real Pill procedure and provider on a private desktop. No application, launcher or shell is linked.
#include <cstdio>
#include "child.h"
#include "access.cpp"

namespace {
using namespace own;
using launcher::Action;
int checks, failures, probes, blooms, starts;
DWORD desktop = 1;
LSTATUS status = ERROR_SUCCESS;
HWND shown;
UINT_PTR pending;
std::vector<Action> actions;
FILE* report;

LSTATUS Registry(HKEY key, LPCWSTR path, LPCWSTR name, DWORD flags, LPDWORD, PVOID value, LPDWORD size) {
    if (key != HKEY_CURRENT_USER || wcscmp(path, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced") ||
        wcscmp(name, L"TaskbarSd") || flags != RRF_RT_REG_DWORD || *size != sizeof(DWORD))
        drill::Forbidden();
    if (status == ERROR_SUCCESS) *static_cast<DWORD*>(value) = desktop;
    return status;
}

void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        fprintf(report, "FAIL %d %s\n", checks, what);
        fflush(report);
    }
}
}  // namespace

#undef RegGetValueW
#define RegGetValueW Registry
#include "settings.cpp"

namespace own::launcher {
HWND BloomWindow() {
    return shown;
}
void Shell(Action action, HMONITOR monitor, HWND source, UINT_PTR ticket, std::shared_ptr<SignPress>) {
    if (!monitor || !source || drill::Pid(source) != GetCurrentProcessId()) drill::Forbidden();
    if (action == Action::kCheckSearch) {
        ++probes;
        pending = ticket;
    } else {
        actions.push_back(action);
    }
}
void ShowStart() {
    ++starts;
}
void ShowBloom() {
    ++blooms;
}
void Run(const std::wstring&) {
    drill::Forbidden();
}
void Open(const std::wstring&) {
    drill::Forbidden();
}
}  // namespace own::launcher

namespace {
int Find(const Pill& pill, Part part) {
    for (int i = 0; i < int(pill.Items().size()); ++i)
        if (pill.Items()[i].part == part) return i;
    return -1;
}

LPARAM Point(const Pill& pill, Part part) {
    const auto& b = pill.Items().at(Find(pill, part)).box;
    return MAKELPARAM(int(b.x + b.w / 2), int(b.y + b.h / 2));
}

void Press(HWND window, LPARAM at, bool right = false) {
    SendMessageW(window, right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, 0, at);
    SendMessageW(window, right ? WM_RBUTTONUP : WM_LBUTTONUP, 0, at);
}

bool Only(Action action) {
    return std::exchange(actions, {}) == std::vector{action};
}

void Accessible(Pill& pill, Part part, PCWSTR id, Action action) {
    int i = Find(pill, part);
    auto provider = winrt::make_self<access::Provider>(pill.Window(), i);
    VARIANT v{};
    auto property = [&](int key) {
        VariantClear(&v);
        return provider->GetPropertyValue(key, &v) == S_OK;
    };
    Check(property(UIA_AutomationIdPropertyId) && v.vt == VT_BSTR && !wcscmp(v.bstrVal, id), "automation id");
    Check(property(UIA_NamePropertyId) && v.vt == VT_BSTR && *v.bstrVal, "name");
    Check(property(UIA_IsKeyboardFocusablePropertyId) && v.boolVal == VARIANT_TRUE, "focusable");
    VariantClear(&v);
    UiaRect r{};
    Check(provider->get_BoundingRectangle(&r) == S_OK && r.width > 0 && r.height > 0, "visible rectangle");
    Check(provider->Invoke() == S_OK, "deferred invoke");
    MSG m{};
    if (PeekMessageW(&m, pill.Window(), access::kRequest, access::kRequest, PM_REMOVE)) DispatchMessageW(&m);
    Check(Only(action), "provider invokes its own target");
}

Options Profile(const std::wstring& root, PCWSTR name) {
    Options o;
    o.data = root + L"\\" + name;
    settings::Read(o);
    o.slides = false;
    o.hideDelay = o.showDelay = 0;
    return o;
}

void Test(const std::wstring& root) {
    const Options hidden = Profile(root, L"hidden"), exposed = Profile(root, L"shown");
    Check(hidden.hideSearch && !exposed.hideSearch && Profile(root, L"numeric").hideSearch &&
              !Profile(root, L"missing").hideSearch,
          "search.hidden: true, false, 1 and schema default");
    status = ERROR_FILE_NOT_FOUND;
    Check(settings::DesktopCorner(), "missing TaskbarSd defaults on");
    status = ERROR_ACCESS_DENIED;
    Check(!settings::DesktopCorner(), "unreadable TaskbarSd fails closed");
    status = ERROR_SUCCESS;
    const auto monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    Shown content;
    content.clock = L"10:54";
    int serial = 0;
    for (auto edge : {Edge::kLeft, Edge::kBottom, Edge::kTop, Edge::kRight}) {
        const bool side = edge == Edge::kLeft || edge == Edge::kRight;
        const int prior = probes;
        desktop = 0;
        {
            Pill pill(++serial, monitor, edge, hidden);
            pill.Show(content);
            Check(pill.HasFrame() && Find(pill, Part::kSearch) < 0 && Find(pill, Part::kDesktop) < 0 && probes == prior,
                  "both hidden: no cell, not even a search request");
        }
        desktop = 1;
        Pill pill(++serial, monitor, edge, exposed);
        pill.Show(content);
        const HWND w = pill.Window();
        Check(probes == prior + 1 && Find(pill, Part::kSearch) < 0, "wait for the native pattern");
        SendMessageW(w, launcher::kSearchReady, pending, FALSE);
        Check(Find(pill, Part::kSearch) < 0, "unsupported shell leaves no dead button");
        pill.Follow();
        const UINT_PTR old = pending;
        pill.Follow();
        SendMessageW(w, launcher::kSearchReady, old, TRUE);
        Check(Find(pill, Part::kSearch) < 0, "ignore reply from an older layout");
        SendMessageW(w, launcher::kSearchReady, pending, TRUE);
        Check(Find(pill, Part::kSearch) == 1 && Find(pill, Part::kDesktop) == 3, "search after start, desktop last");
        const auto start = Point(pill, Part::kStart), search = Point(pill, Part::kSearch);
        const auto end = Point(pill, Part::kDesktop), clock = Point(pill, Part::kClock);
        const auto blank = side ? MAKELPARAM(LOWORD(start), 5) : MAKELPARAM(5, HIWORD(start));
        const int before = blooms;
        shown = HWND(1);
        SendMessageW(w, WM_LBUTTONDOWN, 0, start);
        shown = nullptr;
        SendMessageW(w, WM_LBUTTONUP, 0, start);
        Check(blooms == before, "a launcher dismissed during the press stays closed");
        Press(w, start);
        shown = HWND(1);
        Press(w, start);
        shown = nullptr;
        Check(blooms == before + 2, "one signal each for opening and toggling a foreground launcher");
        Press(w, start, true);
        Check(Only(Action::kStartMenu), "start menu");
        Press(w, blank, true);
        Check(Only(Action::kBarMenu), "blank area");
        Press(w, 0, true);
        SendMessageW(w, WM_RBUTTONDOWN, 0, start);
        SendMessageW(w, WM_RBUTTONUP, 0, blank);
        SendMessageW(w, WM_LBUTTONDOWN, 0, clock);
        SendMessageW(w, WM_LBUTTONUP, 0, end);
        SendMessageW(w, WM_LBUTTONDOWN, 0, search);
        SendMessageW(w, WM_CANCELMODE, 0, 0);
        SendMessageW(w, WM_LBUTTONUP, 0, search);
        Check(actions.empty(), "transparent rim, crossed targets and cancelled releases");
        Press(w, search);
        Check(Only(Action::kSearch), "search");
        Press(w, end);
        Check(Only(Action::kDesktop), "desktop");
        Accessible(pill, Part::kSearch, L"Search", Action::kSearch);
        Accessible(pill, Part::kDesktop, L"ShowDesktop", Action::kDesktop);
        SendMessageW(w, WM_KEYDOWN, VK_HOME, 0);
        SendMessageW(w, WM_KEYDOWN, VK_APPS, 0);
        Check(Only(Action::kStartMenu), "menu key");
        drill::shift = true;
        SendMessageW(w, WM_SYSKEYDOWN, VK_F10, 0);
        drill::shift = false;
        Check(Only(Action::kStartMenu), "shift F10");
        SendMessageW(w, WM_KEYDOWN, side ? VK_DOWN : VK_RIGHT, 0);
        SendMessageW(w, WM_KEYDOWN, VK_RETURN, 0);
        Check(Only(Action::kSearch), "keyboard search");
        SendMessageW(w, WM_KEYDOWN, VK_END, 0);
        SendMessageW(w, WM_KEYDOWN, VK_SPACE, 0);
        SendMessageW(w, WM_KEYDOWN, VK_SPACE, LPARAM(1) << 30);
        Check(Only(Action::kDesktop), "end and space without autorepeat");
        pill.Edit(edit::View::kBar);
        const auto layout = pill.EditParts();
        Check(layout.find("\"start\"") != std::string::npos && layout.find("\"start\"") == layout.rfind("\"start\""),
              "one Start editor target");
        Press(w, search);
        Press(w, blank, true);
        Check(actions.empty(), "no activation while editing");
        pill.Edit(edit::View::kEnd);
        Shown many = content;
        many.signs.push_back({system_signs::Kind::kBell, L"\uE7ED", {}, L"Bell"});
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) drill::Forbidden();
        const int across =
            side ? info.rcMonitor.bottom - info.rcMonitor.top : info.rcMonitor.right - info.rcMonitor.left;
        for (int i = 0; i < across / 40 + 4; ++i)
            many.buttons.push_back({{L"Sample." + std::to_wstring(i), L"Sample"}});
        pill.Show(many);
        SendMessageW(w, WM_KEYDOWN, VK_HOME, 0);
        Check(Find(pill, Part::kSearch) >= 0 && Find(pill, Part::kDesktop) < 0, "first page");
        auto stale = winrt::make_self<access::Provider>(w, Find(pill, Part::kSearch));
        SendMessageW(w, WM_KEYDOWN, VK_END, 0);
        Check(Find(pill, Part::kSearch) < 0 && Find(pill, Part::kDesktop) == int(pill.Items().size()) - 2 &&
                  stale->Invoke() == HRESULT(UIA_E_ELEMENTNOTAVAILABLE),
              "last page and stale provider");
        const auto& d = pill.Items().at(Find(pill, Part::kDesktop)).box;
        const auto& nav = pill.Items().back().box;
        Check(side ? d.Bottom() == nav.y : d.Right() == nav.x, "desktop never covers the page arrow");
        Press(w, Point(pill, Part::kDesktop));
        Check(Only(Action::kDesktop), "last page desktop");
        desktop = 0;
        pill.Follow();
        Check(Find(pill, Part::kDesktop) < 0, "TaskbarSd reread");
        fprintf(report, "edge=%d checks=%d failures=%d\n", int(edge), checks, failures);
        fflush(report);
    }
    desktop = 1;
    Options o = exposed;
    o.start = StartButton::kHidden;
    o.hides = true;
    Pill hiddenPill(++serial, monitor, Edge::kBottom, o);
    hiddenPill.Show(content);
    SendMessageW(hiddenPill.Window(), launcher::kSearchReady, pending, TRUE);
    Check(Find(hiddenPill, Part::kStart) < 0 && Find(hiddenPill, Part::kSearch) == 0, "hidden Start is independent");
    hiddenPill.Invoke(0);
    hiddenPill.Invoke(Find(hiddenPill, Part::kDesktop));
    Check(actions.empty(), "hidden bar");
    hiddenPill.Reveal(true);
    hiddenPill.Invoke(0);
    Check(Only(Action::kSearch), "revealed bar");
    hiddenPill.Reveal(false);
    o.hides = false;
    o.start = StartButton::kWindows;
    Pill windows(++serial, monitor, Edge::kBottom, o);
    windows.Show(content);
    Press(windows.Window(), Point(windows, Part::kStart));
    Press(windows.Window(), Point(windows, Part::kStart), true);
    Check(starts == 1 && Only(Action::kStartMenu), "Windows start also keeps its context menu");
    const int before = probes;
    o.launches = false;
    Pill disabled(++serial, monitor, Edge::kTop, o);
    disabled.Show(content);
    Press(disabled.Window(), Point(disabled, Part::kStart));
    Press(disabled.Window(), Point(disabled, Part::kStart), true);
    Check(starts == 1 && probes == before && actions.empty() && Find(disabled, Part::kDesktop) < 0, "no launch");
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    drill::desktop = drill::Here();
    if (argc != 2 || !drill::Hidden(drill::desktop)) return 2;
    wchar_t data[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", data, MAX_PATH) || wcscmp(data, argv[1])) return 3;
    report = _wfopen((std::wstring(data) + L"\\check.txt").c_str(), L"w");
    if (!report) return 4;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Test(data);
    fprintf(report, "total=%d failed=%d\n", checks, failures);
    fclose(report);
    return failures ? 1 : 0;
}
