#include "ui/Themes.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace Wincast::UI::Themes {

namespace {

using C = D2D1_COLOR_F;

C Rgb(int r, int g, int b, float a = 1.0f) { return ThemeColors::Rgb(r, g, b, a); }
C Alpha(C c, float a) { c.a = a; return c; }
C Mix(C a, C b, float t) {   // a towards b by t (opaque result)
    auto ch = [t](float x, float y) { return std::clamp(x + (y - x) * t, 0.0f, 1.0f); };
    return D2D1::ColorF(ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), 1.0f);
}

// What a built-in theme is made from; every other colour is derived, so all themes keep the same contrast rules.
struct Seed {
    const wchar_t* id;
    const wchar_t* name;
    const wchar_t* description;
    bool dark;
    C bg, text, dim, accent;
    C success, warning, danger;
    bool accentSelection;   // the selected row is tinted with the accent (themes with a character) or neutral (Graphite)
    float tint;             // how opaque the window is over the frosted backdrop
    C surface;              // light themes: the colour of cards and fields
};

const std::vector<Seed>& Seeds() {
    static const std::vector<Seed> seeds = {
        { L"midnight", L"Midnight", L"True black for OLED screens", true,
          Rgb(0, 0, 0), Rgb(237, 237, 237), Rgb(142, 142, 147), Rgb(122, 162, 255),
          Rgb(127, 209, 160), Rgb(240, 192, 96), Rgb(255, 138, 128), false, 0.86f, Rgb(0, 0, 0) },
        { L"aurora", L"Aurora", L"Indigo and violet, from the logo", true,
          Rgb(23, 21, 43), Rgb(236, 235, 255), Rgb(167, 163, 217), Rgb(139, 124, 255),
          Rgb(126, 214, 170), Rgb(241, 196, 106), Rgb(255, 140, 150), true, 0.70f, Rgb(0, 0, 0) },
        { L"fjord", L"Fjord", L"Cool slate and ice blue", true,
          Rgb(30, 37, 48), Rgb(229, 233, 240), Rgb(154, 165, 184), Rgb(127, 184, 216),
          Rgb(150, 205, 150), Rgb(235, 203, 139), Rgb(226, 132, 140), true, 0.70f, Rgb(0, 0, 0) },
        { L"espresso", L"Espresso", L"Warm dark, caramel accent", true,
          Rgb(34, 28, 25), Rgb(242, 233, 225), Rgb(181, 167, 155), Rgb(224, 164, 110),
          Rgb(160, 205, 140), Rgb(236, 190, 100), Rgb(240, 130, 115), true, 0.70f, Rgb(0, 0, 0) },
        { L"paper", L"Paper", L"Warm light, easy on the eyes", false,
          Rgb(246, 241, 231), Rgb(43, 38, 32), Rgb(110, 100, 87), Rgb(180, 99, 42),
          Rgb(46, 118, 64), Rgb(150, 98, 0), Rgb(185, 52, 40), true, 0.72f, Rgb(255, 251, 243) },
        { L"sage", L"Sage", L"Soft green light", false,
          Rgb(238, 243, 238), Rgb(31, 42, 34), Rgb(93, 107, 96), Rgb(46, 125, 82),
          Rgb(36, 120, 70), Rgb(150, 100, 0), Rgb(190, 55, 45), true, 0.72f, Rgb(248, 251, 248) },
        // Christmas (0.9.4); the exact colours of the approved designs are set in Christmas() below
        { kEvergreen, L"Evergreen", L"Christmas: pine green and cranberry, with snow", true,
          Rgb(15, 36, 28), Rgb(241, 245, 240), Rgb(162, 184, 171), Rgb(240, 96, 106),
          Rgb(127, 209, 160), Rgb(232, 194, 122), Rgb(255, 138, 128), false, 0.84f, Rgb(0, 0, 0) },
        { kSnowfall, L"Snowfall", L"Christmas: winter white and deep red, with snow", false,
          Rgb(247, 249, 252), Rgb(24, 32, 46), Rgb(85, 97, 115), Rgb(179, 38, 46),
          Rgb(31, 107, 74), Rgb(154, 103, 0), Rgb(179, 38, 46), false, 0.80f, Rgb(255, 255, 255) },
    };
    return seeds;
}

