// SPDX-License-Identifier: GPL-3.0-only
// The looks of Bloom's two themes for add-ons: the colours, lines, shadows, shapes and sizes of each on dark and on
// light glass, and the colour maths behind what follows the accent. The values are those of the launcher's own table,
// but for a few inks and the light glass's last tint a hair off it, so that words read here at every transparency the
// user can set and on more planes.
// Plain values, no windows and no drawing, so a XAML flyout, a Direct2D window and a test program can all include it.
//
//   const bloom::Look& look = bloom::LookFor(bloom::StyleOf(styleKey), dark);  // the key: "pill.uiStyle"
//   bloom::Tones tones = bloom::TonesFor(look, accent);  // accent: the theme's colour of bloom_accent.h's pair
//
// Work the tones out when the style, the theme or the accent changes and keep them: they take a search in OKLCH, too
// much for every frame. All colours are 0xAARRGGBB with straight alpha, all lengths are DIPs, and a colour of 0 means
// "draw nothing". What draws asks the look for a value or a shape, never which theme it is.
//
// Glass, so that words read over any window behind it:
//   1. the blurred backdrop, its colours and its light brought into the range of Look::frost
//        composition: bloom_frost.h's effect, which Frosted counts exactly
//        XAML: AcrylicBrush with TintColor = Glass::grey, TintOpacity = 0, TintLuminosityOpacity = Glass::hold and
//              FallbackColor = Glass::fallback: the same over a white and a black window, a hair calmer between them
//   2. Look::panel over it, in a layer of its own
// Windows blurs a backdrop by a fixed amount, so past kFrosted of the user's transparency (GlassAt) the first of the
// two gives way to the window behind as it is: it is drawn at the opacity Look::haze. With glass off the panel is
// Look::solid alone.
//
// Which words go where, each at 4.5:1 with a white window behind the dark glass and a black one behind the light:
//   text                              everywhere (4:1 on `piece`, 3.5:1 on `pieceOver` and `picked`)
//   dim                               everywhere but controlOver, piece, picked, tileOn and tileOnHover
//   quiet                             the bare panel
//   faint, ok, warn, danger, the AIs  region, card; in a look that is not framed the bare panel too
//   faint                             field, raised, lead, menu and tip too
//   the marks of those hues (3:1)     plane2 too
// For any other pair ask Readable(ink, look, plane, least, on). Past kFrosted, where the user asked to see the window
// behind, every ink stays as it is there: `text` keeps 4:1, the other words 3:1 (those in the accent 2.75:1) and a mark
// 1.9:1. tools/look-check.cpp proves all of it.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <vector>

namespace bloom {

// ---- parts ----------------------------------------------------------------------------------------------------------

// Bloom's themes: 기본 (solid groups that fit together) and 글래스 (a clear frame round cards).
enum class Style { kDefault, kGlass };

// The theme a key of Bloom's names. `pebble` is an older one of glass, and an unknown one is the default, so an add-on
// older than a theme still shows a finished look.
template <class Char>
constexpr Style StyleNamed(std::basic_string_view<Char> key) {
    auto is = [&](std::string_view name) {
        return std::equal(key.begin(), key.end(), name.begin(), name.end(),
                          [](Char a, char b) { return a == Char(b); });
    };
    return is("dew") || is("pebble") || is("liquid") ? Style::kGlass : Style::kDefault;
}
constexpr Style StyleOf(std::wstring_view key) {
    return StyleNamed(key);
}
constexpr Style StyleOf(std::string_view key) {
    return StyleNamed(key);
}

// A fill from top to bottom; flat when both are the same.
struct Fill {
    uint32_t top, bottom;
    bool operator==(const Fill&) const = default;
};
constexpr Fill Flat(uint32_t colour) {
    return {colour, colour};
}

// A shadow as CSS's box-shadow counts it: how far down it lies, its blur (twice a Gaussian's deviation) and how much
// larger (negative: smaller) than the shape it is.
struct Cast {
    float down, blur, spread;
    uint32_t colour;
};

// A stop of a gradient down something, `at` from 0 (top) to 1 (bottom).
struct Rim {
    float at;
    uint32_t colour;
};

// Something that lies on the panel, drawn in this order: `outside`, `fill`, then the line of 1 DIP inside its edge, in
// the four colours of `rim` (RimStops says where), if it has one.
struct Surface {
    Fill fill{};
    Cast outside[2]{};
    uint32_t rim[4]{};

