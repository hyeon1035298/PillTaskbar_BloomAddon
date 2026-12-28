// SPDX-License-Identifier: GPL-3.0-only
//
// PillTaskbar's popups for the picture host (panel-host.h): a folder with its menus and name
// field, and the usage details with their sessions and chat. The apps, accounts, sessions and
// words are made up. A scene fills in the state a popup is drawn from and calls the function that
// builds it. Only the openings check shows a flyout. A scene checks what a picture cannot tell (Expect).

#include <winrt/Windows.UI.Core.h>

#include "panel-openings.h"
#include "song-mock.h"

namespace {
namespace scenes {

namespace wuxc = winrt::Windows::UI::Xaml::Controls;
using panel::Shot;

constexpr float kAny = std::numeric_limits<float>::infinity();

// Fails the scene that asks.
void Expect(bool holds, PCWSTR what) {
    if (!holds) throw winrt::hresult_error(E_FAIL, what);
}

// ---- what the popups are given -------------------------------------------------------------------

// The button a popup belongs to: only its theme counts here.
FrameworkElement Anchor() {
    wuxc::Border anchor;
    bool light = std::wstring_view(settings::Text(L"pill.theme")) == L"light";
    anchor.RequestedTheme(light ? ElementTheme::Light : ElementTheme::Dark);
    return anchor;
}

// `popup` as its flyout would show it. The host's glass lets a shadow under it through, which
// Windows' does not, so the host casts the shadows round the bubble instead of the popup.
Shot Show(folders::Popup& popup, double corner, double scale) {
    auto flyout = popup.flyout.as<wuxc::Flyout>();
    auto element = flyout.Content().as<FrameworkElement>();
    flyout.Content(nullptr);
    popup.room.Children().GetAt(0).Visibility(Visibility::Collapsed);
    double edge = 1 / scale;  // the clear edge the host takes the shadows to have
    popup.room.Padding({edge, edge, edge, edge});
    if (element != popup.room) {  // in the box folders::Scaled measured it for, with the room it had then
        popup.room.Measure({kAny, kAny});
        element.Width(popup.room.DesiredSize().Width * scale);
        element.Height(popup.room.DesiredSize().Height * scale);
    }
    popup.content.Measure({kAny, kAny});
    double height = popup.content.DesiredSize().Height * scale;
    auto form = bloom::ui::ShadowForm(*popup.skin);
    form.corner = std::min(corner * scale, height / 2);
    for (auto* cast : {&form.wide, &form.foot}) cast->spread = std::max(cast->spread, -0.35 * height);
    return {element, bloom::ui::ShadowInk(*popup.skin), form};
}

Shot Show(folders::Popup& popup) {
    return Show(popup, popup.radius, folders::UiScale(popup.look));
}

// ... with the shadows the popup itself casts, in the room it keeps for them.
Shot WithOwnShadows(folders::Popup& popup) {
    auto flyout = popup.flyout.as<wuxc::Flyout>();
    auto element = flyout.Content().as<FrameworkElement>();
    flyout.Content(nullptr);
    return {element};
}

// ---- a folder ------------------------------------------------------------------------------------

// An app's icon: a round-cornered square with a lighter disc in it.
folders::Pixels Icon(uint32_t colour, int size) {
    folders::Pixels pixels(size_t(size) * size);
    double half = size / 2.0, corner = size * 0.24;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            double px = x + 0.5 - half, py = y + 0.5 - half;
            double qx = std::abs(px) - half + corner + 1, qy = std::abs(py) - half + corner + 1;
            double out = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - corner;
            double cover = std::clamp(0.5 - out, 0.0, 1.0);
            double disc = std::clamp(0.5 - (std::hypot(px, py) - size * 0.22), 0.0, 1.0);
            uint32_t pixel = uint32_t(std::lround(cover * 255)) << 24;
            for (int shift : {0, 8, 16}) {
                double channel = colour >> shift & 0xFF;
                pixel |= uint32_t(std::lround((channel + (255 - channel) * disc * 0.85) * cover)) << shift;
            }
            pixels[size_t(y) * size + x] = pixel;
        }
    }
    return pixels;
}

folders::PopupItem App(PCWSTR name, uint32_t colour, bool running) {
    folders::PopupItem item;
    item.path = std::wstring(L"C:\\Apps\\") + name + L".lnk";
    item.fileName = std::wstring(name) + L".lnk";
    item.label = name;
    item.icon = Icon(colour, 128);
    item.iconSize = 128;
    item.running = running;
    return item;
}

const std::wstring kFolder = L"C:\\Apps\\Work";

folders::PopupModel Folder() {
    return {kFolder,
            {App(L"Notes", 0xE0A94A, true), App(L"Calendar", 0x4C8DE8, false), App(L"Studio", 0x8A63D8, true),
             App(L"Palette", 0xE0657B, false), App(L"Terminal", 0x3E8E7A, false)}};
}

// The pointer on (`press`: held on) the cell or row `at`.
void Point(folders::Popup& popup, size_t at, bool press) {
    auto plane = press ? popup.skin->plane3 : popup.skin->plane1;
    if (at < popup.cells.size()) folders::SetPlateFill(popup.cells[at], plane);
}