ThemeColors FromSeed(const Seed& s);

// The tokens the derivation can't hit exactly: the designs were drawn and checked colour by colour
ThemeColors Christmas(const Seed& s) {
    ThemeColors t = FromSeed(s);
    t.festive = true;
    if (s.dark) {
        t.border = Rgb(31, 59, 48);
        t.hairline = Rgb(255, 255, 255, 0.07f);
        t.textFaint = Rgb(141, 166, 152);
        t.placeholder = Rgb(141, 166, 152);
        t.icon = Rgb(201, 216, 207);
        t.hintText = Rgb(203, 215, 207);
        t.keycapText = Rgb(220, 230, 223);
        t.keycapBg = Rgb(255, 255, 255, 0.09f);
        t.rowSelected = Rgb(255, 255, 255, 0.075f);
        t.rowHover = Rgb(255, 255, 255, 0.035f);
        t.onAccent = Rgb(15, 36, 28);
    } else {
        t.border = Rgb(211, 220, 231);
        t.hairline = Rgb(15, 30, 60, 0.09f);
        t.textFaint = Rgb(93, 105, 123);
        t.placeholder = Rgb(93, 105, 123);
        t.icon = Rgb(58, 69, 86);
        t.hintText = Rgb(58, 69, 86);
        t.keycapText = Rgb(58, 69, 86);
        t.keycapBg = Rgb(15, 30, 60, 0.07f);
        t.rowSelected = Rgb(20, 40, 80, 0.06f);
        t.rowHover = Rgb(20, 40, 80, 0.03f);
        t.panelBorder = Rgb(15, 30, 60, 0.12f);
        t.shadow = Rgb(30, 50, 80, 0.045f);
    }
    return t;
}

ThemeColors FromSeed(const Seed& s) {
    ThemeColors t;
    t.dark = s.dark;
    const C ink = s.dark ? s.text : Rgb(0, 0, 0);   // the colour soft overlays are made of
    t.windowBg = s.bg;
    t.windowTint = Alpha(s.bg, s.tint);
    t.border = Mix(s.bg, s.text, s.dark ? 0.20f : 0.16f);
    t.hairline = Alpha(ink, s.dark ? 0.07f : 0.08f);
    t.text = s.text;
    t.textDim = s.dim;
    t.textFaint = Mix(s.dim, s.bg, s.dark ? 0.10f : -0.10f);
    t.placeholder = Mix(s.dim, s.bg, 0.12f);
    t.accent = s.accent;
    t.onAccent = s.dark ? Mix(s.bg, Rgb(0, 0, 0), 0.2f) : Rgb(255, 255, 255);
    t.selectionBg = Alpha(s.accent, s.dark ? 0.35f : 0.25f);
    t.rowHover = Alpha(ink, s.dark ? 0.035f : 0.028f);
    t.rowSelected = s.accentSelection ? Alpha(s.accent, s.dark ? 0.18f : 0.13f) : Alpha(ink, s.dark ? 0.09f : 0.06f);
    t.icon = Mix(s.text, s.bg, 0.18f);
    t.keycapBg = Alpha(ink, s.dark ? 0.09f : 0.06f);
    t.keycapText = Mix(s.text, s.bg, 0.12f);
    t.hintText = Mix(s.text, s.bg, 0.18f);
    t.panelBg = s.dark ? Mix(s.bg, s.text, 0.07f) : s.surface;
    t.panelBorder = Alpha(ink, 0.10f);
    t.shadow = Rgb(0, 0, 0, s.dark ? 0.10f : 0.035f);
    t.bubbleBg = Alpha(ink, s.dark ? 0.085f : 0.055f);
    t.codeBg = s.dark ? Rgb(0, 0, 0, 0.30f) : Rgb(0, 0, 0, 0.04f);
    t.codeBorder = Alpha(ink, s.dark ? 0.06f : 0.07f);
    t.cardBg = s.dark ? Alpha(ink, 0.04f) : Alpha(s.surface, 0.70f);
    t.cardBorder = Alpha(ink, s.dark ? 0.06f : 0.07f);
    t.controlBg = s.dark ? Alpha(ink, 0.06f) : Alpha(s.surface, 0.85f);
    t.controlBorder = Alpha(ink, s.dark ? 0.09f : 0.11f);
    t.segmentTrack = s.dark ? Rgb(0, 0, 0, 0.25f) : Rgb(0, 0, 0, 0.05f);
    t.segmentOn = s.dark ? Alpha(ink, 0.13f) : s.surface;
    t.switchOffRing = Alpha(ink, 0.55f);
    t.switchOffKnob = Mix(s.text, s.bg, s.dark ? 0.15f : 0.35f);
    t.sidebarBg = Alpha(ink, 0.02f);
    t.success = s.success;
    t.warning = s.warning;
    t.danger = s.danger;
    return t;
}