    constexpr bool Lined() const { return rim[0] || rim[1] || rim[2] || rim[3]; }
    // The same colour all the way round.
    constexpr void Ring(uint32_t colour) {
        for (uint32_t& c : rim) c = colour;
    }
};

// A surface without its shadows, for one of many or one that is drawn anew every second: a shadow is a picture to make.
constexpr Surface Shadeless(Surface s) {
    for (Cast& cast : s.outside) cast = {};
    return s;
}

// How the backdrop is treated before the tint goes over it: its colours are spread by `saturation` round their light,
// and then brought between `black`, which a black window comes to, and `white`, which a white one does, along the power
// `bend` (under 1 a dim place comes out lighter). So words read over both, and the colours behind still show.
struct Frost {
    float saturation, black, white, bend;
    bool operator==(const Frost&) const = default;
};

// How the glass follows the transparency the user set. Up to kFrosted:
struct See {
    float give;   // the part of the tint that goes
    float black;  // Frost::black by then: on light glass with less of a tint more has to be lifted
    float card;   // what is left of Look::region's fill, which stays so from there on
    // and from there to kSeeMost, as a part of what there was: over a window that nothing blurs or holds back, words
    // may need more of a tint
    float bare;  // the tint
};

// What words are read on, as it is up to kFrosted: the inks are worked out on these and stay when the glass gets
// clearer.
struct InkGround {
    Fill panel, region;
};

// The same glass for AcrylicBrush (see the top of this file).
struct Glass {
    uint32_t grey;      // what the backdrop's luminosity is brought to
    float hold;         // how far, 0 to 1
    uint32_t fallback;  // where Windows shows no transparency; the panel still goes over it
};

// A colour with a meaning: `mark` for bars, dots, rings and icons (3:1), `word` for writing (4.5:1).
struct Hue {
    uint32_t mark, word;
};

// How what is left of an account's allowance is drawn, Bloom's `usageShape`; every other level is a line or a ruler.
enum class UsageShape {
    kRuler,   // a ruler of strokes
    kLine,    // a thin line
    kNumber,  // the figure alone
    kEdge,    // round the edge of what the account stands on
};

// kLine or kRuler, as Bloom's `gaugeShape` has it for the whole app: what a page's level is drawn with when it opens.
inline std::atomic<UsageShape> g_gauge{UsageShape::kLine};

// A slider's handle, in the accent as the level it stands for: its size across the line it is on and along it, its
// corner, how far the line, `line` thick, keeps from it, and whether it floats over a shade of kHandleShade.
struct Handle {
    float across, along, corner, gap, line;
    bool floats;
};

// That shade: rings so far past the handle, all in one ink and a DIP lower than it.
inline constexpr float kHandleRings[] = {2.5f, 1.5f, 0.5f};
inline constexpr uint32_t kHandleShade = 0x1B03040C;

// How words are written: 350 is semilight, 600 semibold.
struct Type {
    float size;
    int weight;
    uint32_t ink;
};

// What the words of an add-on's window are written as.
struct Types {
    Type head;          // the window's name, or its page's
    Type caption;       // over a group, on the bare panel
    Type figure, unit;  // the one large number of a page, and the sign right behind it
    Type level;         // the number of one of several levels
    Type small;         // the same where three or more stand beside each other
    Type state;         // a state in words, where a figure would stand
    Type aside;         // beside such a number: what it is of, or when it ends
    Type name;          // the title of a card or of a question
    Type row;           // the name of one of many rows
    Type label;         // the name beside a value
    Type amount;        // that value
    Type note;          // a quieter line under a name
    Type key;           // on a button or a cell of a segmented choice
};

// The corners' radii.
struct Corners {
    float panel;                 // a flyout or a card of its own
    float sheet;                 // a large panel (the window switcher)
    float region, outer;         // Look::region in a panel, and its corners in those of the panel
    float card, note, row, key;  // a group in the panel, a small one, a row of a list, a key cap
    float segment;               // a cell of a segmented choice
    float menu;                  // a menu's card
    float track, knob;           // a switch's track and its knob
};

// Heights and widths. A control's corner is Corner(look, its height). Every window keeps to three upright lines:
// pictures begin at padX, words beside a picture at padX + seat + headGap, and what a row ends with ends padX from the
// other side.
struct Sizes {
    float window, wide;              // an add-on's window; a page with more on it is as wide
    float main, button, iconButton;  // the panel's one main button, any other, one of an icon alone
    float segment, cell, segWell;    // a segmented choice, a cell of it, and the well it has round the cells
    float switchWidth, switchHeight, switchKnob;  // the knob keeps switchGap from the track's edge
    float switchKnobWide, switchGap;
    float bar, barThin;             // a level bar, one in a tight row
    float padX;                     // from a panel's sides to what is in it
    float overHead, head;           // from the panel's edge to the title row, and that row
    float seat;                     // the plane of a window's or a row's icon
    float headIcon, headGap;        // the icon on it in a head, and from the plane to the words
    float underHead;                // from the title row to what follows
    float regionGap, between;       // from a panel's edge to Look::region; between two of them
    float captionOver, captionGap;  // from a region to the caption under it, and from that to its own region
    float room, apart;              // over and under what stands in a region; between two things in it
    float icon, iconGap;            // before a name in a region, and from it to the name
    float row, rowTwo;              // a row of a list, and one with a line under its name
    float figureRow, figureGap;     // the row of a page's figure, and from it to its gauge
};

// ---- the looks ------------------------------------------------------------------------------------------------------

struct Look {
    Style style;
    bool dark;

    Fill panel;       // the panel's tint, over the frosted backdrop
    uint32_t ground;  // what a window of middle light comes to under it, for a panel that has no window behind it
    Fill solid;       // the panel with glass off, opaque: its tint on `ground`
    Frost frost;
    float haze = 1;  // how much of the frosted backdrop covers the window behind; through the rest that is seen sharp
    See see;
    Glass glass;
    InkGround inkOn;
    Rim rim[4];       // the line inside the panel's outline
    Cast wide, foot;  // the panel's shadows: the large soft one, and the short one where it stands

    uint32_t text, dim, faint, quiet;  // `quiet` is the faint one of the bare panel
    Hue ok, warn, danger;
    Hue claude, gpt, gemini;
    uint32_t dangerFill, dangerInk;  // under the pointer on what closes a window, and the mark on it

    uint32_t line;   // between rows
    uint32_t track;  // the empty part of a level bar, a ring or a slider

    // Flat planes on the panel: under the pointer, of something to press or an app that runs, and of the chosen one.
    uint32_t plane1, plane2, plane3;
    uint32_t cap;  // a key cap on the region

    // Planes with one use each. 0 is the ground they lie on.
    uint32_t raised;                     // an icon's seat, and what lies on a region with words of its own
    uint32_t lead, leadPane;             // what matters most of several, on the panel and on a region
    uint32_t selected;                   // the chosen row
    uint32_t tile, tileOn, tileOnHover;  // a key that is on or off: off, on, and on under the pointer
    uint32_t on;                         // the seat of what is on now (Tones::on); 0: the accent
    uint32_t segWell, segOn;             // the well of a segmented choice, and its chosen cell
    uint32_t well;                       // what is typed into, and a passage of code
    uint32_t menu, menuLine;             // a menu's card, opaque, and the line round it
    uint32_t tip, tipLine;               // a tooltip's

    Surface region;               // what a panel holds lies on it, Sizes::regionGap from the panel's edge
    Surface card;                 // a group of rows
    Surface control;              // a button that is not the main one
    Fill controlOver;             // its fill under the pointer; the lines stay
    Surface chosen;               // the chosen one of several: a cell, a row; `text` and `dim` go on it
    Surface field;                // to type in
    Fill lifted;                  // what opens over the cards of a panel and hides them; opaque
    uint32_t switchOff, knobOff;  // a switch's track while off, and the knob then

    // The same two on the bare panel: a button, and the chosen one of several (an app in the bar, a window).
    Surface piece;
    Fill pieceOver;
    Surface picked;

    bool framed;   // whether the panel is a clear frame round cards: what is read lies on the region alone, and on
                   // the bare panel titles, captions and controls
    bool headLit;  // whether the icon in the title row takes the accent while what the window is for is on; Seat asks
                   // Tones::on instead
    bool tabs;     // whether a window's pages are a choice in its head, else icons there and a way back
    bool calm;     // whether the button a window of figures is opened for is a calm plane, not the accent's
    bool ownCorners;  // whether menus follow the corners the user set for the folder popups
    Handle handle;
    Types type;
    float press, app;  // the corner of what is pressed, this part of its height; and of an app's icon and its plane