// Light the same plate as the shared menu's hover handler, without moving the pointer.
Shot Pointed(folders::Popup& popup, int at) {
    Expect(!popup.menu.rows.empty() && (at == -1 || size_t(at) < popup.menu.rows.size()), L"no such menu row");
    for (auto const& row : popup.menu.rows) {
        Expect(row.MinHeight() >= 30, L"a menu target is smaller than 30");
        Expect(!Automation::AutomationProperties::GetName(row).empty(), L"a menu command has no name");
        auto content = row.Content().as<wuxc::Grid>();
        content.Measure({kAny, kAny});
        auto card = popup.menu.root;
        auto pad = card.Padding(), line = card.BorderThickness();
        Expect(content.DesiredSize().Width + pad.Left + pad.Right + line.Left + line.Right <= card.Width() + 1,
               L"a command would be cut short");
        if (at-- != 0) continue;
        auto plate = content.Children().GetAt(0).as<wuxc::Grid>();
        auto face = plate.Children().GetAt(plate.Children().Size() - 1).as<wuxc::Border>();
        face.Background(bloom::ui::Brush(bloom::Further(*popup.skin, bloom::Flat(0)).top));
    }
    return Show(popup);
}

Shot FolderShot(bool labels, bool press, bool own) {
    folders::g_look.labels = labels;
    auto& popup = folders::MakeFolderPopup(Folder(), Anchor());
    Point(popup, 1, false);
    if (press) Point(popup, 3, true);
    return own ? WithOwnShadows(popup) : Show(popup);
}

// The letters of a menu's rows and of the name field stand within them.
void ExpectRoom(folders::Popup const& popup) {
    auto line = [](auto const& words, double size) {
        wuxc::TextBlock line;
        line.Text(words.Text());
        line.FontFamily(words.FontFamily());
        line.FontSize(size);
        line.Measure({kAny, kAny});
        return line.DesiredSize().Height;
    };
    std::function<void(DependencyObject const&, double)> look = [&](DependencyObject const& e, double high) {
        if (auto box = e.try_as<FrameworkElement>(); box && !std::isnan(box.Height())) high = box.Height();
        if (auto label = e.try_as<wuxc::TextBlock>())
            Expect(line(label, label.FontSize()) <= high, L"a line is taller than its row");
        if (auto box = e.try_as<wuxc::TextBox>())
            Expect(box.Padding().Top + line(box, box.FontSize()) <= high - box.Padding().Top + 1,
                   L"the name does not stand in the middle of its field");
        if (auto key = e.try_as<wuxc::Button>()) look(key.Content().as<DependencyObject>(), key.MinHeight());
        if (auto scroll = e.try_as<wuxc::ScrollViewer>()) look(scroll.Content().as<DependencyObject>(), high);
        if (auto border = e.try_as<wuxc::Border>(); border && border.Child()) look(border.Child(), high);
        if (auto panel = e.try_as<wuxc::Panel>())
            for (auto const& child : panel.Children()) look(child, high);
    };
    look(popup.content, kAny);
}

// `make` at the smallest folder size, where its letters are the largest beside the rest of it.
folders::Popup& Smallest(std::function<folders::Popup&()> make) {
    int scale = std::exchange(folders::g_look.scale, 50);
    auto& popup = make();
    folders::g_look.scale = scale;
    ExpectRoom(popup);
    return popup;
}

folders::Popup& AppMenu(int documents, folders::Place const& place = {}) {
    folders::AppMenuModel model;
    model.folder = kFolder;
    model.app = App(L"Studio", 0x8A63D8, true);
    model.shortcut = true;
    constexpr PCWSTR kNames[] = {L"Spring poster.stu", L"가을 포스터 시안.stu", L"Icons.stu"};
    for (int i = 0; i < documents; i++) {
        folders::Document document;
        document.label = kNames[i % std::size(kNames)];
        document.icon = Icon(0xB9A6E4, 64);
        document.iconSize = 64;
        model.documents.push_back(std::move(document));
    }
    model.windows = {nullptr, nullptr};
    return folders::MakeAppMenu(model, Anchor(), place);
}

// The longest menu at the largest folder size, over a taskbar on a 1080 px screen at 200%: it stays
// within the screen, cut off through a row.
Shot LongMenu() {
    bool acted = false;
    auto late = folders::MenuPress([&](const std::wstring&) { acted = true; });
    int scale = std::exchange(folders::g_look.scale, 150);
    folders::Place place{ABE_BOTTOM, {960, 492}};
    auto& popup = AppMenu(8, place);
    folders::g_look.scale = scale;
    late();
    Expect(!acted && !popup.selfClose, L"an earlier command acted on the new menu");
    Expect(popup.menu.rows.size() == 11, L"lost a recent document or an app command");
    popup.content.Measure({kAny, kAny});
    Expect(
        popup.content.DesiredSize().Height * folders::UiScale(popup.look) <= folders::BubbleRoom(popup, place).height,
        L"the menu is taller than the screen");
    return Pointed(popup, 3);
}

// ---- the usage details ---------------------------------------------------------------------------

// Two made-up marks in the place of the companies' logos.
constexpr char kSpark[] =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="#D97757" d="M12 1l2.2 7.1L20.6 4.4 16.9 10.8 24 13l-7.1 2.2 3.7 6.4-6.4-3.7L12 24l-2.2-6.1-6.4 3.7 3.7-6.4L0 13l7.1-2.2L3.4 4.4l6.4 3.7z"/></svg>)";
constexpr char kKnot[] =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="#74AA9C" fill-rule="evenodd" d="M12 1l9.5 5.5v11L12 23l-9.5-5.5v-11zM12 6l-5.2 3v6L12 18l5.2-3V9z"/></svg>)";

std::wstring Logo(PCWSTR name, char const* svg) {
    std::wstring path = std::wstring(L"C:\\Logos\\") + name + L".svg";
    if (std::ranges::find(usage::g_icons, path, &usage::IconFile::path) == usage::g_icons.end()) {
        usage::IconFile file;
        file.path = path;
        file.svg = svg;
        usage::g_icons.push_back(std::move(file));
    }
    return path;
}