ThemeColors HighContrast() {
    ThemeColors t = ThemeColors::Dark();
    const C black = Rgb(0, 0, 0), white = Rgb(255, 255, 255), yellow = Rgb(255, 212, 0);
    t.dark = true;
    t.solid = true;
    t.windowBg = t.windowTint = t.panelBg = black;
    t.border = t.panelBorder = t.cardBorder = t.controlBorder = t.codeBorder = white;
    t.hairline = Rgb(255, 255, 255, 0.6f);
    t.text = t.textDim = t.textFaint = t.placeholder = t.icon = t.keycapText = t.hintText = white;
    t.accent = yellow;
    t.onAccent = black;
    t.selectionBg = Rgb(255, 212, 0, 0.45f);
    t.rowHover = Rgb(255, 255, 255, 0.12f);
    t.rowSelected = Rgb(255, 212, 0, 0.32f);
    t.keycapBg = t.cardBg = t.controlBg = t.codeBg = t.bubbleBg = t.sidebarBg = black;
    t.segmentTrack = black;
    t.segmentOn = Rgb(255, 212, 0, 0.32f);
    t.switchOffRing = white;
    t.switchOffKnob = white;
    t.success = Rgb(63, 255, 63);
    t.warning = yellow;
    t.danger = Rgb(255, 120, 120);
    return t;
}

// ThemeColors fields by the names a theme file uses
struct Token { const wchar_t* name; C ThemeColors::* field; };
const std::vector<Token>& Tokens() {
    static const std::vector<Token> tokens = {
        { L"windowBg", &ThemeColors::windowBg }, { L"windowTint", &ThemeColors::windowTint }, { L"border", &ThemeColors::border },
        { L"hairline", &ThemeColors::hairline }, { L"text", &ThemeColors::text }, { L"textDim", &ThemeColors::textDim },
        { L"textFaint", &ThemeColors::textFaint }, { L"placeholder", &ThemeColors::placeholder }, { L"accent", &ThemeColors::accent },
        { L"onAccent", &ThemeColors::onAccent }, { L"selectionBg", &ThemeColors::selectionBg }, { L"rowHover", &ThemeColors::rowHover },
        { L"rowSelected", &ThemeColors::rowSelected }, { L"icon", &ThemeColors::icon }, { L"keycapBg", &ThemeColors::keycapBg },
        { L"keycapText", &ThemeColors::keycapText }, { L"hintText", &ThemeColors::hintText }, { L"panelBg", &ThemeColors::panelBg },
        { L"panelBorder", &ThemeColors::panelBorder }, { L"shadow", &ThemeColors::shadow }, { L"bubbleBg", &ThemeColors::bubbleBg },
        { L"codeBg", &ThemeColors::codeBg }, { L"codeBorder", &ThemeColors::codeBorder }, { L"cardBg", &ThemeColors::cardBg },
        { L"cardBorder", &ThemeColors::cardBorder }, { L"controlBg", &ThemeColors::controlBg }, { L"controlBorder", &ThemeColors::controlBorder },
        { L"segmentTrack", &ThemeColors::segmentTrack }, { L"segmentOn", &ThemeColors::segmentOn }, { L"switchOffRing", &ThemeColors::switchOffRing },
        { L"switchOffKnob", &ThemeColors::switchOffKnob }, { L"sidebarBg", &ThemeColors::sidebarBg }, { L"success", &ThemeColors::success },
        { L"warning", &ThemeColors::warning }, { L"danger", &ThemeColors::danger },
    };
    return tokens;
}