    Corners corner;
    Sizes size;
};

inline constexpr uint32_t kOffWhite = 0xFFFAFAFA;  // the lightest colour Bloom fills or writes with
inline constexpr uint32_t kDarkInk = 0xFF18181B;   // its dark words on a light accent

// `top` over a `ground` that may be see-through itself, as one colour that shows the same over anything.
constexpr uint32_t Joined(uint32_t top, uint32_t ground) {
    uint32_t a = ground >> 24, b = top >> 24, all = a + b - a * b / 255, out = all << 24;
    if (!all) return 0;
    for (int s = 0; s < 24; s += 8)
        out |= ((top >> s & 0xFF) * b + (ground >> s & 0xFF) * (a * (255 - b) / 255) + all / 2) / all << s;
    return out;
}

namespace look_impl {

// The off-white that light is drawn in, and the deep blue that planes and lines are drawn in on light glass.
constexpr uint32_t Pale(uint32_t alpha) {
    return alpha << 24 | 0xFAFAFA;
}
constexpr uint32_t Navy(uint32_t alpha) {
    return alpha << 24 | 0x181C30;
}

inline constexpr uint32_t kPaper = 0xFFFAFAFB;  // the light theme's region, and what opens over it

constexpr uint32_t Laid(uint32_t top, uint32_t ground) {
    uint32_t a = top >> 24, out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8) out |= ((ground >> s & 0xFF) * (255 - a) + (top >> s & 0xFF) * a + 127) / 255 << s;
    return out;
}

// What follows from the tint and the frost: what inks are worked out on, the same glass for AcrylicBrush, and the panel
// without glass, in the colours the glass has over a grey window, so that cards stand out from it as they do from
// glass.
constexpr void Settle(Look& look) {
    look.inkOn = {look.panel, look.region.fill};
    // An AcrylicBrush leaves 1 - hold of a window's light and adds `hold` of the grey's: the frost's two ends.
    const float hold = std::clamp(1 - (look.frost.white - look.frost.black), 0.001f, 1.0f);
    const uint32_t grey = uint32_t(std::min(look.frost.black / hold, 1.0f) * 255 + 0.5f);
    look.glass = {.grey = 0xFF000000u | grey << 16 | grey << 8 | grey, .hold = hold, .fallback = look.ground};
    look.solid = {Laid(look.panel.top, look.ground), Laid(look.panel.bottom, look.ground)};
}

// What the themes have in common.
constexpr Look Common(bool dark) {
    Look l{};
    l.dark = dark;
    l.wide = {34, 62, 0, dark ? 0x7503040Cu : 0x332A2F52u};
    l.foot = {6, 14, 0, dark ? 0x3D03040Cu : 0x1A2A2F52u};
    l.text = dark ? 0xFFEAEAEA : 0xFF1F1F1F;
    l.dim = dark ? 0xFFBCBCBD : 0xFF595959;
    l.faint = dark ? 0xFFA0A0A3 : 0xFF636365;
    l.ok = dark ? Hue{0xFF4FC47F, 0xFF4FC47F} : Hue{0xFF0E793C, 0xFF006D33};
    l.warn = dark ? Hue{0xFFF4BD62, 0xFFF4BD62} : Hue{0xFF8D5300, 0xFF8D5300};
    l.danger = dark ? Hue{0xFFE77578, 0xFFF17E81} : Hue{0xFFB3363A, 0xFFAD3035};
    l.claude = dark ? Hue{0xFFE8916B, 0xFFE8916B} : Hue{0xFFB9552F, 0xFF9C441B};
    l.gpt = dark ? Hue{0xFF63C0A0, 0xFF63C0A0} : Hue{0xFF157357, 0xFF156B4F};
    l.gemini = dark ? Hue{0xFF8CB0FB, 0xFF8CB0FB} : Hue{0xFF2F61CF, 0xFF3058B9};
    l.dangerFill = dark ? 0xFFC62F35 : 0xFFD23A3E;
    l.dangerInk = kOffWhite;
    l.line = dark ? Pale(0x17) : Navy(0x1A);
    l.track = dark ? Pale(0x26) : Navy(0x29);
    l.plane1 = dark ? Pale(0x0F) : Navy(0x0D);
    l.plane2 = dark ? Pale(0x14) : Navy(0x12);
    l.plane3 = dark ? Pale(0x24) : Pale(0xDB);
    l.card.fill = Flat(dark ? Pale(0x17) : Pale(0xB8));
    l.control.fill = Flat(dark ? Pale(0x14) : Navy(0x12));
    l.well = dark ? 0x4204050Au : Navy(0x0D);
    l.segWell = l.well;
    l.segOn = l.selected = Navy(0x1A);
    l.menuLine = dark ? 0x5C03040Cu : Navy(0x1F);
    l.menu = l.tip = kPaper;
    l.tipLine = dark ? Pale(0x14) : Navy(0x14);
    l.switchOff = dark ? Pale(0x2B) : Navy(0x33);
    l.knobOff = dark ? 0xFFEAEAEA : kOffWhite;
    return l;
}

// The sizes of 기본; those both themes do not share are glass's own there.
constexpr Sizes SharedSizes() {
    return {.window = 344,
            .wide = 344,
            .main = 36,
            .button = 30,
            .iconButton = 28,
            .segment = 28,
            .cell = 24,
            .segWell = 2,
            .switchWidth = 32,
            .switchHeight = 20,
            .switchKnob = 16,
            .switchKnobWide = 16,
            .switchGap = 2,
            .bar = 4,
            .barThin = 4,
            .padX = 24,
            .overHead = 14,
            .head = 36,
            .seat = 36,
            .headIcon = 16,
            .headGap = 8,
            .underHead = 14,
            .regionGap = 8,
            .between = 4,
            .captionOver = 17,
            .captionGap = 11,
            .room = 12,
            .apart = 12,
            .icon = 16,
            .iconGap = 8,
            .row = 36,
            .rowTwo = 52,
            .figureRow = 36,
            .figureGap = 8};
}

// The words both themes write alike but for the weight of a large figure.
constexpr Types SharedTypes(const Look& l, int figure) {
    return {.head = {14, 600, l.text},
            .caption = {12.5f, 400, l.quiet},
            .figure = {26, figure, l.text},
            .unit = {12.5f, 400, l.faint},
            .level = {24, figure, l.text},
            .small = {20, figure, l.text},
            .state = {21, 600, l.text},
            .aside = {12.5f, 400, l.faint},
            .name = {13, 600, l.text},
            .row = {13, 500, l.text},
            .label = {13, 500, l.text},
            .amount = {12.5f, 400, l.faint},
            .note = {12.5f, 400, l.faint},
            .key = {13, 400, l.text}};
}

// What follows from the rest, where the theme does not give it: the chosen ones are `selected`, a field is `well`, what
// is under the pointer takes plane1 over its own, and the bare panel has the same words, buttons and chosen ones as its
// region.
constexpr void Finish(Look& l) {
    l.plane3 = l.selected;
    if (l.chosen.fill == Fill{}) l.chosen.fill = Flat(l.selected);
    if (l.field.fill == Fill{}) l.field.fill = Flat(l.well);
    if (l.controlOver == Fill{}) {
        l.controlOver = Flat(Joined(l.plane1, l.control.fill.top));
    }
    if (!l.cap) l.cap = l.plane1;
    if (l.lifted == Fill{}) l.lifted = l.card.fill;
    if (l.piece.fill == Fill{}) l.piece = l.control;
    if (l.pieceOver == Fill{}) l.pieceOver = Flat(Joined(l.plane1, l.piece.fill.top));
    if (l.picked.fill == Fill{}) l.picked = l.chosen;
    Settle(l);
}

constexpr Look DefaultLook(bool dark) {
    Look l = Common(dark);
    l.style = Style::kDefault;
    l.panel = Flat(dark ? 0xF5121214 : 0xF7F9F9F9);
    l.ground = dark ? 0xFF494949 : 0xFFCDCDCD;
    l.frost = dark ? Frost{1.255f, 0, 0.956f, 1} : Frost{1.203f, 0.011f, 1, 1};
    l.see = {.give = 0.10f, .black = dark ? 0 : 0.6145f, .card = 0.4f, .bare = 0.86f};
    l.line = dark ? 0x14FFFFFFu : 0x12000000u;
    l.track = dark ? 0x21FFFFFFu : 0x23000000u;
    l.segWell = dark ? 0x0EFFFFFFu : 0x0A000000u;
    const uint32_t rim[] = {dark ? Pale(0x10) : Pale(0x8D), dark ? Pale(0x10) : Pale(0x8B),
                            dark ? Pale(0x09) : Pale(0x50), dark ? Pale(0x09) : Pale(0x4E)};
    for (int i = 0; i < 4; i++) l.rim[i].colour = rim[i];
    l.region.fill = Flat(dark ? 0xFF1B1B1E : 0xFFFFFFFF);
    l.card.fill = Flat(dark ? 0xFF252527 : 0xFFF4F4F4);
    l.quiet = l.faint;
    l.plane2 = dark ? 0xFF252527 : 0xFFF1F1F1;
    l.raised = dark ? 0xFF252527 : Navy(0x0F);  // seen on the panel too
    l.lead = l.leadPane = dark ? 0xFF252527 : 0;
    l.tile = dark ? Pale(0x0F) : 0x0F161618;
    l.tileOn = dark ? 0xFF39393C : 0xFFDDDDDE;
    l.tileOnHover = dark ? 0xFF404043 : 0xFFD4D4D6;
    l.on = dark ? 0xFF404043 : 0xFFDDDDDE;
    if (dark) l.selected = 0xFF2E2E30, l.segOn = 0xFF38383A, l.menu = l.tip = 0xFF1C1C1E;
    l.control.fill = Flat(dark ? Pale(0x0E) : Navy(0x11));
    if (dark) l.piece.fill = Flat(0xFF252527);             // solid on the bar, as `picked` is
    l.picked.fill = Flat(dark ? 0xFF2E2E30 : 0xFFE3E3E8);  // solid, as the other planes on the bar are
    l.tabs = l.calm = true;
    l.ownCorners = true;
    l.handle = {.across = 14, .along = 14, .corner = 7, .gap = 0, .line = 4, .floats = false};
    l.press = 0.22f, l.app = 0.23f;
    l.corner = {.panel = 14,
                .sheet = 14,
                .region = 10,
                .outer = 12,
                .card = 12,
                .note = 12,
                .row = 7,
                .key = 4,
                .segment = 7,
                .menu = 12,
                .track = 10,
                .knob = 8};
    l.size = SharedSizes();
    l.type = SharedTypes(l, 500);
    Finish(l);
    return l;
}

constexpr Look GlassLook(bool dark) {
    Look l = Common(dark);
    l.style = Style::kGlass;
    l.framed = l.headLit = true;
    // The lit end and the shaded end keep the same transparency. Check reading
    // contrast at both ends, including where the background turns white.
    l.text = dark ? 0xFFF4F4F5 : 0xFF1F1F1F;
    l.panel = dark ? Fill{0x8F191A1F, 0x8F0F1014} : Fill{0x8AFAFAFA, 0x8AF1F2F5};
    l.ground = dark ? 0xFF393A40 : 0xFFD6D7DA;
    l.frost = dark ? Frost{1.85f, 0.055f, 0.42f, 0.62f} : Frost{1.90f, 0.58f, 0.985f, 1.15f};
    l.see = {.give = dark ? 0.45f : 0.41f,
             .black = l.frost.black,
             .card = dark ? 0.464f : 0.564f,
             .bare = dark ? 1.91f : 1.69f};
    const uint32_t rim[] = {dark ? Pale(0x70) : Pale(0xFA), dark ? Pale(0x22) : Pale(0x87),
                            dark ? Pale(0x0F) : Pale(0x52), dark ? Pale(0x3A) : Pale(0xC2)};
    for (int i = 0; i < 4; i++) l.rim[i].colour = rim[i];
    l.wide = {30, 70, 0, dark ? 0x6B03040Cu : 0x332A2F52u};
    l.foot = {6, 16, 0, dark ? 0x3D03040Cu : 0x1A2A2F52u};
    l.dim = l.quiet = dark ? 0xFFC8C8CA : 0xFF3F4350;
    l.faint = dark ? 0xFFB3B3B5 : 0xFF555968;
    if (dark) {
        l.ok = {0xFF58C98F, 0xFF58C98F};
        l.danger = {0xFFEB8184, 0xFFEB8184};
    } else {
        l.ok = {0xFF146E44, 0xFF146E44};
        l.danger = {0xFFAE3438, 0xFFAE3438};
    }
    l.track = dark ? Pale(0x29) : Navy(0x29);
    l.plane2 = dark ? Pale(0x1A) : Navy(0x12);
    l.cap = l.plane2;
    l.raised = dark ? Pale(0x12) : Navy(0x0B);
    l.lead = dark ? 0xE02F3139 : 0;
    l.leadPane = dark ? 0xE02F3139 : Navy(0x0B);
    l.selected = dark ? Pale(0x1C) : Navy(0x13);
    l.tile = dark ? Pale(0x16) : Navy(0x10);
    l.tileOn = dark ? Pale(0x24) : Navy(0x1C);
    l.tileOnHover = dark ? Pale(0x30) : Navy(0x29);
    if (dark)
        l.segWell = Pale(0x0F), l.segOn = Pale(0x24), l.well = Pale(0x12), l.menu = l.tip = 0xFF26282F,
        l.tipLine = Pale(0x1F);
    l.region.fill = Flat(dark ? 0xDC1B1B1E : 0xE2FAFAFB);
    l.card.fill = Flat(dark ? Pale(0x12) : Navy(0x0B));
    l.control.fill = Flat(dark ? Pale(0x1A) : Navy(0x11));
    l.controlOver = Flat(dark ? Pale(0x29) : Navy(0x1D));
    l.lifted = Flat(dark ? 0xFF2B2D34 : 0xFFF4F4F7);
    l.switchOff = dark ? Pale(0x30) : Navy(0x33);
    // A piece of the glass, lit from above.
    const uint32_t ring = dark ? Pale(0x21) : Pale(0xD9);
    l.piece = {.fill = dark ? Fill{Pale(0x2B), Pale(0x17)} : Fill{Pale(0xDB), Pale(0x9E)},
               .outside = {dark ? Cast{2, 8, 0, 0x2E03040C} : Cast{2, 9, 0, 0x212A2F52}},
               .rim = {dark ? Pale(0x4D) : ring, ring, ring, ring}};
    l.pieceOver = dark ? Fill{Pale(0x3D), Pale(0x26)} : Fill{Pale(0xF5), Pale(0xCC)};
    l.picked = l.piece;
    l.picked.fill = dark ? Fill{Pale(0x3D), Pale(0x1F)} : l.pieceOver;
    l.handle = {.across = 14, .along = 14, .corner = 7, .gap = 0, .line = 4, .floats = false};
    l.press = 0.24f, l.app = 0.23f;
    l.corner = {.panel = 16,
                .sheet = 16,
                .region = 13,
                .outer = 13,
                .card = 13,
                .note = 13,
                .row = 8,
                .key = 4,
                .segment = 7,
                .menu = 13,
                .track = 10,
                .knob = 8};
    l.size = SharedSizes();
    l.size.regionGap = 12, l.size.between = 8;
    l.type = SharedTypes(l, 500);
    l.type.caption.weight = 600, l.type.caption.ink = l.text;
    Finish(l);
    return l;
}

inline constexpr Look kLooks[2][2] = {{DefaultLook(false), DefaultLook(true)}, {GlassLook(false), GlassLook(true)}};

}  // namespace look_impl