usage::Limit Limit(int mins, double used, int64_t left, PCWSTR key, PCWSTR name = L"") {
    return {mins, used, usage::Now() + left, key, name};
}

usage::Account Account(PCWSTR id, PCWSTR kind, PCWSTR name, PCWSTR plan, std::vector<usage::Limit> limits) {
    usage::Account account;
    account.id = id;
    account.kind = kind;
    account.name = name;
    account.plan = plan;
    account.fetchedAt = usage::Now() - 3 * 60;
    account.limits = std::move(limits);
    if (account.kind == L"claude") account.hasIcon = true, account.icon = Logo(L"spark", kSpark);
    if (account.kind == L"chatgpt") account.hasIcon = true, account.icon = Logo(L"knot", kKnot);
    return account;
}

constexpr int kHours5 = 300, kWeek = 7 * 24 * 60;
constexpr int64_t kHour = 3600;

// The first account's five hours used by `used` percent.
usage::Model Accounts(double used) {
    usage::Model model;
    model.writtenAt = usage::Now() - 60;
    model.accounts = {
        Account(L"a", L"claude", L"Claude", L"Max",
                {Limit(kHours5, used, 2 * kHour + 640, L"session"), Limit(kWeek, 32, 78 * kHour, L"week")}),
        Account(L"b", L"chatgpt", L"ChatGPT", L"Plus",
                {Limit(kHours5, 21, 4 * kHour, L"session"), Limit(kWeek, 63, 50 * kHour, L"week")})};
    return model;
}

// Every other thing an account's card can say.
usage::Model States() {
    usage::Model model = Accounts(12);
    model.left = true;
    auto& all = model.accounts;
    all[0].limits.push_back(Limit(kWeek, 91, 20 * kHour, L"week-opus", L"Opus 주간"));
    all[1].signedOut = true;
    all.push_back(Account(L"c", L"gemini", L"Gemini", L"Pro", {Limit(1440, 83, 9 * kHour, L"day", L"하루")}));
    all.push_back(Account(L"d", L"other", L"Studio Bot", L"", {}));
    all.back().fetchedAt = usage::Now() - 7 * kHour;
    return model;
}

// More than a low screen has room for.
usage::Model Many() {
    usage::Model model = Accounts(48);
    auto& all = model.accounts;
    for (auto [id, kind] : {std::pair{L"c", L"claude"},
                            {L"d", L"chatgpt"},
                            {L"e", L"claude"},
                            {L"f", L"chatgpt"},
                            {L"g", L"claude"},
                            {L"h", L"chatgpt"}})
        all.push_back(Account(id, kind, kind == std::wstring_view(L"claude") ? L"Claude" : L"ChatGPT", L"Pro",
                              {Limit(kHours5, 21, 4 * kHour, L"session"), Limit(kWeek, 63, 50 * kHour, L"week")}));
    for (auto& account : all) {
        account.limits.push_back(Limit(kWeek, 40, 50 * kHour, L"week-opus", L"Opus 주간"));
        account.limits.push_back(Limit(kWeek, 12, 50 * kHour, L"week-sonnet", L"Sonnet 주간"));
    }
    return model;
}

ai_sessions::Row Session(PCWSTR id, ai_sessions::State state, PCWSTR title, PCWSTR project, int64_t ago) {
    ai_sessions::Row row;
    row.sessionId = id;
    row.state = state;
    row.title = title;
    row.project = project;
    row.projectPath = std::wstring(L"C:\\Projects\\") + project;
    row.logPath = row.projectPath + L"\\log.jsonl";
    row.record = L"local_1";
    row.appTitle = title;
    row.model = L"claude-opus-5-6";
    row.effort = L"high";
    row.mode = L"auto";
    row.liveAt = usage::Now() - ago;
    row.lastTurnOutput = 1480;
    row.contextUsed = 68000;
    row.contextWindow = 200000;
    return row;
}

std::vector<ai_sessions::Row> Sessions() {
    using ai_sessions::State;
    int64_t now = usage::Now();
    auto working = Session(L"s1", State::kTool, L"포스터 여백과 격자 다시 맞추기", L"Poster", 4);
    working.tool = L"Bash";
    working.turnStartedAt = now - 221;
    working.turnOutput = 4020;
    working.lastOutputDelta = 1120;
    working.lastOutputAt = now - 4;
    for (auto [role, state, ago] : {std::tuple{L"Explore", State::kWorking, 6}, {L"Review", State::kComplete, 130}}) {
        ai_sessions::Row agent;
        agent.subagent = true;
        agent.role = role;
        agent.agentId = L"00000001";
        agent.state = state;
        agent.liveAt = now - ago;
        agent.lastTurnOutput = 1234;
        working.agents.push_back(agent);
    }
    auto side = Session(L"s2", State::kOutput, L"인쇄용 색 확인", L"Poster", 40);
    side.turnOutput = 310;
    working.children.push_back(side);

    auto asking = Session(L"s3", State::kInput, L"Rename the export presets", L"Poster", 95);
    asking.source = ai_sessions::Source::kCodex;
    asking.model = L"gpt-5.5";
    asking.contextUsed = 141000;
    auto done = Session(L"s4", State::kComplete, L"색 이름 정리", L"Poster", 2 * kHour);
    auto stale = Session(L"s5", State::kStale, L"Album cover layout study with a long title that wraps to two lines",
                         L"Album", 200);
    stale.turnStartedAt = now - 900;
    stale.turnOutput = 123400;
    stale.contextUsed = 171000;
    auto stopped = Session(L"s6", State::kInterrupted, L"", L"Album", 5 * kHour);
    return {working, asking, done, stale, stopped};
}

