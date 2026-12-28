// SPDX-License-Identifier: GPL-3.0-only
//
// The shared parts for the picture host (panel-host.h), on made-up windows: a page of rows and controls, the levels, a
// menu, the ring of the keyboard's focus. `--scene openings` opens a window two hundred times and counts what is left.

#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Automation.Provider.h>

#include "panel-openings.h"

namespace {
namespace scenes {

namespace ui = bloom::ui;
namespace wux = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;
using panel::Shot;

void Expect(bool holds, PCWSTR what) {
    if (!holds) throw winrt::hresult_error(E_FAIL, what);
}

wux::FrameworkElement Seat(PCWSTR glyph, bool on = false) {
    const auto& look = *g_look;
    return ui::Seat(look, ui::Glyph(glyph, look.size.headIcon, on ? g_tones.onInk : look.dim), on ? g_tones.on : 0);
}

wuxc::Border Window(const wux::FrameworkElement& head, const std::vector<ui::Group>& groups) {
    const auto& look = *g_look;
    const double width = look.size.window;
    auto frame = ui::VStack(0);
    frame.Children().Append(head);
    frame.Children().Append(ui::FitRoom(look, ui::Groups(look, groups), ui::Inner(look, width), 900));
    return ui::Bubble(look, g_glass, width, frame);
}

Shot Show(const wux::FrameworkElement& window) {
    return {window, ui::ShadowInk(*g_look), ui::ShadowForm(*g_look)};
}

// ---- pictures ----

struct Page {
    wuxc::Border window{nullptr};
    std::vector<ui::Button> buttons;
    ui::Segment choice;
    wuxc::Primitives::ToggleButton on{nullptr};
};

Page MakePage(std::function<void()> pressed = [] {}) {
    const auto& look = *g_look;
    const auto& tones = g_tones;
    Page page;

    auto head_keys = ui::HeadButtons(look, {ui::ToggleKey(g_keep, look, L"\xE71B", L"함께 조절", true, [](bool) {}),
                                            ui::IconButton(g_keep, look, tones, L"\xE713", L"설정", [] {}).root});
    auto head = ui::Head(look, Seat(L"\xE706", true), L"부품", {head_keys});

    auto figure = ui::Columns({0, 0, -1}, 0);
    figure.Children().Append(ui::Figure(L"81", look.type.figure));
    figure.Children().Append(ui::InColumn(ui::Unit(L"%", look.type.unit, look.type.figure.size), 1));
    auto aside = ui::Text(L"12.9 / 16 GB", look.type.aside);
    aside.HorizontalAlignment(wux::HorizontalAlignment::Right);
    aside.VerticalAlignment(wux::VerticalAlignment::Bottom);
    figure.Children().Append(ui::InColumn(aside, 2));
    auto meter = ui::MakeMeter(look, tones.accent, figure, look.size.figureRow);
    meter.bar.Set(0.81);
    auto top = ui::VStack(look.size.apart);
    top.Children().Append(meter.root);
    auto main = ui::MakeButton(g_keep, look, tones, look.calm ? ui::Kind::kPlain : ui::Kind::kMain, L"", L"지금 정리",
                               pressed, look.size.main);
    top.Children().Append(main.root);
    page.buttons.push_back(main);

    page.on = ui::Switch(g_keep, look, tones, true, [](bool) {}, L"자동");
    auto rows = ui::Rows(
        look, {ui::OptionRow(look, ui::Glyph(L"\xE823", look.size.icon, look.dim), L"자동으로 켜기", L"", {page.on}),
               ui::OptionRow(look, ui::Glyph(L"\xE708", look.size.icon, look.dim), L"화면 끄기",
                             L"10분 동안 쓰지 않으면 끕니다",
                             {ui::Switch(
                                 g_keep, look, tones, false, [](bool) {}, L"화면 끄기")}),
               ui::OptionRow(look, Seat(L"\xE774"), L"브라우저", L"창 12개", {ui::RowEnd(look, L"3.4 GB", L"높음")})});

    page.choice = ui::MakeSegment(g_keep, look, {L"30분", L"1시간", L"2시간", L"계속"}, 1, [](int) {});
    page.choice.root.Height(look.size.segment);
    auto keys = ui::HStack(8);
    for (auto kind : {ui::Kind::kPlain, ui::Kind::kGhost, ui::Kind::kDanger, ui::Kind::kMain}) {
        auto key = ui::MakeButton(g_keep, look, tones, kind, L"", kind == ui::Kind::kDanger ? L"삭제" : L"저장",
                                  pressed, look.size.button);
        keys.Children().Append(key.root);
        page.buttons.push_back(key);
    }
    page.buttons[2].Enable(false);
    auto controls = ui::VStack(look.size.apart);
    controls.Children().Append(page.choice.root);
    controls.Children().Append(keys);

    auto places = ui::VStack(0);
    places.Children().Append(
        ui::RowKey(g_keep, look, ui::OptionRow(look, nullptr, L"개요", L"", {}), L"개요", [] {}, true).root);
    places.Children().Append(ui::RowKey(g_keep, look,
                                        ui::OptionRow(look, nullptr, L"기록", L"", {ui::Text(L"3", look.type.amount)}),
                                        L"기록", [] {})
                                 .root);
    places.Children().Append(ui::QuestionCard(
        look, L"이 모니터를 끌까요?", L"모니터의 전원 버튼으로 다시 켭니다.",
        {ui::MakeButton(g_keep, look, tones, ui::Kind::kPlain, L"", L"취소", [] {}).root,
         ui::MakeButton(g_keep, look, tones, ui::Kind::kMain, L"", L"끄기", [] {}, look.size.button).root}));

    page.window = Window(head, {{.content = top},
                                {.content = rows, .title = L"옵션", .rows = true},
                                {.content = controls, .title = L"시간", .end = L"오후 3시까지", .flush = true},
                                {.content = places, .title = L"자리"}});
    return page;
}

Shot Levels() {
    const auto& look = *g_look;
    const auto& tones = g_tones;
    auto head = ui::Head(look, ui::BackButton(g_keep, look, tones, L"뒤로", [] {}), L"높이", {});
    auto uprights = ui::Columns({-1, -1, -1, -1}, 8);
    int column = 0;
    for (int value : {0, 34, 70, 100}) {
        auto one = ui::VStack(8);
        auto number = ui::Figure(std::to_wstring(value), look.type.small);
        number.HorizontalAlignment(wux::HorizontalAlignment::Center);
        one.Children().Append(number);
        auto line = ui::MakeUpright(g_keep, look, tones, 100, {.name = L"밝기", .value = value});
        line.Mute(value == 34);
        one.Children().Append(line.root);
        uprights.Children().Append(ui::InColumn(one, column++));
    }
    auto lines = ui::VStack(look.size.apart);
    const double wide = ui::Inner(look, look.size.window);
    for (double share : {0.0, 0.004, 0.5, 0.996, 1.0}) {
        auto ruler = ui::MakeRuler(look, share > 0.9 ? look.danger.mark : tones.accent);
        ruler.Set(share);
        lines.Children().Append(ruler.root);
    }
    for (double share : {0.004, 0.62}) {
        auto bar = ui::MakeGauge(look, look.claude.mark, bloom::UsageShape::kLine);
        bar.Set(share);
        lines.Children().Append(bar.root);
    }
    auto slide = ui::MakeSlide(look, tones, wide);
    slide.Set(0.4);
    lines.Children().Append(slide.root);
    auto edges = ui::Columns({-1, -1}, 8);
    column = 0;
    for (double share : {0.08, 0.74}) {
        const double w = (wide - 8) / 2, h = 64;
        auto plate = ui::MakePlate(look.card, look.corner.card, w, h).root;
        auto edge = ui::MakeEdgeGauge(look, share < 0.1 ? look.danger.mark : look.gpt.mark, w, h, look.corner.card);
        edge.Set(share);
        plate.Children().Append(edge.root);
        auto number = ui::Figure(std::to_wstring(int(share * 100)), look.type.level);
        number.HorizontalAlignment(wux::HorizontalAlignment::Center);
        number.VerticalAlignment(wux::VerticalAlignment::Center);
        plate.Children().Append(number);
        edges.Children().Append(ui::InColumn(plate, column++));
    }
    lines.Children().Append(edges);
    return Show(Window(head, {{.content = uprights}, {.content = lines}}));
}

std::vector<ui::MenuItem> Items() {
    return {ui::MenuCaption(L"정렬"),
            {.words = L"이름", .glyph = L"\xE8D2", .chosen = true, .action = [] {}},
            {.words = L"날짜", .note = L"Ctrl D", .action = [] {}},
            ui::MenuRule(),
            {.words = L"추론 깊게", .under = L"오래 걸리지만 더 정확합니다", .action = [] {}},
            {.words = L"지금은 쓸 수 없음", .usable = false, .action = [] {}},
            ui::MenuRule(),
            {.words = L"삭제", .glyph = L"\xE74D", .danger = true, .action = [] {}}};
}

// ---- what a picture does not show ----

wuxc::Flyout OpenFlyout(const panel::Front& front, const wux::UIElement& content) {
    auto flyout = ui::BareFlyout(content);
    flyout.ShowAt(front.anchor);
    Expect(panel::PumpUntil(3000, [&] { return flyout.IsOpen(); }), L"the flyout did not open");
    panel::PumpUntil(200, nullptr);
    return flyout;
}

// Real buttons in a flyout: it stays open while they have the focus, are pressed, and go away with their page.
void FocusHolds() {
    panel::Front front;
    int pressed = 0;
    auto page = MakePage([&] { pressed++; });
    auto flyout = OpenFlyout(front, page.window);
    auto open = [&](PCWSTR after) {
        panel::PumpUntil(150, nullptr);
        Expect(flyout.IsOpen(), after);
    };
    auto key = page.buttons[0].root;
    Expect(key.Focus(wux::FocusState::Keyboard), L"the button took no focus");
    open(L"the flyout closed when a button got the focus");
    Expect(key.FocusState() == wux::FocusState::Keyboard, L"the button lost the focus");
    wux::Automation::Peers::ButtonAutomationPeer(key).Invoke();
    open(L"the flyout closed when a button was pressed");
    Expect(pressed == 1, L"the button was not pressed once");
    Expect(page.on.Focus(wux::FocusState::Keyboard), L"the switch took no focus");
    page.choice.s->keys[2].IsChecked(true);
    open(L"the flyout closed when a choice was made");
    Expect(page.choice.s->on == 2, L"the choice was not taken");
    // the page is built again under the focus, as the add-ons do after a press
    Page next;
    ui::Repage(page.window, [&] {
        g_keep.clear();
        next = MakePage();
        auto inside = next.window.Child();
        next.window.Child(nullptr);
        page.window.Child(inside);
    });
    open(L"the flyout closed when the page under the focus was replaced");
    Expect(next.on.FocusState() == wux::FocusState::Keyboard, L"the focus did not follow to the new page");
    flyout.Hide();
    Expect(panel::PumpUntil(3000, [&] { return !flyout.IsOpen(); }), L"the flyout did not close");

    // the menu's keys, by what they do
    g_keep.clear();
    auto menu = ui::MakeMenu(g_keep, *g_look, Items());
    auto menu_flyout = OpenFlyout(front, menu.root);
    menu.Focus();
    panel::PumpUntil(100, nullptr);
    Expect(menu.rows.size() == 4 && menu.chosen == 0, L"the menu's rows");
    Expect(menu.rows[0].FocusState() == wux::FocusState::Keyboard, L"the chosen row did not get the keys");
    menu_flyout.Hide();
    panel::PumpUntil(300, nullptr);
    g_keep.clear();
}

Shot Focused() {
    FocusHolds();
    auto done = ui::Box(8, g_look->ok.mark);
    done.Width(16);
    done.Height(16);
    return {done, {}, {}};
}

Shot Opened() {
    panel::Front front;
    panel::Openings(front, "parts", [] { return ui::BareFlyout(MakePage().window); }, [] { g_keep.clear(); });
    panel::Openings(front, "levels", [] { return ui::BareFlyout(Levels().element); }, [] { g_keep.clear(); });
    auto done = ui::Box(8, g_look->ok.mark);
    done.Width(16);
    done.Height(16);
    return {done, {}, {}};
}

}  // namespace scenes
}  // namespace

void panel::Restyle() {
    ReadLook();
}

std::vector<panel::Scene> panel::Scenes() {
    using namespace scenes;
    std::vector<Scene> all{{L"parts", [] { return Show(MakePage().window); }},
                           {L"levels", Levels},
                           {L"menu",
                            [] {
                                Shot shot{ui::MakeMenu(g_keep, *g_look, Items()).root, ui::ShadowInk(*g_look),
                                          ui::ShadowForm(*g_look)};
                                shot.form.corner = g_look->corner.menu;
                                return shot;
                            }},
                           {L"focus", Focused}};
    if (wcsstr(GetCommandLineW(), L"openings")) all.push_back({L"openings", Opened});
    return all;
}