// The look of a theme on dark or on light glass.
constexpr const Look& LookFor(Style style, bool dark) {
    return look_impl::kLooks[int(style)][dark];
}

// The ink of an add-on's icon in the taskbar, and its amber and red.
struct BarInk {
    uint32_t text, warn, danger;
};
constexpr BarInk BarInkOf(const Look& look) {
    return {look.text, look.warn.mark, look.danger.mark};
}

// The corner of a button or a field `height` tall; one much taller than a button has the card's.
constexpr float Corner(const Look& look, float height) {
    constexpr float kTallest = 52;
    return height <= kTallest ? look.press * height : std::max(look.corner.card, 16.0f);
}

// Where the four colours of the line inside a shape's edge lie down it: at its top, below its upper corners, above its
// lower ones and at its bottom.
constexpr Rim RimAt(const uint32_t (&colours)[4], int i, float height, float radius) {
    float bend = std::clamp(radius / std::max(height, 1.0f), 0.01f, 0.36f);
    const float at[] = {0, bend, 1 - bend, 1};
    return {at[i], colours[i]};
}

// ---- colour maths ---------------------------------------------------------------------------------------------------

// The least contrast of words, and of a mark that is no word (WCAG's 4.5:1 and 3:1).
inline constexpr double kWordContrast = 4.5, kMarkContrast = 3;