struct Setup {
    usage::Model model;
    std::vector<ai_sessions::Row> sessions;
    bool list = true;
    std::vector<std::wstring> hidden{};  // accounts taken off the meter
    std::wstring expanded{}, hover{};    // in the list: the session with its details open, the tag under the pointer
    std::function<void(usage_detail::Chat&)> chat{};  // a session's chat, or a new one, opened with the details
    std::wstring chatHover{}, typed{};
    double scrolled = -1;
    bool own = false, mono = false;
    wf::Size free{kAny, kAny};        // what the screen has for the popup
    std::function<void()> settled{};  // checks on the chat once it is laid out
    bloom::UsageShape shape = bloom::UsageShape::kRuler;
};

// A 1080 px screen at 225%, and one too narrow for the details and the chat beside each other, less the taskbar.
constexpr wf::Size kLow{853, 432}, kNarrow{720, 432};

// Drawn again, a part attaches as many handlers as it lets go of.
void ExpectSameHandlers(std::function<void()> draw) {
    auto count = [] {
        auto const& p = *folders::g_popup;
        size_t links = 0;
        for (auto const& row : usage_detail::g_open->saidRows) links += row.links.size();
        auto& o = *usage_detail::g_open;
        return std::array{p.handlers.size(),     p.detailHandlers.size(), p.popoverHandlers.size(), links,
                          o.headHandlers.size(), o.chipHandlers.size()};
    };
    auto before = count();
    draw();
    Expect(count() == before, L"drawing again leaves handlers behind");
}

// The chat's session, `key`, is the only one chosen, on a plate with its row's `corner`.
void ExpectChosen(std::wstring const& key, double corner) {
    using namespace usage_detail;
    g_open->chat->key = key;
    DrawSessions();
    corner = std::min(double(L().corner.row), corner);
    int chosen = 0;
    for (auto const& cell : g_open->cells) {
        if (!cell.used) continue;
        chosen++;
        for (auto const& part : cell.plate.Children()) {
            auto border = part.try_as<wuxc::Border>();  // the plate's face, or what holds the row
            if (border && border.Background())
                Expect(border.CornerRadius().TopLeft == corner, L"a chosen row lies on a plate with another corner");
        }
    }
    Expect(chosen == 1, L"not the one session is chosen");
}

// The pointer comes to `tag` in the chat and goes again: the same chips stay, lit in between.
void ExpectLit(std::wstring const& tag) {
    using namespace usage_detail;
    auto& o = *g_open;
    auto parts = [&] {
        std::vector<UIElement> all;  // held: XAML makes another object for a part nothing holds
        for (auto const& panel : {o.chatHead, o.chatChips})
            for (auto const& part : panel.Children()) all.push_back(part);
        return all;
    };
    auto fill = [&] {
        auto chip = std::ranges::find(o.chipPlates, tag, &Open::ChipPlate::tag);
        Expect(chip != o.chipPlates.end(), L"no such chip");
        return chip->plate.face.Background();
    };
    auto before = parts();
    auto rest = fill(), other = o.chipPlates.back().plate.face.Background();
    auto was = std::exchange(o.chatHover, tag);
    HoverChat(was, tag);
    auto lit = fill();
    o.chatHover = was;
    HoverChat(tag, was);
    Expect(parts() == before, L"the pointer has the chips or the head made again");
    Expect(lit != rest && fill() != lit, L"the chip under the pointer is not painted");
    Expect(o.chipPlates.back().plate.face.Background() == other, L"a chip off the pointer is painted");
}

// Every answer of the chat grows and is drawn again, its links with it.
void ExpectLinksGo() {
    using namespace usage_detail;
    auto& chat = *g_open->chat;
    if (!chat.said) return;
    auto talk = *chat.said;
    for (auto& said : talk.said) {
        if (said->who != ai_sessions::Said::Who::kReply) continue;
        auto longer = std::make_shared<ai_sessions::Said>(*said);
        longer->text += L"\n\n더 있습니다.";
        said = longer;
    }
    auto before = std::exchange(chat.said, std::make_shared<const ai_sessions::Talk>(std::move(talk)));
    ExpectSameHandlers([] { RenderChat(true); });
    chat.said = before;
    ExpectSameHandlers([] { RenderChat(true); });
}

// The model popover is left alone as the conversation is drawn again, and one with another choice
// in it stands where it was scrolled to.
void ExpectStays() {
    using namespace usage_detail;
    auto& o = *g_open;
    constexpr double kDown = 30;
    auto at = [&] { return o.popover.scroll ? o.popover.scroll.VerticalOffset() : -1; };
    auto down = [&] {
        o.popover.scroll.ChangeView(nullptr, wf::IReference<double>(kDown), nullptr, true);
        o.popover.scroll.UpdateLayout();
    };
    Expect(bool(o.popover.scroll), L"the popover fits, there is nothing to check");
    down();
    auto place = o.popover.place;
    ExpectSameHandlers([] { RenderChat(true); });
    Expect(o.popover.place == place && at() == kDown, L"the popover is made again or moves as the talk is drawn");
    o.chat->effort = L"low";
    ExpectSameHandlers([] { RenderChat(false); });
    o.popover.scroll.UpdateLayout();
    Expect(o.popover.place != place && at() == kDown, L"the popover jumps to its top");
}

