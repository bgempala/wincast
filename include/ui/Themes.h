#pragma once

#include "Types.h"
#include "ui/Theme.h"
#include <string>
#include <vector>

namespace Wincast::UI::Themes {

// Every look Wincast can wear. A theme is only a set of colours (ThemeColors): every screen reads its colours from
// there, so a new theme, a user's own theme file or a different accent never needs a change to drawing code.

struct Info {
    std::wstring id;           // "graphite-dark", "custom:my-theme"
    std::wstring name;         // "Graphite dark"
    std::wstring description;  // "Today's default. Neutral glass"
    bool dark = true;
    bool custom = false;       // a file in the themes folder
};

// Built-in themes followed by the user's own (%APPDATA%\Wincast\themes\*.json), dark ones first.
std::vector<Info> All();
std::vector<Info> ForMode(bool dark);   // the themes offered for the dark (or light) slot
bool SystemLight();                     // Windows' apps are set to light
bool LightNow(const std::wstring& mode);   // is Wincast light right now: mode "light", or "system" while Windows is light
const Info* Find(const std::wstring& id);   // nullptr when there's no such theme

// Accent choices: "auto" (Graphite follows the Windows accent, other themes keep their own), "windows", "theme",
// or a named swatch ("blue", "violet", "teal", "green", "amber", "coral", "pink").
struct Accent { std::wstring id, name; };
const std::vector<Accent>& Accents();

// The colours for a theme id (unknown ids fall back to Graphite of the asked brightness). `windowsAccent` is the
// Windows accent for that brightness, or nullptr when Windows has none.
ThemeColors Build(const std::wstring& id, const std::wstring& accent, const D2D1_COLOR_F* windowsAccent, bool darkFallback = true);

// The folder for user themes, and a sample file written there on first use so people can copy it.
std::wstring Folder();
void EnsureSample();

// ---- Christmas (0.9.4) ----
// Settings > Appearance > Christmas theme puts Evergreen in the dark slot and Snowfall in the light slot without
// touching the user's own picks, so turning it off brings those back.
inline constexpr const wchar_t* kEvergreen = L"evergreen";
inline constexpr const wchar_t* kSnowfall = L"snowfall";
// The theme id showing in a slot: the Christmas pair while that's on, else the user's pick
std::wstring ActiveId(const AppConfig& c, bool light);

// The season runs from 1 December to 6 January. Once a season, anyone still on the default Graphite themes gets the
// Christmas theme; people who picked a theme keep theirs. On 7 January it turns off again unless "After Christmas"
// says to keep it. Returns true when it changed the config (save it); `note` gets a line to show the user.
bool InChristmasSeason(int year, int month, int day);
bool ApplyChristmasSeason(AppConfig& c, int year, int month, int day, std::wstring* note = nullptr);

// Pure helpers (unit tested)
bool ParseHex(const std::wstring& text, D2D1_COLOR_F& out);   // "#8AB4FF", "#8AB4FFCC", "8ab4ff"
// Apply a user theme file's JSON text on top of `base`: {"name","dark","base","colors":{"accent":"#..",...}}.
// Returns false when the text isn't a theme. `name`/`dark`/`baseId` are filled from the file.
bool ApplyThemeJson(const std::string& json, ThemeColors& base, std::wstring& name, bool& dark, std::wstring& baseId);
// The token names a theme file may set ("windowBg", "accent", ...), in ThemeColors order
std::vector<std::wstring> TokenNames();
// Contrast ratio of two opaque colours (WCAG): 1..21
double Contrast(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b);

} // namespace Wincast::UI::Themes
