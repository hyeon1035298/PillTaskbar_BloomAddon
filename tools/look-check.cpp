// SPDX-License-Identifier: GPL-3.0-only
//
// Checks common/bloom_look.h, the values Bloom's add-ons take their look from: in every style and theme, with every
// accent, words read at 4.5:1 and marks at 3:1 on what is really behind them, over any window behind the glass and
// with glass off (a little less where the user made the glass so clear that the window shows sharp), and the sizes fit
// into each other. And that Bloom's settings.json is read as Bloom writes it. Built and run by tools/look-check.sh.
//
//   look-check          runs the checks; the exit code is the number of those that failed
//   look-check --dump   writes every value as JSON, for a picture of swatches

#include "bloom_accent.h"
#include "bloom_look.h"
#include "bloom_settings.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <tuple>
#include <vector>

using namespace bloom;

namespace {

int g_checks, g_failed;

[[gnu::format(printf, 2, 3)]] void Check(bool ok, const char* format, ...) {
    g_checks++;
    if (ok) return;
    g_failed++;
    // an accent swept through the whole range may fail thousands of times for one wrong value
    if (g_failed > 60) return;
    va_list args;
    va_start(args, format);
    std::printf("failed: ");
    std::vprintf(format, args);
    std::printf("\n");
    va_end(args);
}

std::string NameOf(const Look& look) {
    return std::string(look.style == Style::kGlass ? "glass" : "default") + (look.dark ? " dark" : " light");
}

std::vector<const Look*> Looks() {
    std::vector<const Look*> all;
    for (Style style : {Style::kDefault, Style::kGlass})
        for (bool dark : {true, false}) all.push_back(&LookFor(style, dark));
    return all;
}

// Every colour a window behind the glass is tried in: the corners of sRGB and steps between them.
constexpr int kSteps = 5;

template <class F>
void EachColour(F&& each) {
    for (int r = 0; r <= kSteps; r++)
        for (int g = 0; g <= kSteps; g++)
            for (int b = 0; b <= kSteps; b++)
                each(0xFF000000u | uint32_t(r * 255 / kSteps) << 16 | uint32_t(g * 255 / kSteps) << 8 |
                     uint32_t(b * 255 / kSteps));
}

// Whether two looks of one style and theme have their glass at the same transparency.
bool SameGlass(const Look& a, const Look& b) {
    return a.panel == b.panel && a.region.fill == b.region.fill && a.frost == b.frost && a.haze == b.haze;
}

// What a panel shows behind the things on it, bare and on its region: over a window of every grey, which is where the
// light behind the glass is strongest and weakest, over the fallback of AcrylicBrush, and with glass off.
struct Grounds {
    std::vector<uint32_t> panel, region;
};
Grounds GroundsUnder(const Look& look) {
    Grounds all;
    auto add = [&](uint32_t panel) {
        all.panel.push_back(panel);
        all.region.push_back(Over(look.region.fill.top, panel));
    };
    for (double y : {0.0, 0.5, 1.0}) {
        for (uint32_t grey = 0; grey <= 255; grey += 15) {
            uint32_t window = 0xFF000000u | grey * 0x010101u;
            for (uint32_t glass : {Frosted(look, window), Held(look.glass, window), look.glass.fallback})
                add(Over(At(look.panel, y), Over(Faded(glass, look.haze), window)));
        }
        add(At(look.solid, y));
    }
    return all;
}

// Kept while the same glass is asked for: the checks go through one look after another.
const Grounds& GroundsOf(const Look& look) {
    struct Kept {
        Look look{};
        Grounds grounds;
    };
    static Kept kept[2][2];
    auto& [last, grounds] = kept[int(look.style)][look.dark];
    if (grounds.panel.empty() || !SameGlass(last, look)) {
        last = look;
        grounds = GroundsUnder(look);
    }
    return grounds;
}

// Where in a look something lies that a framed one has on `on`: one that is not framed has everything everywhere.
On Where(const Look& look, On on) {
    return look.framed ? on : On::kEither;
}

// Luminance with the curve of each byte worked out once: the checks below ask for it some hundred million times.
double Light(uint32_t c) {
    struct Curve {
        double at[256];
        Curve() {
            for (uint32_t v = 0; v < 256; v++) at[v] = Luminance(v * 0x010101u);
        }
    };
    static const Curve curve;
    return 0.2126 * curve.at[c >> 16 & 0xFF] + 0.7152 * curve.at[c >> 8 & 0xFF] + 0.0722 * curve.at[c & 0xFF];
}

// The least contrast of `ink` on `plane` over all of them that `on` counts. Contrast falls as the two get nearer in
// luminance, so the lightest and the darkest ground decide it, or 1 where the ink's own lies between them.
double LeastOnGrounds(uint32_t ink, const Look& look, Fill plane, On on) {
    const Grounds& all = GroundsOf(look);
    double low = 1, high = 0, own = Light(ink);
    for (double y : {0.0, 0.5, 1.0}) {
        uint32_t part = At(plane, y);
        uint32_t a = part >> 24, add[3];
        for (int i = 0; i < 3; i++) add[i] = (part >> (8 * i) & 0xFF) * a;
        for (On of : {On::kPanel, On::kRegion}) {
            if (on != On::kEither && on != of) continue;
            for (uint32_t g : of == On::kPanel ? all.panel : all.region) {
                uint32_t shown = 0;
                for (int i = 0; i < 3; i++)
                    shown |= ((g >> (8 * i) & 0xFF) * (255 - a) + add[i] + 127) / 255 << (8 * i);
                double light = Light(shown);
                low = std::min(low, light);
                high = std::max(high, light);
            }
        }
    }
    if (own >= high) return (own + 0.05) / (high + 0.05);
    if (own <= low) return (low + 0.05) / (own + 0.05);
    return 1;
}

// The look's name, and its transparency where that is not its own.
std::string GlassNameOf(const Look& look) {
    std::string name = NameOf(look);
    for (int see = kSeeLeast; see <= kSeeMost; see++)
        if (see != kOwnSee && SameGlass(GlassAt(LookFor(look.style, look.dark), see), look))
            return name + " at " + std::to_string(see);
    return name;
}

void Reads(const Look& look,
           const char* inkName,
           uint32_t ink,
           const char* planeName,
           Fill plane,
           double least,
           On on = On::kRegion) {
    on = Where(look, on);
    double found = LeastOnGrounds(ink, look, plane, on);
    bool reads = found >= least;
    Check(reads, "%s: %s #%06X on %s is %.3f:1, needs %.1f (#%06X would do)", reads ? "" : GlassNameOf(look).c_str(),
          inkName, unsigned(ink & 0xFFFFFF), planeName, found, least,
          reads ? 0 : unsigned(Readable(ink, look, plane, least, on) & 0xFFFFFF));
}

// What words and marks keep at the least: past kFrosted the user asked to see the window behind, whatever it is.
struct Limits {
    double text, words, accent, marks;  // of Look::text, of other words, of those in the accent, of the marks
    // On a framed look's bare panel: of words on a piece of the glass, on the one that is chosen or under the pointer,
    // which is brighter still, and of the marks.
    double piece, picked, bareMarks;
};
Limits LimitsOf(const Look& look) {
    return look.haze < 1 ? Limits{4, 3, 2.75, 1.9, 3, 2.75, 1.9}
                         : Limits{kWordContrast, kWordContrast, kWordContrast, kMarkContrast, 4, 3.5, 2.8};
}

// ---- the tables ----

struct Named {
    const char* name;
    Fill fill;
};

struct NamedHue {
    const char* name;
    Hue Look::* hue;
};
constexpr NamedHue kHues[] = {{"ok", &Look::ok},         {"warn", &Look::warn}, {"danger", &Look::danger},
                              {"claude", &Look::claude}, {"gpt", &Look::gpt},   {"gemini", &Look::gemini}};

void CheckWords(const Look& look) {
    struct Plane {
        const char* name;
        Fill fill;
        bool faint, words, marks;  // whether the faint ink, and the words and the marks of the hues go on it
    };
    const Plane planes[] = {{look.framed ? "the region" : "the panel", {}, true, true, true},
                            {"card", look.card.fill, true, true, true},
                            {"lifted", look.lifted, true, true, true},
                            {"plane1", Flat(look.plane1), false, false, false},
                            {"field", look.field.fill, true, false, false},
                            {"chosen", look.chosen.fill, false, false, false},
                            {"plane2", Flat(look.plane2), false, false, true},
                            {"selected", Flat(look.selected), false, false, false},
                            {"tile", Flat(look.tile), false, false, false},
                            {"segOn", Flat(Joined(look.segOn, look.segWell)), false, false, false},
                            {"segWell", Flat(look.segWell), false, false, false},
                            {"raised", Flat(look.raised), true, false, false},
                            {"lead", Flat(look.lead), true, false, false},
                            {"leadPane", Flat(look.leadPane), true, false, false},
                            {"menu", Flat(look.menu), true, false, false},
                            {"tip", Flat(look.tip), true, false, false},
                            {"control", look.control.fill, false, false, false},
                            {"controlOver", look.controlOver, false, false, false}};
    const Limits least = LimitsOf(look);
    for (auto& [name, fill, faint, words, marks] : planes) {
        Reads(look, "text", look.text, name, fill, least.text);
        if (std::strcmp(name, "controlOver") != 0) Reads(look, "dim", look.dim, name, fill, least.words);
        if (faint) Reads(look, "faint", look.faint, name, fill, least.words);
        for (auto& [hueName, hue] : kHues) {
            if (words) Reads(look, (std::string(hueName) + ".word").c_str(), (look.*hue).word, name, fill, least.words);
            if (marks) Reads(look, (std::string(hueName) + ".mark").c_str(), (look.*hue).mark, name, fill, least.marks);
        }
    }
    for (auto& [hueName, hue] : kHues) {
        Level level = LevelFor(look, (look.*hue).mark);
        Reads(look, "text", level.ink, (std::string(hueName) + "'s level").c_str(), level.fill, least.words);
    }
    Reads(look, "dim", look.dim, "cap", Flat(look.cap), least.words);
    for (auto& [name, plane] : {std::pair{"tileOn", look.tileOn}, std::pair{"tileOnHover", look.tileOnHover}})
        Reads(look, "text", look.text, name, Flat(plane), least.text);
    for (auto& [name, plane] : {std::pair{"control", look.control.fill}, std::pair{"controlOver", look.controlOver}})
        Reads(look, "the red words", DangerWords(look), name, plane, least.words);
    Check(Contrast(look.dangerInk, look.dangerFill) >= kWordContrast, "%s: the mark on dangerFill",
          NameOf(look).c_str());
    // steps that lie on each other have to be told apart
    auto on = [&](uint32_t ink) { return LeastContrast(ink, look, {}, Where(look, On::kRegion)); };
    Check(on(look.text) > on(look.dim) && on(look.dim) > on(look.faint), "%s: text, dim and faint are out of order",
          NameOf(look).c_str());
}

// What lies on the bare panel of a framed look: titles, captions and pieces of the glass, and the states' marks.
void CheckFrame(const Look& look) {
    if (!look.framed) return;
    const Limits least = LimitsOf(look);
    auto reads = [&](const char* inkName, uint32_t ink, const char* planeName, Fill plane, double limit) {
        Reads(look, inkName, ink, planeName, plane, limit, On::kPanel);
    };
    reads("text", look.text, "the bare panel", {}, least.text);
    reads("dim", look.dim, "the bare panel", {}, least.words);
    reads("quiet", look.quiet, "the bare panel", {}, least.words);
    for (auto& [name, fill] : {std::pair{"piece", look.piece.fill}, std::pair{"plane1", Flat(look.plane1)},
                               std::pair{"plane2", Flat(look.plane2)}})
        reads("text", look.text, name, fill, least.piece);
    for (auto& [name, fill] : {std::pair{"pieceOver", look.pieceOver}, std::pair{"picked", look.picked.fill}})
        reads("text", look.text, name, fill, least.picked);
    for (auto& [name, mark] : {std::pair{"ok.mark", look.ok.mark}, std::pair{"warn.mark", look.warn.mark},
                               std::pair{"danger.mark", look.danger.mark}})
        reads(name, mark, "the bare panel", {}, least.bareMarks);
}

void CheckGlass(const Look& look) {
    std::string name = NameOf(look);
    Check((look.solid.top >> 24) == 0xFF && (look.solid.bottom >> 24) == 0xFF && (look.glass.fallback >> 24) == 0xFF,
          "%s: the panel with glass off is see-through", name.c_str());
    Check((look.lifted.top >> 24) == 0xFF && (look.lifted.bottom >> 24) == 0xFF,
          "%s: what opens over the cards is see-through", name.c_str());
    // AcrylicBrush's glass and the frost are the same over the hardest window
    uint32_t hardest = look.dark ? 0xFFFFFFFF : 0xFF000000;
    double apart = std::abs(Luminance(Held(look.glass, hardest)) - Luminance(Frosted(look, hardest)));
    Check(apart < 0.01, "%s: the two kinds of glass are %.3f apart", name.c_str(), apart);

    auto reads = [&](const Look& other, const char* what, double at) {
        auto one = [&](uint32_t ink, Fill plane, On on) {
            double found = LeastContrast(ink, other, plane, Where(look, on));
            Check(found >= kWordContrast - 0.01, "%s: #%06X at a %s of %g is %.2f:1", name.c_str(),
                  unsigned(ink & 0xFFFFFF), what, at, found);
        };
        for (uint32_t ink : {look.text, look.dim, look.faint, look.warn.word})
            for (Fill plane : {Fill{}, look.card.fill}) one(ink, plane, On::kRegion);
        for (uint32_t ink : {look.text, look.dim, look.quiet}) one(ink, {}, On::kPanel);
    };
    Check(GlassAt(look, kOwnSee).panel == look.panel, "%s: its own transparency changes it", name.c_str());
    Look before = GlassAt(look, kSeeLeast);
    for (int see = kSeeLeast + 1; see <= kSeeMost; see++) {
        Look at = GlassAt(look, see);
        bool clearer = see > kFrosted ? at.haze < before.haze : at.haze == 1 && at.panel.top <= before.panel.top;
        Check(clearer, "%s: at %d it lets no more through than at %d", name.c_str(), see, see - 1);
        before = at;
    }
    Check(TintAt(look, 0.5).panel == look.panel, "%s: its own tint changes it", name.c_str());
    Check(TintAt(look, 1).panel.top >> 24 == 0xFF, "%s: the strongest tint is see-through", name.c_str());
    for (double strength : {0.0, 0.25, 0.75, 1.0}) reads(TintAt(look, strength), "tint", strength);
}

void CheckShapes(const Look& look) {
    const Corners& r = look.corner;
    const Sizes& s = look.size;
    std::string name = NameOf(look);
    auto fits = [&](bool ok, const char* what) { Check(ok, "%s: %s", name.c_str(), what); };
    fits(r.sheet >= r.panel && r.card >= r.note && r.card <= r.panel && r.key <= r.note, "the corners");
    fits(look.region.fill != Fill{} && s.regionGap > 0 && r.outer >= r.region && r.outer <= r.panel,
         "the region's corners");
    fits(s.switchKnob + 2 * s.switchGap == s.switchHeight && r.track <= s.switchHeight / 2 &&
             r.knob <= s.switchKnob / 2 && r.track - r.knob == s.switchGap && s.switchKnobWide >= s.switchKnob &&
             s.switchKnobWide + 2 * s.switchGap < s.switchWidth,
         "the switch");
    fits(s.segment == s.cell + 2 * s.segWell && s.seat == s.head, "a choice and the head");
    fits(look.handle.corner <= std::min(look.handle.across, look.handle.along) / 2 &&
             look.handle.line < std::min(look.handle.across, look.handle.along),
         "a slider's handle");
    for (float height : {20.0f, s.button, s.main, 120.0f})
        fits(Corner(look, height) > 0 && Corner(look, height) <= height / 2, "Corner");
    for (float height : {20.0f, 44.0f, 300.0f}) {
        auto stops = RimStops(look, height, r.panel);
        fits(stops.front().at == 0 && stops.back().at == 1, "a gradient's ends");
        for (size_t i = 1; i < stops.size(); i++) fits(stops[i].at > stops[i - 1].at, "a gradient's stops");
    }
}

// ---- what follows the accent ----

// What a level in the accent keeps on a region, where the accent is moved only as far as it takes not to be lost; and
// over a window that is seen sharp behind it.
constexpr double kLevelContrast = 2.6, kLevelSeen = 1.7;

void CheckTones(const Look& look, uint32_t accent, const std::string& accentName) {
    Tones t = TonesFor(look, accent);
    std::string name = GlassNameOf(look) + ", accent " + accentName;
    const Limits limits = LimitsOf(look);
    auto reads = [&](const char* what, uint32_t ink, Fill fill, double least = kWordContrast) {
        double found = LeastOnGrounds(ink, look, fill, Where(look, On::kRegion));
        Check(found >= least, "%s: %s is %.2f:1, needs %.1f", name.c_str(), what, found, least);
    };
    reads("mainInk on main", t.mainInk, t.main.fill);
    reads("mainInk on mainOver", t.mainInk, t.mainOver);
    reads("mainInk on mainDown", t.mainInk, t.mainDown);
    reads("accentText where the faint ink goes", t.accentText, {}, limits.accent);
    reads("accentText on card", t.accentText, look.card.fill, limits.accent);
    reads("accentText on plane1", t.accentText, Flat(look.plane1), limits.accent);
    reads("onAccent on accent", t.onAccent, Flat(t.accent), kMarkContrast);
    reads("onInk on on", t.onInk, Flat(t.on), kMarkContrast);
    // a slider's handle and its line, a ruler's strokes
    reads("the accent on the region", t.accent, {}, look.haze < 1 ? kLevelSeen : kLevelContrast);
    for (uint32_t c : {t.main.fill.top, t.mainOver.top, t.mainDown.top})
        Check(c == look_impl::Tamed(c), "%s: #%06X is a pure white or black", name.c_str(), unsigned(c & 0xFFFFFF));

    uint32_t shade = SelectionShade(accent, look.dark);
    Check(Contrast(shade, kOffWhite) >= kWordContrast, "%s: words on SelectionShade", name.c_str());
}

struct NamedAccent {
    std::string name;
    AccentPair pair;
};

std::vector<NamedAccent> NamedAccents() {
    std::vector<NamedAccent> all;
    for (auto& preset : kAccentPresets) {
        std::wstring key = preset.key;
        all.push_back({std::string(key.begin(), key.end()), preset.pair});
    }
    all.push_back({"mid gray", CustomAccent(0x8C8C8C)});
    all.push_back({"black", CustomAccent(0x000000)});
    all.push_back({"white", CustomAccent(0xFFFFFF)});
    all.push_back({"yellow", CustomAccent(0xFFE600)});
    all.push_back({"blue", CustomAccent(0x0000FF)});
    return all;
}

void CheckAccents() {
    for (const Look* look : Looks()) {
        for (auto& [name, pair] : NamedAccents())
            for (int see : {kOwnSee, kFrosted, 85, kSeeMost})
                CheckTones(GlassAt(*look, see), look->dark ? pair.dark : pair.light, name);
        // Bloom's own accents are the user's choice as they are: nothing moves them
        for (auto& preset : kAccentPresets)
            Check(TonesFor(*look, preset.pair).accent == (look->dark ? preset.pair.dark : preset.pair.light),
                  "%s: the accent %ls was moved", NameOf(*look).c_str(), preset.key);
        EachColour([&](uint32_t c) {
            char name[16];
            std::snprintf(name, sizeof name, "#%06X", unsigned(c & 0xFFFFFF));
            AccentPair pair = CustomAccent(c);
            CheckTones(*look, look->dark ? pair.dark : pair.light, name);
        });
    }
}

// What Bloom itself makes of a few colours, so that a change to the maths here cannot part an add-on from it unseen.
void CheckAgainstBloom() {
    Check(SelectionShade(ResolveAccent(L"rose", L"")->light, true) == 0xFFCB3967, "SelectionShade of rose, dark");
    Check(SelectionShade(ResolveAccent(L"rose", L"")->light, false) == 0xFFCB3967, "SelectionShade of rose, light");
    Check(SelectionShade(0xFF2E2E2E, true) == 0xFF727272, "SelectionShade of gray, dark");
    Check(SelectionShade(0xFF2E2E2E, false) == 0xFF2E2E2E, "SelectionShade of gray, light");
    Check(SelectionShade(0xFFFFFFFF, false) == 0xFF717171, "SelectionShade of white, light");
}

void CheckKeys() {
    struct Told {
        const wchar_t* key;
        Style shown;
    };
    constexpr Told kTold[] = {{L"default", Style::kDefault},
                              {L"dew", Style::kGlass},
                              {L"liquid", Style::kGlass},
                              {L"pebble", Style::kGlass},
                              {L"", Style::kDefault},
                              // one of a Bloom newer than this
                              {L"marble", Style::kDefault}};
    for (auto& [key, shown] : kTold) Check(StyleOf(key) == shown, "the key \"%ls\" shows another look", key);
    for (const Look* look : Looks())
        Check(&LookFor(look->style, look->dark) == look, "%s: LookFor gives another look", NameOf(*look).c_str());
}

// ---- a ruler, and what Bloom's settings say ----

void CheckRuler() {
    Check(RulerStrokes(296) == 49 && RulerStrokes(100) == 17 && RulerStrokes(0) == 5, "how many strokes a ruler has");
    for (auto& [share, lit] :
         {std::pair{-0.1, -1}, {0.0, -1}, {0.001, 0}, {0.25, 12}, {0.5, 24}, {0.999, 47}, {1.0, 48}, {1.4, 48}})
        Check(LitStrokes(share, 48) == lit, "%g of a ruler lights up to stroke %d", share, LitStrokes(share, 48));
}

void CheckSettings() {
    const Prefs none = PrefsIn("{}");
    Check(none == Prefs{} && none == PrefsIn("") && none == PrefsIn("{\"accent\":"), "settings that say nothing");
    Prefs own;
    own.accent = CustomAccent(0x3366CC);
    own.see = 60;
    own.cards = 35;
    own.glass = false;
    own.language = LanguageOf(L"en");
    own.animation = Animation::kReduced;
    own.gauge = UsageShape::kRuler;
    own.usageShape = UsageShape::kEdge;
    own.usageLeft = true;
    // the same keys further in, and a quote and a brace within a string, are none of these
    const Prefs read = PrefsIn(R"({
  "home": { "accent": "red", "animation": "off", "list": [ { "usageLeft": false } ] },
  "note": "a \"quoted\" } , \"see\": 3 \\",
  "accent": "custom",
  "accentCustom" : "#3366CC",
  "glassTransparency": 60,
  "cardTransparency": 35,
  "transparency":"off",
  "language": "en",
  "animation": "reduced",
  "gaugeShape": "ruler",
  "usageShape": "edge",
  "usageLeft": true
})");
    Check(read.accent == own.accent, "the accent of the settings");
    Check(read.see == own.see && read.cards == own.cards && read.glass == own.glass, "the glass of the settings");
    Check(read == own, "what the settings say");
    Check(PrefsIn(R"({"cardTransparency":null})").cards == kOwnCards, "cards the user chose nothing for");
    Check(PrefsIn(R"({"glassTransparency":100,"usageShape":"new","animation":"new"})").usageShape == UsageShape::kLine,
          "a word of a Bloom newer than this");
    // the usage as a gauge has the gauges' shape, whichever of the two the file names first
    for (auto [json, gauge, usage] : {
             std::tuple{R"({"gaugeShape":"ruler","usageShape":"gauge"})", UsageShape::kRuler, UsageShape::kRuler},
             {R"({"usageShape":"gauge","gaugeShape":"line"})", UsageShape::kLine, UsageShape::kLine},
             {R"({"usageShape":"ruler","gaugeShape":"line"})", UsageShape::kLine, UsageShape::kLine},
             {R"({"usageShape":"number","gaugeShape":"ruler"})", UsageShape::kRuler, UsageShape::kNumber},
             {R"({"usageShape":"ruler"})", UsageShape::kRuler, UsageShape::kRuler},  // a Bloom without "gaugeShape"
             {R"({"usageShape":"line"})", UsageShape::kLine, UsageShape::kLine},
         }) {
        const Prefs prefs = PrefsIn(json);
        Check(prefs.gauge == gauge && prefs.usageShape == usage, "the gauges of %s", json);
    }
}