Shot Details(Setup setup) {
    using namespace usage_detail;
    look::g_shape = setup.shape;
    settings::g.usage.enabled = true;
    settings::g.usage.logoColor = setup.mono ? settings::LogoColor::kMono : settings::LogoColor::kBrand;
    settings::g.usage.sessions = setup.list;
    settings::g.usage.chat = bool(setup.chat);
    usage::g_file = std::make_shared<const usage::Model>(setup.model);
    auto shown = setup.model;
    std::erase_if(shown.accounts, [&](auto& a) { return std::ranges::find(setup.hidden, a.id) != setup.hidden.end(); });
    usage::g_model = std::make_shared<const usage::Model>(shown);
    ai_sessions::g_snapshot =
        std::make_shared<const ai_sessions::Snapshot>(ai_sessions::Snapshot{setup.sessions, usage::Now()});

    Make(Anchor(), ABE_BOTTOM, setup.free);
    Expect(Width() + 2 * Padding() == (setup.list ? 392 : 344), L"wrong width of the usage window");
    auto& o = *g_open;
    o.rasterization = 2;  // as the host draws
    o.expanded = setup.expanded;
    o.hover = setup.hover;
    if (setup.chat) {
        if (setup.free.Height < kAny)
            Expect(o.chatOver == (setup.free.Width < kLow.Width), L"the chat is in the wrong place");
        auto window = RoomPadding(true);
        Expect(o.chatOver ||
                   window.Left + window.Right + 2 * Padding() + Width() + kChatGap + kChatWidth <= setup.free.Width,
               L"the details and the chat are wider than the screen");
        Chat chat;
        chat.generation = ++g_chatGeneration;
        setup.chat(chat);
        o.chatHover = setup.chatHover;
        o.chat = std::move(chat);
        Widen(true);
        o.chatBox.Text(setup.typed);
        RenderChat(true);
        o.chatPanel.Measure({kAny, kAny});
        Expect(o.chatChips.DesiredSize().Width <= ChipsRoom(), L"the chips are wider than their row");
        ExpectLit(L"menu|model");
        ExpectLinksGo();
        // A session's row and one under it, each chosen after the other.
        bool fresh = std::exchange(o.chat->fresh, false);
        auto key = o.chat->key;
        for (int again = 0; again < 2; again++) {
            ExpectChosen(L"c:s1", 16);
            ExpectChosen(L"c:s2", 12);
        }
        Expect(o.cells.size() <= 2, L"a chosen row's plate is made again");
        o.chat->key = key;
        o.chat->fresh = fresh;
    }
    auto& popup = *folders::g_popup;
    ExpectSameHandlers([&] { Fill(o.body); });
    o.body.Measure({float(Width()), kAny});
    auto margin = o.body.Margin();
    Expect(o.body.DesiredSize().Height - margin.Top - margin.Bottom <= o.most,
           L"the details are taller than the screen");
    if (o.accountsScroll) {  // the cut goes through a card
        double cut = o.accountsScroll.MaxHeight(), top = 0;
        for (auto const& card : o.accountsScroll.Content().as<wuxc::Panel>().Children()) {
            Expect(cut <= top - 8 || cut >= top + 8 || !top, L"the accounts look complete where they are cut off");
            top += card.DesiredSize().Height;
        }
    }
    auto shot = setup.own ? WithOwnShadows(popup) : Show(popup, popup.skin->corner.panel, 1);
    if (setup.chat) {
        // Where the popover goes and how far the talk is scrolled need a layout: they are set once more
        // after the first.
        auto again = std::make_shared<bool>(true);
        folders::Keep(popup, o.shell.LayoutUpdated(winrt::auto_revoke, [again, at = setup.scrolled,
                                                                        settled = setup.settled](auto&&, auto&&) {
            auto panel = g_open ? g_open->chatPanel : nullptr;
            if (!panel || !(std::abs(panel.ActualHeight() - panel.Height()) < 1) || !std::exchange(*again, false))
                return;  // as tall as the details only from the second layout on
            DrawOverlay();
            auto scroll = g_open->chatScroll;
            scroll.UpdateLayout();
            scroll.ChangeView(nullptr, wf::IReference<double>(at < 0 ? scroll.ScrollableHeight() : at), nullptr, true);
            // Out of this layout pass, within which there is no other. The host fails a scene that shows nothing.
            if (settled) {
                panel.Dispatcher().RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal, [settled] {
                    try {
                        settled();
                    } catch (...) {
                        printf("%ls\n", winrt::to_message().c_str());
                        if (!g_open) return;
                        g_open->room.Children().Clear();
                        g_open->room.Padding({});
                    }
                });
            }
        }));
    }
    return shot;
}

// ---- the chat ------------------------------------------------------------------------------------

using Who = ai_sessions::Said::Who;
using Answer = ai_sessions::Said::Answer;

std::shared_ptr<const ai_sessions::Said> Say(Who who, std::wstring text, bool steered = false) {
    static uint64_t line = 0;
    auto said = std::make_shared<ai_sessions::Said>();
    said->who = who;
    said->text = std::move(text);
    said->steered = steered;
    said->line = ++line;
    said->at = usage::Now() - 60;
    return said;
}

std::shared_ptr<const ai_sessions::Said> Tools(std::vector<ai_sessions::ToolCall> calls) {
    auto said = std::make_shared<ai_sessions::Said>(*Say(Who::kTool, L""));
    said->calls = std::move(calls);
    return said;
}

