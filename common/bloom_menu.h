// SPDX-License-Identifier: GPL-3.0-only
// A menu in the looks of Bloom's themes: an opaque card of rows, with captions and lines between them. The card is all
// there is here; the add-on shows it in a flyout or a popup of its own, and closes that when a row was pressed.
//
//   namespace ui = bloom::ui;
//   auto menu = ui::MakeMenu(g_keep, look, {ui::MenuCaption(L"Sort by"),
//                                           {.words = L"Name", .chosen = byName, .action = [] { SortByName(); }},
//                                           {.words = L"Date", .chosen = !byName, .action = [] { SortByDate(); }},
//                                           ui::MenuRule(),
//                                           {.words = L"Remove", .glyph = L"\xE74D", .danger = true, .action =
//                                           Remove}});
//   ... menu.root goes into the flyout ...
//   menu.Focus();  // when it was opened by a key
//
// Up and Down go from row to row and round, Home and End to the ends, a letter to the next row that begins with it, and
// Enter and Space press the row. Escape is the flyout's. bloom_xaml.h says what `keep` is for.
#pragma once

#include "bloom_xaml.h"

#include <cwctype>

namespace bloom::ui {

struct MenuItem {
    enum class What { kRow, kCaption, kRule };

    std::wstring words;
    std::wstring under;                   // a quieter line under them
    std::wstring note;                    // at the row's end
    std::wstring glyph;                   // before them
    wux::FrameworkElement icon{nullptr};  // or this in the glyph's place, at most 16 large
    bool chosen = false, danger = false, usable = true;
    std::function<void()> action;
    What what = What::kRow;
};
inline MenuItem MenuCaption(const std::wstring& words) {
    return {.words = words, .what = MenuItem::What::kCaption};
}
inline MenuItem MenuRule() {
    return {.what = MenuItem::What::kRule};
}

struct MenuForm {
    double width = 0;    // of the card; 0: as wide as its words need, and no less than kMenuLeast
    double scale = 1;    // of the rows and their words, for a user who set them larger or smaller
    double corner = -1;  // of the card; under 0 the look's
    bool wrap = false;   // let an explanation take as many lines as it needs
};
inline constexpr double kMenuLeast = 180;

struct Menu {
    wuxc::Border root{nullptr};
    std::vector<wuxc::Button> rows;  // those that can be pressed
    int chosen = -1;                 // the first of them that is