// Lightness (0 to 1), chroma and hue (degrees) in a space where equal steps look equal: a colour made lighter or
// darker here keeps the hue it is seen as.
struct Oklch {
    double l, c, h;
};

namespace look_impl {

// Rounded as Bloom's Math.Round does, halves to the even number, so that a worked-out colour matches Bloom's.
inline uint32_t Byte(double v) {
    return uint32_t(std::nearbyint(std::clamp(v, 0.0, 255.0)));
}

inline double Channel(uint32_t c, int shift) {
    return double((c >> shift) & 0xFF);
}

inline double Linear(double v) {
    v /= 255;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

inline double Gamma(double v) {
    v = std::clamp(v, 0.0, 1.0);
    return 255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055);
}

// The linear sRGB channels of `k`, and whether all three are inside sRGB (a slack for the matrices' rounding).
inline bool Fits(Oklch k, double rgb[3]) {
    constexpr double kDegree = 3.14159265358979323846 / 180, kSlack = 1e-6;
    double a = k.c * std::cos(k.h * kDegree), b = k.c * std::sin(k.h * kDegree);
    auto cube = [](double v) { return v * v * v; };
    double l = cube(k.l + 0.3963377774 * a + 0.2158037573 * b);
    double m = cube(k.l - 0.1055613458 * a - 0.0638541728 * b);
    double s = cube(k.l - 0.0894841775 * a - 1.2914855480 * b);
    rgb[0] = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    rgb[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    rgb[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    return std::all_of(rgb, rgb + 3, [](double v) { return v >= -kSlack && v <= 1 + kSlack; });
}

}  // namespace look_impl

// The colour with the alpha `share` (0 to 1) instead of its own.
inline uint32_t Faded(uint32_t colour, double share) {
    return look_impl::Byte(255 * share) << 24 | (colour & 0x00FFFFFF);
}

// WCAG's relative luminance; alpha is not read.
inline double Luminance(uint32_t colour) {
    auto linear = [&](int shift) {
        double v = look_impl::Channel(colour, shift) / 255;
        return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(16) + 0.7152 * linear(8) + 0.0722 * linear(0);
}

// WCAG's contrast of two opaque colours, 1 to 21.
inline double Contrast(uint32_t a, uint32_t b) {
    double x = Luminance(a), y = Luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

// `top` as it shows on the opaque `ground`.
inline uint32_t Over(uint32_t top, uint32_t ground) {
    double a = look_impl::Channel(top, 24) / 255;
    uint32_t out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8)
        out |= look_impl::Byte(look_impl::Channel(ground, s) * (1 - a) + look_impl::Channel(top, s) * a) << s;
    return out;
}

// `share` of `a` with the rest `b`, weighted by their alphas (CSS's color-mix): a see-through one counts for less.
inline uint32_t Mix(uint32_t a, uint32_t b, double share) {
    double wa = look_impl::Channel(a, 24) / 255 * share, wb = look_impl::Channel(b, 24) / 255 * (1 - share);
    double all = wa + wb;
    if (all <= 0) return 0;
    uint32_t out = look_impl::Byte(255 * all) << 24;
    for (int s = 0; s < 24; s += 8)
        out |= look_impl::Byte((look_impl::Channel(a, s) * wa + look_impl::Channel(b, s) * wb) / all) << s;
    return out;
}

// The colour of a fill at `y`, 0 (top) to 1 (bottom).
inline uint32_t At(Fill fill, double y) {
    uint32_t out = 0;
    for (int s = 0; s < 32; s += 8)
        out |= look_impl::Byte(look_impl::Channel(fill.top, s) * (1 - y) + look_impl::Channel(fill.bottom, s) * y) << s;
    return out;
}

inline Oklch ToOklch(uint32_t colour) {
    using namespace look_impl;
    double r = Linear(Channel(colour, 16)), g = Linear(Channel(colour, 8)), b = Linear(Channel(colour, 0));
    double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    double x = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    double y = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
    double hue = std::atan2(y, x) * 180 / 3.14159265358979323846;
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, std::sqrt(x * x + y * y),
            hue < 0 ? hue + 360 : hue};
}

// The opaque colour at `k`; where sRGB cannot show that much chroma, the most it shows at the same lightness and hue.
inline uint32_t FromOklch(Oklch k) {
    using namespace look_impl;
    double rgb[3];
    if (!Fits(k, rgb)) {
        double low = 0, high = k.c;
        for (int i = 0; i < 20; i++) {
            double middle = (low + high) / 2;
            (Fits({k.l, middle, k.h}, rgb) ? low : high) = middle;
        }
        Fits({k.l, low, k.h}, rgb);
    }
    return 0xFF000000u | Byte(Gamma(rgb[0])) << 16 | Byte(Gamma(rgb[1])) << 8 | Byte(Gamma(rgb[2]));
}

// Whether an accent is a gray (HSL saturation under 0.06), which tints nothing.
inline bool IsGray(uint32_t accent) {
    double r = look_impl::Channel(accent, 16) / 255, g = look_impl::Channel(accent, 8) / 255,
           b = look_impl::Channel(accent, 0) / 255;
    double high = std::max({r, g, b}), low = std::min({r, g, b}), sum = high + low;
    if (high - low < 1e-9) return true;
    return (high - low) / (sum > 1 ? 2 - sum : sum) < 0.06;
}

// A plane one tone further than `fill`: what is held down, or under the pointer.
constexpr Fill Further(const Look& look, Fill fill) {
    return {Joined(look.plane1, fill.top), Joined(look.plane1, fill.bottom)};
}

// ---- a ruler --------------------------------------------------------------------------------------------------------

// The strokes of a ruler: how high those at the ends, the half and the quarters are, and the others.
inline constexpr double kRulerHigh = 14, kRulerLow = 10;

// How many there are on `width`: one at its start, and in each quarter one more for about every 24 of it.
constexpr int RulerStrokes(double width) {
    return 4 * std::max(1, int(width / 24 + 0.5)) + 1;
}

// The last stroke that is lit, of the one at the start (0) and those up to `last`: -1 for nothing, and the one at the
// end only for a whole share.
constexpr int LitStrokes(double share, int last) {
    if (share <= 0) return -1;
    if (share >= 1) return last;
    return std::min(int(share * last + 0.5), last - 1);
}

// ---- gradients down a shape -----------------------------------------------------------------------------------------

// A fill down a shape.
inline std::vector<Rim> FillStops(Fill fill) {
    return {{0, fill.top}, {1, fill.bottom}};
}

// The line inside the edge of a shape `height` tall with corners of `radius`: a surface's, and the panel's.
inline std::vector<Rim> RimStops(const uint32_t (&colours)[4], float height, float radius) {
    std::vector<Rim> stops;
    for (int i = 0; i < 4; i++) stops.push_back(RimAt(colours, i, height, radius));
    return stops;
}
inline std::vector<Rim> RimStops(const Look& look, float height, float radius) {
    const uint32_t colours[] = {look.rim[0].colour, look.rim[1].colour, look.rim[2].colour, look.rim[3].colour};
    return RimStops(colours, height, radius);
}

// ---- what lies behind words -----------------------------------------------------------------------------------------

// How much of the red, green and blue there is in a colour's light (Rec. 709).
inline constexpr float kLight[3] = {0.2126f, 0.7152f, 0.0722f};

// What the frost makes of one colour behind it, before the tint goes over it.
inline uint32_t Frosted(const Look& look, uint32_t backdrop) {
    const Frost& f = look.frost;
    double c[3], light = 0;
    for (int i = 0; i < 3; i++) {
        c[i] = look_impl::Channel(backdrop, 16 - 8 * i) / 255;
        light += kLight[i] * c[i];
    }
    uint32_t out = 0xFF000000u;
    for (int i = 0; i < 3; i++) {
        double spread = std::clamp(light + f.saturation * (c[i] - light), 0.0, 1.0);
        out |= look_impl::Byte(255 * (f.black + (f.white - f.black) * std::pow(spread, f.bend))) << (16 - 8 * i);
    }
    return out;
}

// What AcrylicBrush makes of it with Look::glass: the backdrop's own colour at the grey's luminosity, as far as `hold`.
inline uint32_t Held(const Glass& glass, uint32_t backdrop) {
    return Mix(glass.grey, backdrop | 0xFF000000u, glass.hold);
}

// What of a panel something lies on. kEither: in a look that is not framed on both, in one that is on the region, and
// with no plane of its own under it on the bare panel.
enum class On { kEither, kPanel, kRegion };

// The least contrast of `ink` on `plane` (0: none) anywhere it lies (`on`), with glass off and over the hardest
// windows: a white and a black one. Glass clearer than kFrosted counts as it is there (InkGround).
inline double LeastContrast(uint32_t ink, const Look& look, Fill plane = {}, On on = On::kEither) {
    if (on == On::kEither && look.framed) on = plane == Fill{} ? On::kPanel : On::kRegion;
    double own = Luminance(ink), least = 21;
    auto lies = [&](uint32_t ground) {
        for (uint32_t part : {plane.top, plane.bottom}) {
            double light = Luminance(Over(part, ground));
            least = std::min(least, (std::max(own, light) + 0.05) / (std::min(own, light) + 0.05));
        }
    };
    auto behind = [&](uint32_t panel) {
        if (on != On::kRegion) lies(panel);
        if (on != On::kPanel) lies(Over(look.inkOn.region.top, panel));
    };
    for (int y = 0; y < 2; y++) {
        behind(At(look.solid, y));
        for (uint32_t window : {0xFFFFFFFFu, 0xFF000000u}) behind(Over(At(look.inkOn.panel, y), Frosted(look, window)));
    }
    return least;
}

namespace look_impl {

inline constexpr double kStep = 0.005;  // of OKLCH lightness, about one step of a byte

// What a searched colour keeps over the contrast asked for: LeastContrast looks at the ends of the gradients, and
// between them a rounded colour may be a hair harder.
inline constexpr double kSpare = 0.05;

// The colour nearest `ink` along its own hue, lighter or darker, for which `reads` holds; `ink` itself when it does.
template <class Reads>
uint32_t Moved(uint32_t ink, bool lighter, double step, Reads&& reads) {
    ink |= 0xFF000000u;
    if (reads(ink)) return ink;
    constexpr double kLightest = 0.985, kDarkest = 0.2;  // off-white and the dark ink: never pure white or black
    Oklch k = ToOklch(ink);
    for (int n = 1;; n++) {
        double l = lighter ? k.l + n * step : k.l - n * step;
        if (lighter ? l > kLightest : l < kDarkest) return lighter ? kOffWhite : kDarkInk;
        uint32_t c = FromOklch({l, k.c, k.h});
        if (reads(c)) return c;
    }
}

}  // namespace look_impl

// `ink`, or the nearest colour of its hue that reads on the opaque `ground` at `least`.
inline uint32_t Readable(uint32_t ink, uint32_t ground, double least = kWordContrast) {
    bool lighter = Contrast(kOffWhite, ground) > Contrast(kDarkInk, ground);
    return look_impl::Moved(ink, lighter, look_impl::kStep, [&](uint32_t c) { return Contrast(c, ground) >= least; });
}

// ... that reads on `plane` of a look's panel, whatever window is behind the glass.
inline uint32_t Readable(uint32_t ink,
                         const Look& look,
                         Fill plane = {},
                         double least = kWordContrast,
                         On on = On::kEither) {
    bool lighter = LeastContrast(kOffWhite, look, plane, on) > LeastContrast(kDarkInk, look, plane, on);
    return look_impl::Moved(ink, lighter, look_impl::kStep,
                            [&](uint32_t c) { return LeastContrast(c, look, plane, on) >= least + look_impl::kSpare; });
}

// The red words on a plain button, with the pointer on it or not.
inline uint32_t DangerWords(const Look& look) {
    return Readable(Readable(look.danger.word, look, look.control.fill), look, look.controlOver);
}

// Bloom's 유리 투명도 ("glassTransparency" in its settings.json): its range, what the looks are made for, and how far
// the tint alone thins. Past that the blurred picture itself goes, down to kLeastHaze of it.
inline constexpr int kSeeLeast = 15, kOwnSee = 30, kFrosted = 75, kSeeMost = 100;
inline constexpr double kLeastHaze = 0.2;

// Its 카드 투명도 ("cardTransparency", percent) while the user has chosen none: a card gives way with the glass.
inline constexpr int kOwnCards = -1;

namespace look_impl {

// The fill with `share` of its alpha.
inline Fill Thin(Fill fill, double share) {
    for (uint32_t* end : {&fill.top, &fill.bottom}) *end = Faded(*end, std::min(Channel(*end, 24) / 255 * share, 1.0));
    return fill;
}

// The look with its tint thinned by `past` of what See gives (under 0: thickened).
inline Look Thinned(const Look& look, double past) {
    Look out = look;
    out.panel = Thin(look.panel, 1 - look.see.give * past);
    out.frost.black += float((look.see.black - look.frost.black) * std::max(past, 0.0));
    Settle(out);
    return out;
}

// The fill at `clear` percent, but as solid as it takes for the AIs' colours to be told on what lies on it, and no
// more solid for that than it is by itself.
inline Fill Chosen(const Look& look, int clear) {
    constexpr double kTold = 2.85;
    constexpr uint32_t kLeast = 0x33;
    const uint32_t own = look.region.fill.top >> 24;
    auto at = [&](uint32_t alpha) { return Flat((look.region.fill.top & 0xFFFFFF) | alpha << 24); };
    auto told = [&](uint32_t alpha) {
        Look other = look;
        other.inkOn.region = at(alpha);
        for (uint32_t mark : {look.claude.mark, look.gpt.mark, look.gemini.mark})
            if (LeastContrast(mark, other, Flat(look.tile), On::kRegion) < kTold) return false;
        return true;
    };
    uint32_t least = std::min(own, kLeast), most = own;
    while (least < most) {
        uint32_t middle = (least + most) / 2;
        told(middle) ? most = middle : least = middle + 1;
    }
    return at(std::max(uint32_t(255 * (100 - std::clamp(clear, 0, 100)) / 100.0 + 0.5), least));
}

// The words on a region that has given way, as much lighter or deeper as they need: what is behind them is then
// nearer to the bare glass. `sharp`: past kFrosted, where a window seen sharp takes a tenth of what the text has.
inline void ReadOnRegion(Look& look, bool sharp) {
    const On on = look.framed ? On::kRegion : On::kEither;
    const Fill none{}, card = look.card.fill, two = Flat(look.plane2);
    auto read = [&](uint32_t& ink, std::initializer_list<Fill> planes, double least) {
        const uint32_t was = ink;
        for (Fill plane : planes) ink = Readable(ink, look, plane, least, on);
        if (ink == was) return;
        Types& t = look.type;
        for (Type* type : {&t.head, &t.caption, &t.figure, &t.unit, &t.level, &t.small, &t.state, &t.aside, &t.name,
                           &t.row, &t.label, &t.amount, &t.note, &t.key})
            if (type->ink == was && &ink != &look.quiet) type->ink = ink;
    };
    read(look.text, {Flat(Joined(look.segOn, look.segWell)), look.controlOver, Flat(look.tileOnHover)},
         sharp ? kWordContrast * 1.1 : kWordContrast);
    read(look.dim, {none, card, Flat(Joined(look.segOn, look.segWell)), look.chosen.fill, look.control.fill},
         kWordContrast);
    read(look.faint, {none, card, look.field.fill, Flat(look.raised), Flat(look.lead), Flat(look.leadPane)},
         kWordContrast);
    for (Hue Look::* hue : {&Look::ok, &Look::warn, &Look::danger, &Look::claude, &Look::gpt, &Look::gemini}) {
        read((look.*hue).word, {none, card}, kWordContrast);
        read((look.*hue).mark, {none, card, two}, kMarkContrast);
    }
}

// How much of the frosted backdrop is left `clear` of the way from kFrosted to kSeeMost.
constexpr double HazeAt(double clear) {
    return 1 - (1 - kLeastHaze) * clear;
}

// What a white window behind dark glass comes to there, before the tint, and a black one behind light glass.
constexpr double Hardest(const Look& look, double clear) {
    return look.dark ? 1 - HazeAt(clear) * (1 - look.frost.white) : HazeAt(clear) * look.frost.black;
}

// The alpha (0 to 1) of the tint `end` there, whose own is that at kFrosted; at kSeeMost it is See::bare of it. A tint
// that has to thicken does so no sooner than the words need it: what comes through of the window that is hardest on
// them is then as bright all along as it is at kSeeMost.
constexpr double Bared(const Look& look, uint32_t end, double clear) {
    double frosted = (end >> 24) / 255.0, bare = look.see.bare;
    if (bare <= 1) return frosted * (1 + (bare - 1) * clear * clear);
    double own = (end >> 8 & 0xFF) / 255.0, last = Hardest(look, 1), now = Hardest(look, clear);
    double held = last + (own - last) * frosted * bare;
    return std::max(frosted, (now - held) / (now - own));
}

}  // namespace look_impl

// The look with its glass at `see`. A higher one thins the tint and what lies on it, and past kFrosted the blur gives
// way too. `cards`: the transparency the user chose for what lies on it.
inline Look GlassAt(const Look& look, int see, int cards = kOwnCards) {
    see = std::clamp(see, kSeeLeast, kSeeMost);
    double past = double(std::min(see, kFrosted) - kOwnSee) / (kFrosted - kOwnSee);
    Look out = look_impl::Thinned(look, past);
    out.region.fill = look_impl::Thin(look.region.fill, 1 + (look.see.card - 1) * std::max(past, 0.0));
    if (cards != kOwnCards) out.region.fill = look_impl::Chosen(out, cards);
    out.inkOn.region = out.region.fill;
    if (out.region.fill != look.region.fill) look_impl::ReadOnRegion(out, see > kFrosted);
    if (see <= kFrosted) return out;
    double clear = double(see - kFrosted) / (kSeeMost - kFrosted);
    out.haze = float(look_impl::HazeAt(clear));
    for (uint32_t* end : {&out.panel.top, &out.panel.bottom}) *end = Faded(*end, look_impl::Bared(out, *end, clear));
    return out;
}

// The look with its tint at `strength`, from 0 (as thin as at kFrosted) over 0.5 (its own) to 1 (opaque).
inline Look TintAt(const Look& look, double strength) {
    strength = std::clamp(strength, 0.0, 1.0);
    if (strength <= 0.5) return look_impl::Thinned(look, 1 - 2 * strength);
    Look out = look;
    double more = 2 * strength - 1;
    for (uint32_t* end : {&out.panel.top, &out.panel.bottom}) {
        double own = look_impl::Channel(*end, 24) / 255;
        *end = Faded(*end, own + (1 - own) * more);
    }
    look_impl::Settle(out);
    return out;
}

// ---- what follows the accent ----------------------------------------------------------------------------------------

// A level wide enough to hold words, and the words over it.
struct Level {
    Fill fill{};
    uint32_t ink = 0;
};

struct Tones {
    uint32_t accent;      // bars, rings and dots; the user's colour, moved only when it is lost on the panel
    uint32_t onAccent;    // a glyph or a knob on `accent`; words belong on `main`
    uint32_t accentText;  // words in the accent, where the look has its `faint` and on plane1
    uint32_t on, onInk;   // the seat of what is on now, and the icon on it

    // The main button, one to a window: the accent, as light or as deep as the words on it need.
    Surface main;
    Fill mainOver, mainDown;  // under the pointer, and held
    uint32_t mainInk;
};

// The ink on an accent: the usual one of dark or of light glass while it reads there, else the one that contrasts more.
inline uint32_t OnAccent(const Look& look, uint32_t accent) {
    uint32_t own = look.dark ? kDarkInk : kOffWhite, other = look.dark ? kOffWhite : kDarkInk;
    double contrast = Contrast(own, accent);
    return contrast >= kWordContrast || contrast >= Contrast(other, accent) ? own : other;
}

// A filled row or button under kOffWhite words in both themes. Give it the light theme's accent in both, as Bloom
// does: it is darkened until the words read, and in the dark theme lifted again where it would be lost on the panel.
inline uint32_t SelectionShade(uint32_t lightAccent, bool dark) {
    constexpr double kShadeStep = 0.01, kStandOut = 1.4;
    constexpr uint32_t kGround = 0xFF202025;
    auto reads = [](uint32_t c) { return Contrast(c, kOffWhite) >= kWordContrast; };
    uint32_t shade = look_impl::Moved(lightAccent, false, kShadeStep, reads);
    if (!dark || Contrast(shade, kGround) >= kStandOut) return shade;
    Oklch k = ToOklch(shade);
    for (int n = 1; k.l + n * kShadeStep < 1; n++) {
        uint32_t lighter = FromOklch({k.l + n * kShadeStep, k.c, k.h});
        if (!reads(lighter)) break;
        shade = lighter;
    }
    return shade;
}

namespace look_impl {

// The colour, opaque, with off-white for a white and the dark ink for a black: Bloom fills nothing with pure ones, but
// a colour of the user's own may be one.
constexpr uint32_t Tamed(uint32_t colour) {
    uint32_t r = colour >> 16 & 0xFF, g = colour >> 8 & 0xFF, b = colour & 0xFF;
    if (r > 0xFA && g > 0xFA && b > 0xFA) return kOffWhite;
    if (r < 0x18 && g < 0x18 && b < 0x18) return kDarkInk;
    return colour | 0xFF000000u;
}

// A fill for words in `ink`: each end moved away from the ink until they read. Between two different ends the rounded
// colours may be a hair harder (kSpare).
inline Fill Clear(Fill fill, uint32_t ink) {
    bool lighter = Luminance(ink) < 0.18;
    double least = kWordContrast + (fill.top == fill.bottom ? 0 : kSpare);
    auto end = [&](uint32_t c) {
        return Moved(c, lighter, 0.01, [&](uint32_t m) { return Contrast(ink, m) >= least; });
    };
    return {end(fill.top), end(fill.bottom)};
}

}  // namespace look_impl

// A wide level in a colour with a meaning (an AI's or a state's `mark`), with Look::text over it: a thin wash of it.
inline Level LevelFor(const Look& look, uint32_t colour) {
    double share = look.dark ? 0.30 : 0.26;
    while (share > 0.02 && LeastContrast(look.text, look, Flat(Faded(colour, share))) < kWordContrast) share -= 0.02;
    return {.fill = Flat(Faded(colour, share)), .ink = look.text};
}

// Everything a look takes from the accent, which is the theme's colour of the accent's pair.
inline Tones TonesFor(const Look& look, uint32_t accent) {
    using namespace look_impl;
    accent = Tamed(accent);
    Tones t{};

    // An accent is lost on the panel under 2.9:1 against the dark theme's lightest solid panel, or against the light
    // window that Bloom's presets are made for: the faintest of them there, tangerine, has 2.96 and stays as it is.
    constexpr double kLost = 2.9;
    uint32_t behind = look.dark ? 0xFF252527 : 0xFFE9EAED;
    t.accent = Moved(accent, look.dark, kStep, [&](uint32_t c) { return Contrast(c, behind) >= kLost; });
    // and on a region that has given way under this
    constexpr double kLevel = 2.6;
    const On on = look.framed ? On::kRegion : On::kEither;
    if (LeastContrast(t.accent, look, {}, on) < kLevel) t.accent = Readable(t.accent, look, {}, kLevel, on);
    t.onAccent = OnAccent(look, t.accent);
    t.accentText = t.accent;
    for (Fill plane : {look.framed ? look.region.fill : Fill{}, look.card.fill, Flat(look.plane1)})
        t.accentText = Readable(t.accentText, look, plane);

    t.on = look.on ? look.on : t.accent;
    t.onInk = look.on ? look.text : t.onAccent;

    t.mainInk = t.onAccent;
    t.main.fill = Clear(Flat(t.accent), t.mainInk);
    // under the pointer a step away from its ink, so the words only gain
    uint32_t away = Luminance(t.mainInk) < 0.18 ? kOffWhite : kDarkInk;
    t.mainOver = Flat(Mix(away, t.main.fill.top, 0.18));
    t.mainDown = Clear(Flat(Mix(t.mainInk, t.main.fill.top, 0.20)), t.mainInk);
    return t;
}

// The same from an accent's pair (bloom_accent.h's AccentPair): takes the look's theme's colour of it.
template <class Pair>
    requires requires(const Pair& p) {
        { p.dark } -> std::convertible_to<uint32_t>;
        { p.light } -> std::convertible_to<uint32_t>;
    }
Tones TonesFor(const Look& look, const Pair& pair) {
    return TonesFor(look, look.dark ? pair.dark : pair.light);
}

}  // namespace bloom