ai_sessions::Question Sizes(bool multi, std::wstring answer = {}) {
    return {L"판형",
            L"어떤 크기로 내보낼까요?",
            multi,
            {{L"A2 세로", L"벽에 붙이는 포스터"}, {L"A3 가로", L"안내문과 같은 크기"}, {L"정사각형", L""}},
            std::move(answer)};
}

std::shared_ptr<const ai_sessions::Said> Ask(ai_sessions::Question question, Answer answer) {
    auto said = std::make_shared<ai_sessions::Said>(*Say(Who::kAsk, L""));
    said->questions = {std::move(question)};
    said->answer = answer;
    said->ask = L"ask1";
    return said;
}

// The chat of the first session, with `said` in it.
void Talking(usage_detail::Chat& chat, std::vector<std::shared_ptr<const ai_sessions::Said>> said) {
    auto row = Sessions().front();
    chat.key = usage_detail::KeyOf(row);
    chat.title = row.title;
    chat.appTitle = row.title;
    chat.record = row.record;
    chat.logPath = row.logPath;
    chat.folder = row.projectPath;
    chat.model = row.model;
    chat.effort = row.effort;
    chat.mode = row.mode;
    chat.said = std::make_shared<const ai_sessions::Talk>(ai_sessions::Talk{std::move(said), true});
}

constexpr PCWSTR kAnswer =
    L"격자를 **12단**에서 `8pt` 간격으로 다시 잡았습니다.\n\n"
    L"### 바꾼 것\n"
    L"- 바깥 여백 24 → 32\n"
    L"- 제목과 날짜 사이 [기준선](https://example.com) 맞춤\n"
    L"  1. 본문은 그대로\n\n"
    L"| 판형 | 여백 |\n|---|---:|\n| A2 | 32 |\n| A3 | 24 |\n\n"
    L"> 인쇄소의 재단 여유는 3 mm입니다.\n\n"
    L"```css\n.poster { margin: 32pt; }\n```";

void Talk(usage_detail::Chat& chat) {
    Talking(chat, {Say(Who::kMe, L"포스터 여백이 좁아 보여요. 격자부터 다시 맞춰 주세요."),
                   Tools({{L"Read", L"poster.css", L"t1"}, {L"Bash", L"npm run grid", L"t2"}}),
                   Say(Who::kReply, kAnswer), Say(Who::kMe, L"제목은 조금만 더 크게요", true)});
}

void Outputs(usage_detail::Chat& chat) {
    Talking(chat, {Say(Who::kMe, L"내보내기 전에 검사해 줘"),
                   Tools({{L"Read", L"poster.css", L"t1"},
                          {L"Bash", L"npm run check", L"t2"},
                          {L"Bash", L"npm run export", L"t3"},
                          {L"mcp__fonts__list", L"", L"t4"}}),
                   Tools({{L"Grep", L"margin", L"t5"},
                          {L"Read", L"grid.json", L"t6"},
                          {L"Read", L"a.css", L"t7"},
                          {L"Edit", L"b.css", L"t8"}}),
                   Say(Who::kReply, L"검사는 통과했고 내보내기에서 글꼴 하나가 빠졌습니다.")});
    chat.openTools.insert(L"t1");
    chat.outputs[L"t2"] =
        std::make_shared<const ai_sessions::Result>(ai_sessions::Result{L"12 checks passed\n0 warnings"});
    chat.outputs[L"t3"] =
        std::make_shared<const ai_sessions::Result>(ai_sessions::Result{L"Font \"Study Sans\" is missing", true});
    chat.status = L"보냈습니다";
    chat.tone = 1;
}

// A question of a T3 Code session, answered here.
void Picks(usage_detail::Chat& chat, bool multi) {
    auto ask = Ask(Sizes(multi), Answer::kWaiting);
    Talking(chat, {Say(Who::kMe, L"포스터를 내보내 줘"), ask});
    chat.t3 = true;
    chat.t3AskedFor = ask->ask;
    chat.t3RequestId = L"r1";
    chat.t3Questions = ask->questions;
    chat.t3Picks = {multi ? std::vector<size_t>{0, 2} : std::vector<size_t>{0}};
}

void New(usage_detail::Chat& chat, bool codex, std::wstring menu) {
    chat.fresh = true;
    chat.codex = codex;
    chat.folder = L"C:\\Projects\\Poster";
    chat.model = codex ? L"gpt-5.5" : L"claude-opus-5-6";
    chat.effort = L"high";
    chat.mode = codex ? L"workspace-write" : L"auto";
    chat.ultracode = codex ? -1 : 1;
    chat.menu = std::move(menu);
    if (codex)
        chat.codexModels =
            std::make_shared<const std::vector<ai_sessions::CodexModel>>(std::vector<ai_sessions::CodexModel>{
                {L"gpt-5.5", L"GPT-5.5", L"medium", {L"low", L"medium", L"high", L"xhigh", L"max", L"ultra"}},
                {L"gpt-5.5-mini", L"GPT-5.5 mini", L"medium", {L"low", L"medium", L"high"}}});
}

Shot ChatShot(std::function<void(usage_detail::Chat&)> chat,
              std::wstring typed = {},
              double scrolled = -1,
              std::wstring hover = {}) {
    return Details({.model = Accounts(48),
                    .sessions = Sessions(),
                    .chat = std::move(chat),
                    .chatHover = std::move(hover),
                    .typed = std::move(typed),
                    .scrolled = scrolled});
}

// The usage details of the scene before go without their chat, whose closing starts a worker.
void CloseLast() {
    if (usage_detail::g_open) usage_detail::g_open->chat.reset();
    usage_detail::LetGo();
    sheet::LetGo();
}