struct Swatch { const wchar_t* id; const wchar_t* name; C darkColor; C lightColor; };
const std::vector<Swatch>& Swatches() {
    static const std::vector<Swatch> s = {
        { L"blue", L"Blue", Rgb(138, 180, 255), Rgb(36, 89, 209) },
        { L"violet", L"Violet", Rgb(167, 150, 255), Rgb(104, 72, 214) },
        { L"teal", L"Teal", Rgb(94, 214, 196), Rgb(0, 122, 112) },
        { L"green", L"Green", Rgb(127, 209, 140), Rgb(30, 128, 62) },
        { L"amber", L"Amber", Rgb(240, 192, 96), Rgb(160, 100, 0) },
        { L"coral", L"Coral", Rgb(255, 150, 120), Rgb(196, 70, 40) },
        { L"pink", L"Pink", Rgb(245, 140, 190), Rgb(186, 50, 116) },
    };
    return s;
}

struct UserTheme { Info info; std::wstring path; };
std::vector<UserTheme> UserThemes() {
    std::vector<UserTheme> out;
    std::error_code ec;
    const std::filesystem::path dir(Folder());
    if (!std::filesystem::is_directory(dir, ec)) return out;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (out.size() >= 50) break;
        if (!entry.is_regular_file(ec) || Util::ToLowerW(entry.path().extension().wstring()) != L".json") continue;
        if (entry.file_size(ec) > 64 * 1024) continue;
        std::ifstream f(entry.path(), std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        ThemeColors scratch = ThemeColors::Dark();
        std::wstring name, baseId;
        bool dark = true;
        if (!ApplyThemeJson(text, scratch, name, dark, baseId)) continue;
        UserTheme u;
        u.info.id = L"custom:" + entry.path().stem().wstring();
        u.info.name = name.empty() ? entry.path().stem().wstring() : name;
        u.info.description = L"Your theme (" + entry.path().filename().wstring() + L")";
        u.info.dark = dark;
        u.info.custom = true;
        u.path = entry.path().wstring();
        out.push_back(std::move(u));
    }
    std::sort(out.begin(), out.end(), [](const UserTheme& a, const UserTheme& b) { return a.info.name < b.info.name; });
    return out;
}

ThemeColors BuiltIn(const std::wstring& id, bool darkFallback) {
    if (id == L"graphite-dark") return ThemeColors::Dark();
    if (id == L"graphite-light") return ThemeColors::Light();
    if (id == L"high-contrast") return HighContrast();
    for (const auto& s : Seeds()) {
        if (id != s.id) continue;
        return id == kEvergreen || id == kSnowfall ? Christmas(s) : FromSeed(s);
    }
    return darkFallback ? ThemeColors::Dark() : ThemeColors::Light();
}

bool IsGraphite(const std::wstring& id) { return id == L"graphite-dark" || id == L"graphite-light" || id.empty(); }

} // namespace

std::vector<Info> All() {
    std::vector<Info> out = {
        { L"graphite-dark", L"Graphite dark", L"Neutral glass, the Windows accent", true, false },
    };
    for (const auto& s : Seeds()) if (s.dark) out.push_back({ s.id, s.name, s.description, true, false });
    out.push_back({ L"high-contrast", L"High contrast", L"Black, white and yellow, no glass", true, false });
    out.push_back({ L"graphite-light", L"Graphite light", L"Clean and bright, the Windows accent", false, false });
    for (const auto& s : Seeds()) if (!s.dark) out.push_back({ s.id, s.name, s.description, false, false });
    for (auto& u : UserThemes()) out.push_back(u.info);
    return out;
}

bool SystemLight() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value != 0;
    }
    return false;
}

bool LightNow(const std::wstring& mode) {
    if (mode == L"light") return true;
    if (mode == L"dark") return false;
    return SystemLight();
}

std::vector<Info> ForMode(bool dark) {
    std::vector<Info> out;
    for (auto& i : All()) if (i.dark == dark || i.id == L"high-contrast") out.push_back(i);
    return out;
}

const Info* Find(const std::wstring& id) {
    static std::vector<Info> cache;
    cache = All();
    for (const auto& i : cache) if (i.id == id) return &i;
    return nullptr;
}