// ---- --dump ----

void Print(const char* name, uint32_t c) {
    std::printf("\"%s\":\"%08X\",", name, unsigned(c));
}
void Print(const char* name, Fill f) {
    std::printf("\"%s\":[\"%08X\",\"%08X\"],", name, unsigned(f.top), unsigned(f.bottom));
}
void Print(const char* name, const Hue& h) {
    std::printf("\"%s\":{\"mark\":\"%08X\",\"word\":\"%08X\"},", name, unsigned(h.mark), unsigned(h.word));
}
void Print(const char* name, const Cast& c) {
    std::printf("\"%s\":[%g,%g,%g,\"%08X\"],", name, c.down, c.blur, c.spread, unsigned(c.colour));
}
void Print(const char* name, const Surface& s) {
    std::printf("\"%s\":{", name);
    Print("fill", s.fill);
    Print("out0", s.outside[0]);
    std::printf("\"rim\":[\"%08X\",\"%08X\",\"%08X\",\"%08X\"]},", unsigned(s.rim[0]), unsigned(s.rim[1]),
                unsigned(s.rim[2]), unsigned(s.rim[3]));
}

void DumpTones(const Look& look, const NamedAccent& accent) {
    Tones t = TonesFor(look, accent.pair);
    std::printf("{\"name\":\"%s\",", accent.name.c_str());
    Print("accent", t.accent);
    Print("onAccent", t.onAccent);
    Print("accentText", t.accentText);
    Print("main", t.main);
    Print("mainOver", t.mainOver);
    Print("mainDown", t.mainDown);
    Print("on", t.on);
    Print("onInk", t.onInk);
    Print("mainInk", t.mainInk);
    std::printf("\"selection\":\"%08X\"}", unsigned(SelectionShade(accent.pair.light, look.dark)));
}