// Open the real details from a made-up taskbar. Make builds the window without
// starting the watcher or reading the histories on this PC.
Shot Opened() {
    panel::Front front;
    settings::g.usage.enabled = settings::g.usage.sessions = settings::g.usage.chat = true;
    usage::g_file = usage::g_model = std::make_shared<const usage::Model>(Accounts(48));
    ai_sessions::g_snapshot =
        std::make_shared<const ai_sessions::Snapshot>(ai_sessions::Snapshot{Sessions(), usage::Now()});
    {
        using namespace usage_detail;
        using Key = winrt::Windows::System::VirtualKey;
        Make(front.anchor, ABE_BOTTOM, {1200, 900});
        auto flyout = folders::g_popup->flyout;
        flyout.AreOpenCloseAnimationsEnabled(false);
        flyout.ShowAt(front.anchor);
        Expect(panel::PumpUntil(3000, [&] { return flyout.IsOpen(); }), L"the details did not open");
        panel::PumpUntil(100, nullptr);
        auto host = g_open->sessionsKeys;
        Expect(host.Focus(wux::FocusState::Keyboard), L"the list took no focus");
        Expect(g_open->stops.size() > 1 && ListKey(Key::Down, false), L"no second stop");
        auto here = g_open->current;
        auto words = wux::Automation::AutomationProperties::GetName(host);
        Expect(here == g_open->stops[1].tag && words == g_open->stops[1].words, L"the second row was not announced");
        DrawSessions();
        Expect(host.FocusState() == wux::FocusState::Keyboard && g_open->current == here,
               L"the redraw lost the keys or the chosen row");
        Expect(ListKey(Key::Up, false) && g_open->current != here, L"cannot return to the first row");
        Act(g_open->current, true);
        Expect(!g_open->expanded.empty(), L"the right press did not open details");
        flyout.Hide();
        panel::PumpUntil(100, nullptr);
        CloseLast();
    }
    panel::Openings(
        front, "usage",
        [&] {
            usage_detail::Make(front.anchor, ABE_BOTTOM, {1200, 900});
            auto flyout = folders::g_popup->flyout;
            flyout.AreOpenCloseAnimationsEnabled(false);
            return flyout;
        },
        [] {
            CloseLast();
            Expect(!folders::g_popup && !usage_detail::g_open, L"usage window still held");
        });
    mock::Song();
    mock::Call(false);
    auto opened = [&](const char* what, auto make) {
        panel::Openings(
            front, what,
            [make] {
                auto flyout = make()->flyout;
                flyout.AreOpenCloseAnimationsEnabled(false);
                return flyout;
            },
            [] {
                CloseLast();
                Expect(!folders::g_popup && !sheet::g_open, L"window still held");
            });
    };
    opened("song", [&front] {
        return &sheet::Make(song_window::kKey, nullptr, front.anchor, song_window::Ground(), song_window::MainPage,
                            [] { song_window::g_page.reset(); });
    });
    opened("call", [&front] {
        return &sheet::Make(call::kKey, nullptr, front.anchor, bloom::ground::Call(), call::MainPage,
                            [] { call::g_page.reset(); });
    });
    auto done = bloom::ui::Box(8, look::Of(true).ok.mark);
    done.Width(16);
    done.Height(16);
    return {done};
}

// ---- the song's window and the call's ---------------------------------------------------------------

Shot SongShot(mock::SongPlan const& plan, bool loud = false, bool devices = false) {
    mock::Song(plan);
    if (!plan.whole) song_window::g_heard.volume.reset();
    song_window::g_loud = loud;
    auto& popup = sheet::Make(song_window::kKey, nullptr, Anchor(), song_window::Ground(), song_window::MainPage,
                              [] { song_window::g_page.reset(); });
    if (devices) {
        sheet::g_open->page.Children().Clear();
        sheet::g_open->page.Children().Append(song_window::Devices());
    }
    return Show(popup);
}

Shot CallShot(bool muted, bool devices = false) {
    mock::Song();
    mock::Call(muted);
    auto& popup =
        sheet::Make(call::kKey, nullptr, Anchor(), bloom::ground::Call(), call::MainPage, [] { call::g_page.reset(); });
    if (devices) {
        sheet::g_open->page.Children().Clear();
        sheet::g_open->page.Children().Append(call::Devices(false));
    } else {
        call::g_page->mine.Set(muted ? 0 : 0.62f);
        call::g_page->theirs.Set(0.38f);
    }
    return Show(popup);
}

}  // namespace scenes
}  // namespace

void panel::Restyle() {
    settings::Load();
    look::Update();
    auto const& f = settings::g.folders;
    folders::g_look = {f.showLabels,   f.iconSize,        f.appSpacing, f.popupGap,
                       f.cornerRadius, f.cornerSmoothing, f.popupScale};
}