    // Gives the keys to the chosen row, or the first.
    void Focus() const {
        if (!rows.empty()) rows[size_t(std::max(chosen, 0))].Focus(wux::FocusState::Keyboard);
    }
};

inline Menu MakeMenu(Handlers& keep, const Look& look, const std::vector<MenuItem>& items, const MenuForm& form = {}) {
    using What = MenuItem::What;
    constexpr double kInside = 6, kApart = 2, kSide = 12, kIcon = 16, kTick = 13;
    constexpr double kRow = 36, kRowTwo = 50, kRowLeast = 30, kCaption = 30;
    const double scale = form.scale, corner = form.corner < 0 ? look.corner.menu : form.corner;
    const double inner = std::max(corner - kInside, 4.0);
    const Type words{14, 400, look.text};

    auto rows = VStack(kApart);
    Menu menu;
    menu.root = Box(corner, look.menu);
    menu.root.BorderBrush(Brush(look.menuLine));
    menu.root.BorderThickness({1, 1, 1, 1});
    menu.root.Padding({kInside - 1, kInside - 1, kInside - 1, kInside - 1});
    menu.root.Child(rows);
    if (form.width > 0)
        menu.root.Width(form.width);
    else
        menu.root.MinWidth(kMenuLeast * scale);

    auto pictured = [](const MenuItem& item) { return !item.glyph.empty() || item.icon; };
    std::vector<std::wstring> names;
    bool pictures = false;
    for (size_t i = 0, group_end = 0; i < items.size(); i++) {
        const MenuItem& item = items[i];
        if (item.what == What::kRule) {
            wuxc::Border rule;
            rule.Height(1);
            rule.Margin({kSide, kInside - kApart, kSide, kInside - kApart});
            rule.Background(Brush(look.line));
            rows.Children().Append(rule);
            continue;
        }
        if (item.what == What::kCaption) {
            auto caption = Text(item.words, look.type.caption.size, look.faint);
            caption.Height(kCaption);
            caption.Padding({0, (kCaption - look.type.caption.size * kLineShare) / 2, 0, 0});
            caption.Margin({kSide, 0, kSide, 0});
            rows.Children().Append(caption);
            continue;
        }
        // The words of the rows between two lines begin at one place, past a picture when one of them has it.
        if (i >= group_end) {
            pictures = false;
            for (group_end = i; group_end < items.size() && items[group_end].what != What::kRule; group_end++)
                pictures |= pictured(items[group_end]);
        }

        const uint32_t ink = item.danger ? look.danger.word : look.text;
        wuxc::Grid row;
        row.ColumnSpacing(kSide);
        auto column = [&, n = 0](const wux::FrameworkElement& e, wux::GridLength width) mutable {
            wuxc::ColumnDefinition col;
            col.Width(width);
            row.ColumnDefinitions().Append(col);
            if (!e) return void(n++);
            e.VerticalAlignment(wux::VerticalAlignment::Center);
            row.Children().Append(InColumn(e, n++));
        };
        if (pictures) {
            wux::FrameworkElement picture = item.icon;
            if (!picture && !item.glyph.empty())
                picture = Glyph(item.glyph, kIcon * scale, item.danger ? look.danger.mark : look.dim);
            column(picture, {kIcon * scale, wux::GridUnitType::Pixel});
        }
        auto lines = VStack(1);
        lines.Children().Append(Text(item.words, words.size * scale, ink));
        if (!item.under.empty()) {
            auto note = Text(item.under, look.type.note.size * scale, look.faint);
            if (form.wrap) note.TextWrapping(wux::TextWrapping::Wrap);
            lines.Children().Append(note);
        }
        column(lines, {1, wux::GridUnitType::Star});
        if (!item.note.empty())
            column(Text(item.note, look.type.note.size * scale, look.faint), wux::GridLengthHelper::Auto());
        if (item.chosen) column(Glyph(L"\xE73E", kTick, look.text), wux::GridLengthHelper::Auto());
        row.Margin({kSide, 0, kSide, 0});

        auto plate = MakePlate({.fill = Flat(item.chosen ? look.selected : 0)}, inner, -2 * inner, -2 * inner);
        plate.root.IsHitTestVisible(false);
        wuxc::Grid all;
        all.Children().Append(plate.root);
        all.Children().Append(row);
        auto button = impl::Plain<wuxc::Button>(keep, look, all, inner);
        button.FocusVisualMargin({});
        // Words set larger, by the scale or by Windows' own text size, make the row higher.
        const double high = std::max(kRowLeast, std::round((item.under.empty() ? kRow : kRowTwo) * scale));
        button.MinHeight(high);
        button.IsEnabled(item.usable);
        if (!item.usable) row.Opacity(kUnusable);
        wux::Automation::AutomationProperties::SetName(button, item.words);
        if (item.chosen) wux::Automation::AutomationProperties::SetItemStatus(button, L"\x2713");
        Fill rest = Flat(item.chosen ? look.selected : 0), over = Further(look, rest);
        Fills fills{rest, over, Further(look, over)};
        Answer(keep, button, plate, [fills] { return fills; });
        if (item.action) OnClick(keep, button, item.action);
        rows.Children().Append(button);
        if (!item.usable) continue;
        if (item.chosen && menu.chosen < 0) menu.chosen = int(menu.rows.size());
        menu.rows.push_back(button);
        names.push_back(item.words);
    }

    std::vector<winrt::weak_ref<wuxc::Button>> stops(menu.rows.begin(), menu.rows.end());
    Keep(keep,
         menu.root.KeyDown(winrt::auto_revoke, [stops, names](auto&&, wux::Input::KeyRoutedEventArgs const& args) {
             using winrt::Windows::System::VirtualKey;
             const int count = int(stops.size());
             if (!count) return;
             int at = -1;  // the row that has the keys now
             for (int i = 0; i < count; i++)
                 if (auto row = stops[i].get(); row && row.FocusState() != wux::FocusState::Unfocused) at = i;
             int to = -1;
             switch (args.Key()) {
                 case VirtualKey::Down:
                     to = (at + 1) % count;
                     break;
                 case VirtualKey::Up:
                     to = at < 0 ? count - 1 : (at + count - 1) % count;
                     break;
                 case VirtualKey::Home:
                     to = 0;
                     break;
                 case VirtualKey::End:
                     to = count - 1;
                     break;
                 default: {
                     // the keys of letters and digits are these characters themselves
                     const wchar_t key = wchar_t(args.Key());
                     if (!(key >= L'0' && key <= L'9') && !(key >= L'A' && key <= L'Z')) return;
                     for (int n = 1; n <= count && to < 0; n++) {
                         const std::wstring& name = names[size_t((at + n) % count)];
                         if (!name.empty() && wchar_t(std::towupper(name[0])) == key) to = (at + n) % count;
                     }
                 }
             }
             if (to < 0) return;
             if (auto row = stops[size_t(to)].get()) row.Focus(wux::FocusState::Keyboard);
             args.Handled(true);
         }));
    return menu;
}

}  // namespace bloom::ui
