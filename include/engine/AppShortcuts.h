#pragma once
// The keyboard shortcuts an app offers: for a controller button (Settings > Controller > Apps), the controller's
// layout AI and the main AI. Apps don't let other programs add buttons, so Wincast presses the app's own keys. Where
// the shortcuts come from, best first:
//   1. the app's own settings, where it keeps them in a file Wincast can read: DaVinci Resolve's keyboard preset (the
//      whole keymap), VS Code / Cursor / Windsurf / Antigravity / VSCodium keybindings.json and Telegram's
//      shortcuts-custom.json (your changes on top of the defaults)
//   2. a built-in list of the default shortcuts of popular apps, checked against the vendors' documentation
//   3. the menus of the app while it runs, and a filtered UI Automation read (engine/AppKnowledge.h puts it together)
// Parsing is pure and tested; only ForApp reads files.

#include <cstdint>
#include <string>
#include <vector>

namespace Wincast::Engine::AppShortcuts {

struct Shortcut {
    std::wstring group;     // "Edit", "Playback"
    std::wstring name;      // "Blade edit mode"
    std::wstring keys;      // in Actions syntax, written by CanonicalChord: "ctrl+b", "shift+f12", "num4"
    std::wstring context;   // where it applies when not everywhere in the app: "Edit mode", "Inspector", "Fusion page"
    std::wstring command;   // the app's own id for the command when known ("editor.action.commentLine", "search")
    std::vector<std::wstring> moreKeys;   // other keys the same command has
};

// One binding from an app's own settings file, on top of its defaults
struct UserBinding {
    std::wstring keys;      // canonical chord; "" = the line only removes
    std::wstring command;   // the app's command id; "" with keys = whatever was on these keys is removed
    bool remove = false;    // VS Code's "-command": the default keys of this command are removed
    std::wstring context;   // where it applies ("Terminal", "Editor"), from the app's own condition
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
// Built-in entries whose keys CanonicalChord can't read ("Blender: Search = ctrl+f99"): they are left out of BuiltIn,
// so tests and the probe check this is empty
std::vector<std::wstring> UnreadableBuiltIns();

// One way to write a chord, so the same key from two sources is the same text: modifiers in the order ctrl, alt,
// shift, win; key names as Wincast writes them ("=", "pagedown", "num4", "f5"). Accepts the spellings apps use in
// their settings files ("Ctrl+PgDown", "shift+alt+f", "ctrl+numpad_add", "meta+k"). "" when it isn't one chord
// Wincast can press (two-step chords such as "ctrl+k ctrl+s", unknown keys).
std::wstring CanonicalChord(const std::wstring& text);

// VS Code's keybindings.json (the forks use the same file): comments and trailing commas allowed
std::vector<UserBinding> ParseVsCodeKeybindings(const std::string& json);
// Telegram Desktop's shortcuts-custom.json: [{"command": "search", "keys": "ctrl+f"}, {"command": null, "keys": "ctrl+w"}]
std::vector<UserBinding> ParseTelegramShortcuts(const std::string& json);
// Puts the user's bindings over the defaults, the way the app itself does: a user key for a command comes first and
// the default stays unless removed; a key the user gave to another command no longer runs the default's; commands only
// the user bound are added (named from their id).
void ApplyUserBindings(std::vector<Shortcut>& list, const std::vector<UserBinding>& user);
// "workbench.action.terminal.toggleTerminal" -> "Toggle terminal"; "show_archive" -> "Show archive"
std::wstring NameFromCommand(const std::wstring& command);

// A Qt key code (as Qt apps save them: modifiers in the top bits) -> "ctrl+shift+z"; "" when it can't be pressed
std::wstring QtKeyToChord(uint32_t key);
// DaVinci Resolve's keyboard.preset.xml -> the shortcuts that have keys, named from Resolve's command ids
std::vector<Shortcut> ParseResolvePreset(const std::string& xml);
// "editBladeRazor" -> "Blade razor"; "FusionWidget..fuHotkey_FlowView_Flow_Zoom_In" -> "Flow zoom in"; and the group
void NameResolveCommand(const std::wstring& id, std::wstring& group, std::wstring& name);

// Everything known for a program without running it: Resolve's whole keymap from its settings, or the built-in list
// with the user's own keybindings file on top (VS Code family, Telegram). `source` says where they came from;
// `fromSettings` is true when the user's settings file was read (it then beats what the menus say).
std::vector<Shortcut> ForApp(const std::wstring& exe, std::wstring* source = nullptr, bool* fromSettings = nullptr);

// Adds `more` (e.g. read from the app's menus) to `list`, skipping a command `list` already has (same name, or
// same command id) and keys already used by `list` in the same context: the better source wins
void Merge(std::vector<Shortcut>& list, const std::vector<Shortcut>& more);

} // namespace Wincast::Engine::AppShortcuts