std::vector<panel::Scene> panel::Scenes() {
    using namespace scenes;
    std::vector<Scene> all{
        {L"folder", [] { return FolderShot(false, true, false); }},
        {L"folder-labels", [] { return FolderShot(true, false, false); }},
        {L"folder-menu", [] { return Pointed(folders::MakeFolderMenu(kFolder, Anchor(), false, {}), 1); }},
        {L"folder-menu-loose",
         [] { return Pointed(folders::MakeFolderMenu(folders::kLooseFolder, Anchor(), false, {}), -1); }},
        {L"app-menu", [] { return Pointed(AppMenu(3), 3); }},
        {L"app-menu-short", [] { return Pointed(AppMenu(0), 0); }},
        {L"app-menu-long", LongMenu},
        {L"dissolve", [] { return Show(folders::MakeDissolvePrompt(kFolder, Anchor(), {})); }},
        {L"name", [] { return Show(folders::MakeRenamePopup(kFolder, Anchor())); }},
        {L"folder-menu-half",
         [] {
             return Pointed(Smallest([]() -> auto& { return folders::MakeFolderMenu(kFolder, Anchor(), false, {}); }),
                            1);
         }},
        {L"name-half",
         [] { return Show(Smallest([]() -> auto& { return folders::MakeRenamePopup(kFolder, Anchor()); })); }},
        {L"usage", [] { return Details({.model = Accounts(48), .sessions = Sessions()}); }},
        {L"usage-only", [] { return Details({.model = Accounts(48), .list = false}); }},
        {L"usage-line",
         [] { return Details({.model = Accounts(85), .list = false, .shape = bloom::UsageShape::kLine}); }},
        {L"usage-edge",
         [] { return Details({.model = Accounts(95), .list = false, .shape = bloom::UsageShape::kEdge}); }},
        {L"usage-number",
         [] { return Details({.model = Accounts(48), .list = false, .shape = bloom::UsageShape::kNumber}); }},
        {L"usage-mono", [] { return Details({.model = Accounts(48), .list = false, .mono = true}); }},
        {L"usage-warn", [] { return Details({.model = Accounts(85), .list = false}); }},
        {L"usage-danger", [] { return Details({.model = Accounts(95), .list = false}); }},
        {L"usage-states", [] { return Details({.model = States(), .list = false, .hidden = {L"c"}}); }},
        {L"usage-none", [] { return Details({.model = {}, .sessions = {}}); }},
        {L"usage-low", [] { return Details({.model = Many(), .sessions = Sessions(), .free = kLow}); }},
        {L"sessions-open",
         [] {
             return Details({.model = Accounts(48), .sessions = Sessions(), .expanded = L"c:s1", .hover = L"row|x:s3"});
         }},
        {L"chat", [] { return ChatShot(Talk, L"", 0); }},
        {L"chat-end", [] { return ChatShot(Talk, L"좋아요. 이대로 내보내 주세요."); }},
        {L"chat-tools", [] { return ChatShot(Outputs); }},
        {L"chat-pick", [] { return ChatShot([](auto& c) { Picks(c, false); }, L"", -1, L"pick|0.1"); }},
        {L"chat-pick-many", [] { return ChatShot([](auto& c) { Picks(c, true); }); }},
        {L"chat-pages",
         [] {
             return ChatShot([](auto& c) {
                 Picks(c, false);
                 c.t3Questions->push_back(Sizes(true));
                 c.questionPage = 1;
                 c.t3Picks.push_back({0, 2});
             });
         }},
        {L"chat-answered",
         [] {
             return ChatShot([](auto& c) {
                 Talking(c, {Ask(Sizes(false, L"A3 가로"), Answer::kGiven),
                             Ask(Sizes(true, L"A2 세로, 엽서"), Answer::kGiven)});
                 c.cannot = L"Claude 앱의 세션이 아니라(터미널 등) 여기서는 보낼 수 없습니다";
             });
         }},
        {L"chat-new", [] { return ChatShot([](auto& c) { New(c, false, L""); }); }},
        {L"chat-model", [] { return ChatShot([](auto& c) { New(c, false, L"model"); }); }},
        {L"chat-model-codex", [] { return ChatShot([](auto& c) { New(c, true, L"model"); }); }},
        {L"chat-mode", [] { return ChatShot([](auto& c) { New(c, false, L"mode"); }); }},
        {L"chat-folder", [] { return ChatShot([](auto& c) { New(c, false, L"folder"); }); }},
        {L"chat-chips",
         [] {
             return ChatShot([](auto& c) {
                 New(c, false, L"");
                 c.folder = L"C:\\Projects\\Exhibition poster series";
                 c.model = L"claude-sonnet-5-6";
                 c.mode = L"acceptEdits";
             });
         }},
        {L"chat-low",
         [] {
             return Details({.model = Accounts(48),
                             .sessions = Sessions(),
                             .chat = [](auto& c) { New(c, false, L"model"); },
                             .free = kLow,
                             .settled = ExpectStays});
         }},
        {L"chat-narrow",
         [] { return Details({.model = Many(), .sessions = Sessions(), .chat = Talk, .free = kNarrow}); }},
        {L"chat-stop",
         [] {
             return ChatShot([](auto& c) {
                 Talk(c);
                 c.t3 = c.t3Stop = true;
                 c.status = L"보내지 못했습니다";
                 c.tone = 2;
             });
         }},
        {L"song", [] { return SongShot({}); }},
        {L"song-loud", [] { return SongShot({}, true); }},
        {L"song-devices", [] { return SongShot({}, false, true); }},
        {L"song-bare",
         [] {
             return SongShot(
                 {.playing = false, .whole = false, .cover = false, .title = L"The Long Way Back From the Harbor"});
         }},
        {L"call", [] { return CallShot(false); }},
        {L"call-off", [] { return CallShot(true); }},
        {L"call-devices", [] { return CallShot(false, true); }},
        {L"shadow-folder", [] { return FolderShot(false, false, true); }},
        {L"shadow-usage", [] { return Details({.model = Accounts(48), .list = false, .own = true}); }},
    };
    if (wcsstr(GetCommandLineW(), L"openings")) all.push_back({L"openings", Opened});
    for (auto& scene : all) {
        scene.build = [build = std::move(scene.build)] {
            CloseLast();
            return build();
        };
    }
    return all;
}