const std::vector<Accent>& Accents() {
    static const std::vector<Accent> a = [] {
        std::vector<Accent> v = { { L"auto", L"Automatic" }, { L"windows", L"Windows accent" }, { L"theme", L"The theme's own" } };
        for (const auto& s : Swatches()) v.push_back({ s.id, s.name });
        return v;
    }();
    return a;
}

ThemeColors Build(const std::wstring& id, const std::wstring& accent, const D2D1_COLOR_F* windowsAccent, bool darkFallback) {
    ThemeColors t;
    bool custom = id.rfind(L"custom:", 0) == 0;
    bool graphite = IsGraphite(id);
    if (custom) {
        t = darkFallback ? ThemeColors::Dark() : ThemeColors::Light();
        bool found = false;
        for (const auto& u : UserThemes()) {
            if (u.info.id != id) continue;
            std::ifstream f(std::filesystem::path(u.path), std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            std::wstring name, baseId;
            bool dark = true;
            // first the base the file builds on, then its own colours
            ThemeColors probe = t;
            ApplyThemeJson(text, probe, name, dark, baseId);
            t = BuiltIn(baseId.empty() ? (dark ? L"graphite-dark" : L"graphite-light") : baseId, dark);
            ApplyThemeJson(text, t, name, dark, baseId);
            t.dark = dark;
            graphite = IsGraphite(baseId);
            found = true;
            break;
        }
        if (!found) graphite = true;
    } else {
        t = BuiltIn(id, darkFallback);
    }
    if (id == L"high-contrast") return t;   // its yellow is the point

    D2D1_COLOR_F chosen = t.accent;
    bool change = false;
    const bool useWindows = accent == L"windows" || ((accent == L"auto" || accent.empty()) && graphite);
    if (useWindows) {
        if (windowsAccent) { chosen = *windowsAccent; change = true; }
    } else if (accent != L"theme" && accent != L"auto" && !accent.empty()) {
        for (const auto& s : Swatches()) {
            if (accent == s.id) { chosen = t.dark ? s.darkColor : s.lightColor; change = true; }
        }
        D2D1_COLOR_F hex;
        if (!change && ParseHex(accent, hex)) { chosen = hex; change = true; }
    }
    if (change) {
        const bool tintedSelection = std::fabs(t.rowSelected.r - t.accent.r) < 0.01f && std::fabs(t.rowSelected.g - t.accent.g) < 0.01f &&
                                     std::fabs(t.rowSelected.b - t.accent.b) < 0.01f;
        t.accent = chosen;
        t.selectionBg = Alpha(chosen, t.dark ? 0.35f : 0.25f);
        if (tintedSelection) t.rowSelected = Alpha(chosen, t.rowSelected.a);
    }
    return t;
}

std::wstring Folder() { return Util::GetDataDir() + L"\\themes"; }

std::wstring ActiveId(const AppConfig& c, bool light) {
    if (c.christmasTheme) return light ? kSnowfall : kEvergreen;
    return light ? c.lightTheme : c.darkTheme;
}

bool InChristmasSeason(int year, int month, int day) {
    (void)year;
    return month == 12 || (month == 1 && day <= 6);
}

bool ApplyChristmasSeason(AppConfig& c, int year, int month, int day, std::wstring* note) {
    if (InChristmasSeason(year, month, day)) {
        const int season = month == 12 ? year : year - 1;   // a season is named by its December
        if (c.christmasOffered == season) return false;
        c.christmasOffered = season;
        // Everyone, new or updating, gets it once a season (the user's call, 11 Dec 2026). Their own theme picks stay
        // in the config and come back when it's off: turned off in Settings, or on 7 January.
        if (!c.christmasTheme) {
            c.christmasTheme = true;
            const bool ownPick = !IsGraphite(c.darkTheme) || !IsGraphite(c.lightTheme);
            if (note)
                *note = ownPick ? L"Merry Christmas! Your theme is back on 7 January · Settings › Appearance"
                                : L"Merry Christmas! Change it in Settings › Appearance";
        }
        return true;
    }
    // After the season (even a year or more later, if Wincast wasn't run): switch back once, as "After Christmas" says
    if (c.christmasOffered > 0 && c.christmasEnded < c.christmasOffered) {
        c.christmasEnded = c.christmasOffered;
        if (c.christmasTheme && c.afterChristmas != L"keep") {
            c.christmasTheme = false;
            if (note) *note = L"Christmas is over, so your usual theme is back";
        }
        return true;
    }
    return false;
}

void EnsureSample() {
    std::error_code ec;
    std::filesystem::create_directories(Folder(), ec);
    const std::filesystem::path readme = std::filesystem::path(Folder()) / L"README.txt";
    if (std::filesystem::exists(readme, ec)) return;
    std::ofstream r(readme, std::ios::binary);
    r << "Your own Wincast themes\r\n"
         "=======================\r\n\r\n"
         "Put a .json file in this folder, then pick it in Settings > Appearance (it appears under Dark theme or\r\n"
         "Light theme). Start from a built-in theme with \"base\" and change only the colours you want.\r\n"
         "Colours are #RRGGBB or #RRGGBBAA (the last pair is opacity).\r\n\r\n"
         "Example (save as sunset.json):\r\n\r\n"
         "{\r\n"
         "  \"name\": \"Sunset\",\r\n"
         "  \"dark\": true,\r\n"
         "  \"base\": \"espresso\",\r\n"
         "  \"colors\": {\r\n"
         "    \"accent\": \"#FF7A59\",\r\n"
         "    \"windowBg\": \"#1E1614\",\r\n"
         "    \"rowSelected\": \"#FF7A592E\"\r\n"
         "  }\r\n"
         "}\r\n\r\n"
         "Bases: graphite-dark, midnight, aurora, fjord, espresso, evergreen, high-contrast, graphite-light, paper, sage, snowfall.\r\n\r\n"
         "Colours you can set:\r\n";
    for (const auto& name : TokenNames()) r << "  " << Util::ToUtf8(name) << "\r\n";
}

bool ParseHex(const std::wstring& text, D2D1_COLOR_F& out) {
    std::wstring s = Util::TrimW(text);
    if (!s.empty() && s[0] == L'#') s.erase(0, 1);
    if (s.size() != 6 && s.size() != 8) return false;
    unsigned v[4] = { 0, 0, 0, 255 };
    for (size_t i = 0; i < s.size(); i += 2) {
        unsigned byte = 0;
        for (size_t k = i; k < i + 2; ++k) {
            wchar_t c = s[k];
            unsigned d;
            if (c >= L'0' && c <= L'9') d = c - L'0';
            else if (c >= L'a' && c <= L'f') d = 10 + c - L'a';
            else if (c >= L'A' && c <= L'F') d = 10 + c - L'A';
            else return false;
            byte = byte * 16 + d;
        }
        v[i / 2] = byte;
    }
    out = D2D1::ColorF(v[0] / 255.0f, v[1] / 255.0f, v[2] / 255.0f, v[3] / 255.0f);
    return true;
}

bool ApplyThemeJson(const std::string& json, ThemeColors& base, std::wstring& name, bool& dark, std::wstring& baseId) {
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed || !parsed->is_object()) return false;
    const auto& root = *parsed;
    if (!root.contains("colors") || !root["colors"].is_object()) return false;
    if (root["name"].is_string()) name = Util::ToWide(root["name"].as_string()).substr(0, 40);
    dark = root["dark"].is_bool() ? root["dark"].as_bool() : base.dark;
    if (root["base"].is_string()) baseId = Util::ToWide(root["base"].as_string());
    const auto& colors = root["colors"];
    for (const auto& token : Tokens()) {
        const std::string key = Util::ToUtf8(token.name);
        if (!colors.contains(key) || !colors[key].is_string()) continue;
        D2D1_COLOR_F c;
        if (ParseHex(Util::ToWide(colors[key].as_string()), c)) base.*(token.field) = c;
    }
    if (root["solid"].is_bool()) base.solid = root["solid"].as_bool();
    return true;
}

std::vector<std::wstring> TokenNames() {
    std::vector<std::wstring> out;
    for (const auto& t : Tokens()) out.push_back(t.name);
    return out;
}

double Contrast(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) {
    auto lum = [](const D2D1_COLOR_F& c) {
        auto ch = [](float v) { return v <= 0.03928f ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * ch(c.r) + 0.7152 * ch(c.g) + 0.0722 * ch(c.b);
    };
    double la = lum(a), lb = lum(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

} // namespace Wincast::UI::Themes
