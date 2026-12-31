// SPDX-License-Identifier: GPL-3.0-only
// Windows exposes no separate state API for some of its own tray buttons. Read only their
// icon code points and input indicators; do not use application icons, tooltips or notification text.
#pragma once

#include <windows.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>
#include <vector>

#include "names.h"
#include "shell_tree.h"
#include "windows_bar.h"

namespace own::shell_signs {

enum class Role { kUnknown, kMic, kLocation, kBoth, kStudio, kRecall, kCopilot, kLanguage, kMode, kQuick, kClock };
enum class Detail { kNone, kNetwork, kVolume, kBattery, kClock, kBell };

struct Icon {
    Role role = Role::kUnknown;
    wchar_t glyph = 0;
    bool shared = false;  // an OmniButton, which may contain other physical targets
    Detail detail = Detail::kNone;
    bool multiple = false;
};

constexpr bool Full(wchar_t ch) {
    return ch == 0xF2A5 || ch == 0xF2A8;
}
constexpr bool Quiet(wchar_t ch) {
    return ch == 0xF285 || ch == 0xF2A8;
}

constexpr bool Airplane(wchar_t ch) {
    return ch == 0xE709 || ch == 0xEC40;
}

// Include the private and mobile variants the shell uses on older builds (tray::Identify).
constexpr Detail QuickPart(wchar_t ch) {
    if (ch == 0xE74F || (ch >= 0xE992 && ch <= 0xE995) || ch == 0xEA85 || ch == 0xEBC5) return Detail::kVolume;
    if ((ch >= 0xE3C1 && ch <= 0xE3CB) || (ch >= 0xE408 && ch <= 0xE41D) || (ch >= 0xEBA0 && ch <= 0xEBC0) ||
        ch == 0xEB17 || ch == 0xEC02 || ch == 0xF1E8 || (ch >= 0xE850 && ch <= 0xE86B) || ch == 0xE83E ||
        ch == 0xE83F || ch == 0xEA94 || ch == 0xEA95 || ch == 0xE996)
        return Detail::kBattery;
    if (Airplane(ch) || ch == 0xE701 || ch == 0xE7F4 || ch == 0xE839 || ch == 0xF384 || ch == 0xF385 ||
        (ch >= 0xE86C && ch <= 0xE874) || (ch >= 0xEAA1 && ch <= 0xEAA5) || ch == 0xEAA8 || ch == 0xEC1E ||
        (ch >= 0xEC37 && ch <= 0xEC3F) || (ch >= 0xF8C0 && ch <= 0xF8CC))
        return Detail::kNetwork;
    return Detail::kNone;
}

constexpr Role Recognize(wchar_t ch) {
    switch (ch) {
        case 0xE361:
        case 0xE720:
        case 0xEC71:
            return Role::kMic;
        case 0xE37A:
            return Role::kLocation;
        case 0xF47F:
            return Role::kBoth;
        case 0xEABC:
            return Role::kStudio;
        case 0xEC83:
        case 0xEADD:
        case 0xEB16:
        case 0xEF97:
        case 0xF1C6:
            return Role::kRecall;
        case 0xE88B:
        case 0xE88C:
        case 0xE88D:
        case 0xEC45:
            return Role::kLanguage;
        case L'A':
        case L'가':
        case 0xE4D7:
        case 0xE4D8:
        case 0xE5BF:
        case 0xE97E:
        case 0xE97F:
        case 0xE980:
        case 0xE982:
        case 0xE983:
        case 0xE986:
        case 0xE987:
        case 0xE988:
        case 0xEB90:
        case 0xEE41:
        case 0xEE42:
        case 0xEE43:
        case 0xEE44:
        case 0xEE45:
        case 0xEE75:
        case 0xEE76:
            return Role::kMode;
        case 0xF2A3:
        case 0xF285:
        case 0xF2A5:
        case 0xF2A8:
            return Role::kClock;
    }
    return QuickPart(ch) == Detail::kNone ? Role::kUnknown : Role::kQuick;
}

// A short capitalized label alone is not evidence of a language (e.g. a VPN indicator).
inline bool InputLabel(std::wstring_view text) {
    if ((text.size() != 2 && text.size() != 3) || text.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZ") != text.npos)
        return false;
    const auto layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{}, code[16]{};
    if (!LCIDToLocaleName(MAKELCID(LOWORD(ULONG_PTR(layout)), SORT_DEFAULT), locale, ARRAYSIZE(locale), 0))
        return false;
    for (const LCTYPE type : {LOCALE_SISO639LANGNAME, LOCALE_SISO639LANGNAME2, LOCALE_SABBREVLANGNAME})
        if (GetLocaleInfoEx(locale, type, code, ARRAYSIZE(code)) && wcslen(code) == text.size() &&
            !_wcsnicmp(code, text.data(), text.size()))
            return true;
    return false;
}

constexpr bool Omni(std::wstring_view name) {
    return name == L"SystemTray.OmniButton" || name == L"SystemTray.OmniButtonLeft" ||
           name == L"SystemTray.OmniButtonCenter" || name == L"SystemTray.OmniButtonRight";
}

// A locale can use native digits, a dot or a literal separator, and a marker before or after the time.
// Match the hour/minute fields, not just any digits in a date or a battery percentage.
inline bool ClockText(std::wstring_view text) {
    std::array<wchar_t, 64> normalized{};
    if (text.size() < 4 || text.size() > normalized.size() ||
        FoldStringW(MAP_FOLDDIGITS, text.data(), int(text.size()), normalized.data(), int(normalized.size())) !=
            int(text.size()))
        return false;
    text = {normalized.data(), text.size()};
    size_t i = 0;
    auto digit = [&] { return i < text.size() && text[i] >= L'0' && text[i] <= L'9'; };
    auto field = [&](int limit, size_t minimum) {
        const auto start = i;
        int value = 0;
        while (digit() && i - start < 2) value = value * 10 + int(text[i++] - L'0');
        return !digit() && i - start >= minimum && value <= limit;
    };
    auto separator = [&] {
        const auto start = i;
        while (i < text.size() && !digit()) ++i;
        return text.substr(start, i - start);
    };
    separator();
    if (!field(23, 1)) return false;
    const auto split = separator();
    if (split.empty() || split.size() > 8 || !field(59, 2)) return false;
    const auto suffix = separator();
    if (i == text.size()) return true;
    if (suffix != split || !field(59, 2)) return false;
    separator();
    return i == text.size();
}

struct Content {
    Icon status;
    bool time = false, language = false, mixed = false, empty = true;

    void Include(std::wstring_view text) {
        if (text.empty()) return;
        empty = false;
        if (text.size() == 1) {
            const auto ch = text.front();
            const auto role = Recognize(ch);
            if (role == Role::kUnknown) return;
            const auto part = role == Role::kClock ? Detail::kBell : QuickPart(ch);
            if (status.role != Role::kUnknown && (status.role != role || status.detail != part)) mixed = true;
            // In the shared button retain the network glyph, irrespective of the order of its children.
            if (status.role == Role::kUnknown || role == Role::kClock ||
                (status.role == Role::kQuick && part == Detail::kNetwork && !Airplane(status.glyph)))
                status = {role, ch, false, part};
        } else if (InputLabel(text)) {
            language = true;
        }
        if (!time && ClockText(text)) time = true;
    }

    // The same OmniButton class is used for different purposes across builds and language directions.
    Icon Identify(std::wstring_view name) const {
        if (name == L"SystemTray.CopilotIcon" || name == L"SystemTray.CopilotIconView") return {Role::kCopilot};
        if (name == L"SystemTray.NormalButton") {
            if (mixed || (time && status.role != Role::kUnknown)) return {};
            if (time) return {Role::kClock, 0, false, Detail::kClock};
            if (status.role == Role::kUnknown && language) return {Role::kLanguage};
            return status;
        }
        // Some builds use an individual AccentButton (e.g. Ethernet) next to
        // OmniButtonRight. Its class alone does not identify a command.
        if (name == L"SystemTray.AccentButton" && !mixed && !time && status.role == Role::kQuick) return status;
        if (Omni(name)) {
            if (status.role == Role::kClock || status.role == Role::kQuick)
                return {status.role, status.glyph, true, status.detail, mixed || time};
            if (time) return {Role::kClock, 0, true, Detail::kClock};
        }
        return {};
    }
};

using Microsoft::WRL::ComPtr;
using Element = ComPtr<IUIAutomationElement>;
using Condition = ComPtr<IUIAutomationCondition>;

inline DWORD Owner(HWND window) {
    DWORD pid = 0;
    return window && GetWindowThreadProcessId(window, &pid) ? pid : 0;
}

inline HWND Primary(DWORD explorer) {
    if (!explorer || explorer == GetCurrentProcessId()) return nullptr;
    const HWND primary = windows_bar::Main();
    return Owner(primary) == explorer ? primary : nullptr;
}

inline Condition Match(IUIAutomation* uia, PROPERTYID id, const wchar_t* value) {
    VARIANT test{};
    test.vt = VT_BSTR;
    test.bstrVal = SysAllocString(value);
    Condition match;
    if (test.bstrVal) uia->CreatePropertyCondition(id, test, &match);
    VariantClear(&test);
    return match;
}

inline Condition WithOwner(IUIAutomation* uia, DWORD explorer, const Condition& base) {
    VARIANT test{};
    test.vt = VT_I4;
    test.lVal = static_cast<LONG>(explorer);
    Condition who, result;
    if (base && SUCCEEDED(uia->CreatePropertyCondition(UIA_ProcessIdPropertyId, test, &who)) && who)
        uia->CreateAndCondition(base.Get(), who.Get(), &result);
    return result;
}

struct Button {
    Icon icon;
    Element target;
};

struct Row {
    std::vector<Button> buttons;
    Element root;
    std::vector<Element> pending;  // an empty control can acquire its content without a structure change

    template <class Matches>
    const Button* Unique(Matches matches) const {
        const Button* found = nullptr;
        for (const auto& b : buttons) {
            if (!matches(b.icon)) continue;
            if (found) return nullptr;
            found = &b;
        }
        return found;
    }

    wchar_t Glyph(Role role) const {
        // A time-only control has no say in whether a separate bell is full. The outer button can also
        // repeat its child's glyph. Conflicting observations must not invent a state.
        if (role == Role::kClock || role == Role::kQuick) {
            wchar_t found = 0;
            for (const auto& b : buttons) {
                if (b.icon.role != role || !b.icon.glyph) continue;
                if (role == Role::kQuick && b.icon.detail != Detail::kNetwork) continue;
                if (found && found != b.icon.glyph) return 0;
                found = b.icon.glyph;
            }
            if (found || role == Role::kClock) return found;
        }
        const auto b = Unique([&](const Icon& icon) { return icon.role == role; });
        return b ? b->icon.glyph : 0;
    }

    // Unlike a left click, a context menu belongs to a particular child, not the whole shared button.
    Element FindPart(Detail part) const {
        if (part == Detail::kNone) return {};
        // Left, Center and Right may each be a separate physical button. Prefer the child when
        // the raw tree also contains a parent that repeats the same glyph.
        const bool child = std::any_of(buttons.begin(), buttons.end(),
                                       [&](const Button& b) { return !b.icon.shared && b.icon.detail == part; });
        const auto b =
            Unique([&](const Icon& icon) { return !icon.multiple && (!child || !icon.shared) && icon.detail == part; });
        return b ? b->target : Element{};
    }

    Element Find(Role role, Detail part = Detail::kNone) const {
        if (role == Role::kUnknown) return {};
        if (role == Role::kQuick && part != Detail::kNone) {
            const auto child =
                Unique([&](const Icon& icon) { return icon.role == role && !icon.shared && icon.detail == part; });
            if (child) return child->target;
        }
        const auto outer = Unique([&](const Icon& icon) { return icon.shared && icon.role == role; });
        if (outer && (role == Role::kQuick || (role == Role::kClock && outer->icon.glyph))) return outer->target;
        const auto b = Unique([&](const Icon& icon) {
            return icon.role == role || (icon.role == Role::kBoth && (role == Role::kMic || role == Role::kLocation));
        });
        return b ? b->target : Element{};
    }
};

struct Query {
    Condition buttons, text;
    ComPtr<IUIAutomationCacheRequest> controls, glyphs;

    bool Prepare(IUIAutomation* uia, DWORD explorer) {
        const auto normal = Match(uia, UIA_AutomationIdPropertyId, L"SystemTrayIcon");
        const auto copilot = Match(uia, UIA_ClassNamePropertyId, L"SystemTray.CopilotIcon");
        const auto view = Match(uia, UIA_ClassNamePropertyId, L"SystemTray.CopilotIconView");
        const auto label = Match(uia, UIA_ClassNamePropertyId, L"TextBlock");
        const auto glyph = Match(uia, UIA_ClassNamePropertyId, L"FontIcon");
        Condition copilots, targets, parts;
        if (!normal || !copilot || !view || !label || !glyph ||
            FAILED(uia->CreateOrCondition(copilot.Get(), view.Get(), &copilots)) || !copilots ||
            FAILED(uia->CreateOrCondition(normal.Get(), copilots.Get(), &targets)) ||
            FAILED(uia->CreateOrCondition(label.Get(), glyph.Get(), &parts)))
            return false;
        buttons = WithOwner(uia, explorer, targets);
        text = WithOwner(uia, explorer, parts);
        // TextBlock and FontIcon descendants are in the raw tree, not in the default control view.
        Condition raw;
        return buttons && text && SUCCEEDED(uia->get_RawViewCondition(&raw)) && raw &&
               SUCCEEDED(uia->CreateCacheRequest(&controls)) && controls &&
               SUCCEEDED(controls->put_TreeFilter(raw.Get())) &&
               SUCCEEDED(controls->put_TreeScope(TreeScope_Element)) &&
               SUCCEEDED(controls->AddProperty(UIA_ProcessIdPropertyId)) && SUCCEEDED(controls->Clone(&glyphs)) &&
               glyphs && SUCCEEDED(glyphs->AddProperty(UIA_NamePropertyId)) &&
               SUCCEEDED(controls->AddProperty(UIA_ClassNamePropertyId));
    }

    static Element Get(IUIAutomationElementArray* list, int index, DWORD explorer) {
        Element node;
        int pid = 0;
        if (FAILED(list->GetElement(index, &node)) || !node || FAILED(node->get_CachedProcessId(&pid)) ||
            DWORD(pid) != explorer)
            return {};
        return node;
    }

    Icon Read(IUIAutomationElement* button, DWORD explorer, bool* pending = nullptr, bool* failed = nullptr) const {
        BSTR cls = nullptr;
        if (FAILED(button->get_CachedClassName(&cls)) || !cls) {
            if (failed) *failed = true;
            return {};
        }
        std::wstring_view kind(cls, SysStringLen(cls));
        Content content;
        // No NotifyIconView, application names or localized help strings.
        const bool individual = kind == L"SystemTray.NormalButton" || kind == L"SystemTray.AccentButton";
        if (individual || Omni(kind)) {
            ComPtr<IUIAutomationElementArray> parts;
            int count = 0;
            if (SUCCEEDED(button->FindAllBuildCache(TreeScope_Descendants, text.Get(), glyphs.Get(), &parts)) &&
                parts && SUCCEEDED(parts->get_Length(&count)) && count <= 24) {
                for (int j = 0; j < count; ++j) {
                    auto part = Get(parts.Get(), j, explorer);
                    BSTR name = nullptr;
                    if (part && SUCCEEDED(part->get_CachedName(&name)) && name)
                        content.Include({name, SysStringLen(name)});
                    SysFreeString(name);
                }
                if (pending) *pending = content.empty && individual;
            } else if (failed) {
                *failed = true;
            }
        }
        const Icon icon = content.Identify(kind);
        SysFreeString(cls);
        return icon;
    }
};

inline Row Read(IUIAutomation* uia, HWND bar, DWORD explorer, ULONGLONG until, const Query* prepared = nullptr) {
    Query local;
    if (!uia || !bar || !explorer || Owner(bar) != explorer || Owner(GetShellWindow()) != explorer ||
        GetTickCount64() >= until || (!prepared && !local.Prepare(uia, explorer)))
        return {};
    const Query& q = prepared ? *prepared : local;
    Row row;
    auto trees = shell_tree::Trees(bar);
    trees.push_back(bar);
    for (const auto tree : trees) {
        if (GetTickCount64() >= until) return {};
        if (Owner(tree) != explorer) continue;
        Element root;
        if (FAILED(uia->ElementFromHandleBuildCache(tree, q.controls.Get(), &root)) || !root) continue;
        if (GetTickCount64() >= until) return {};
        ComPtr<IUIAutomationElementArray> items;
        int n = 0;
        if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, q.buttons.Get(), q.controls.Get(), &items)) ||
            !items || FAILED(items->get_Length(&n)) || n < 0 || n > 80)
            continue;
        // A bridge may expose only part of the tray. The top-level tree can include the same elements
        // again. Compare across roots only, never de-duplicate different buttons by their glyphs.
        const auto previous = row.buttons.size();
        const auto pendingBefore = row.pending.size();
        if (n || tree == bar) row.root = std::move(root);
        for (int i = 0; i < n; ++i) {
            if (GetTickCount64() >= until) return {};
            auto button = q.Get(items.Get(), i, explorer);
            if (!button) continue;
            bool pending = false, failed = false;
            const auto icon = q.Read(button.Get(), explorer, &pending, &failed);
            if (failed || GetTickCount64() >= until) return {};
            auto same = [&](const Element& other) {
                BOOL equal = FALSE;
                return SUCCEEDED(uia->CompareElements(button.Get(), other.Get(), &equal)) && equal;
            };
            if (pending && !std::any_of(row.pending.begin(), row.pending.begin() + pendingBefore, same))
                row.pending.push_back(button);
            if (previous && std::any_of(row.buttons.begin(), row.buttons.begin() + previous, [&](const auto& other) {
                    return icon.role == other.icon.role && same(other.target);
                }))
                continue;
            if (icon.role != Role::kUnknown) row.buttons.push_back({icon, std::move(button)});
        }
        // Several physical buttons can share a role. They still identify a complete tray.
        const auto present = [&](Role role) {
            return std::any_of(row.buttons.begin(), row.buttons.end(),
                               [&](const auto& b) { return b.icon.role == role; });
        };
        if (present(Role::kQuick) && present(Role::kClock)) break;
    }
    if (Owner(bar) != explorer || Owner(GetShellWindow()) != explorer || GetTickCount64() >= until) return {};
    return row;
}

}  // namespace own::shell_signs
