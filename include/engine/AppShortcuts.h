#pragma once
// The keyboard shortcuts an app offers, so a controller button can press one of them (Settings > Controller > Apps).
// Apps don't let other programs add controller buttons, so Wincast presses the app's own keys. Where the shortcuts
// come from, best first:
//   1. the app's own settings, where it keeps them in a file Wincast can read (DaVinci Resolve's keyboard preset:
//      your real keys, including the ones you changed)
//   2. a built-in list of the default shortcuts of popular apps
//   3. the menus of the app while it runs (classic menus list "Save<Tab>Ctrl+S"; read in the UI layer)
// Parsing is pure and tested; only ForApp reads files.

#include <cstdint>
#include <string>
#include <vector>

namespace Wincast::Engine::AppShortcuts {

struct Shortcut {
    std::wstring group;   // "Edit", "Playback"
    std::wstring name;    // "Blade edit mode"
    std::wstring keys;    // in Actions syntax: "ctrl+b", "shift+f12", "num4"
};

struct App {
    std::wstring title;                // "DaVinci Resolve"
    std::vector<std::wstring> exes;    // lower case, no ".exe": "resolve"
};

// Apps with a built-in list (for "Add an app" even when they aren't open)
std::vector<App> KnownApps();
// The known app for a program ("chrome" -> Google Chrome); nullptr-like empty title when unknown
App KnownApp(const std::wstring& exe);

// The built-in default shortcuts for a program (empty when it has none)
std::vector<Shortcut> BuiltIn(const std::wstring& exe);

// A Qt key code (as Qt apps save them: modifiers in the top bits) -> "ctrl+shift+z"; "" when it can't be pressed
std::wstring QtKeyToChord(uint32_t key);
// DaVinci Resolve's keyboard.preset.xml -> the shortcuts that have keys, named from Resolve's command ids
std::vector<Shortcut> ParseResolvePreset(const std::string& xml);
// "editBladeRazor" -> "Blade razor"; "FusionWidget..fuHotkey_FlowView_Flow_Zoom_In" -> "Flow zoom in"; and the group
void NameResolveCommand(const std::wstring& id, std::wstring& group, std::wstring& name);

// Everything known for a program: its own settings file first, then the built-in list, duplicates removed
// (same keys and name). `source` says where they came from ("your Resolve keyboard settings", "Wincast's list").
std::vector<Shortcut> ForApp(const std::wstring& exe, std::wstring* source = nullptr);

// Adds `more` (e.g. read from the app's menus) to `list`, skipping keys already there
void Merge(std::vector<Shortcut>& list, const std::vector<Shortcut>& more);

} // namespace Wincast::Engine::AppShortcuts