void Dump() {
    std::printf("[");
    const char* comma = "";
    for (const Look* look : Looks()) {
        std::printf("%s{\"name\":\"%s\",\"dark\":%s,", comma, NameOf(*look).c_str(), look->dark ? "true" : "false");
        comma = ",\n";
        Print("panel", look->panel);
        Print("solid", look->solid);
        std::printf("\"hold\":%g,", look->glass.hold);
        Print("wide", look->wide);
        Print("foot", look->foot);
        Print("text", look->text);
        Print("dim", look->dim);
        Print("faint", look->faint);
        Print("quiet", look->quiet);
        for (auto& [name, hue] : kHues) Print(name, look->*hue);
        Print("line", look->line);
        Print("track", look->track);
        Print("plane1", look->plane1);
        Print("plane2", look->plane2);
        Print("raised", look->raised);
        Print("lead", look->lead);
        Print("leadPane", look->leadPane);
        Print("selected", look->selected);
        Print("tile", look->tile);
        Print("tileOn", look->tileOn);
        Print("tileOnHover", look->tileOnHover);
        Print("segWell", look->segWell);
        Print("segOn", look->segOn);
        Print("well", look->well);
        Print("menu", look->menu);
        Print("menuLine", look->menuLine);
        Print("tip", look->tip);
        Print("tipLine", look->tipLine);
        Print("cap", look->cap);
        Print("region", look->region);
        Print("card", look->card);
        Print("control", look->control);
        Print("controlOver", look->controlOver);
        Print("chosen", look->chosen);
        Print("piece", look->piece);
        Print("pieceOver", look->pieceOver);
        Print("picked", look->picked);
        Print("field", look->field);
        Print("switchOff", look->switchOff);
        Print("knobOff", look->knobOff);
        std::printf("\"tones\":[");
        const char* between = "";
        for (auto& accent : NamedAccents()) {
            std::printf("%s", between);
            between = ",";
            DumpTones(*look, accent);
        }
        std::printf("]}");
    }
    std::printf("]\n");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--dump") == 0) {
        Dump();
        return 0;
    }
    CheckKeys();
    CheckRuler();
    CheckSettings();
    for (const Look* look : Looks()) {
        for (int see = kSeeLeast; see <= kSeeMost; see++) {
            CheckWords(GlassAt(*look, see));
            CheckFrame(GlassAt(*look, see));
        }
        // the cards as clear as the user may ask for them, and as solid
        for (int see : {kSeeLeast, kOwnSee, kFrosted, kSeeMost})
            for (int cards : {0, 20, 40, 60, 80, 100}) CheckWords(GlassAt(*look, see, cards));
        CheckGlass(*look);
        CheckShapes(*look);
    }
    CheckAgainstBloom();
    CheckAccents();
    std::printf("look-check: %d checks, %d failed\n", g_checks, g_failed);
    // an exit code holds a byte on some systems: 256 failures must not read as none
    return std::min(g_failed, 255);
}
