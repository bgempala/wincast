#pragma once
// Everything Wincast knows about an app's keyboard shortcuts, put together in one place for the controller's layout
// AI, Settings > Controller > Apps and the main AI. Sources, best first:
//   1. the user's own settings file (Resolve's keymap; VS Code / Cursor / Windsurf / Antigravity keybindings.json;
//      Telegram's shortcuts file), read by AppShortcuts::ForApp: what the keys are now, the user's changes included
//   2. the app's classic menus while it runs (what it really has)
//   3. Wincast's built-in list of default keys (skipped when 1 already gave the defaults)
//   4. what the window's buttons, tabs and menu items show (UI Automation), remembered per program build because the
//      window only shows the page that is open; never opens menus or presses anything
// A source lower down never overrides a command or a key a better one already has (AppShortcuts::Merge).

#include "engine/AppShortcuts.h"
#include "engine/Automation.h"
#include <windows.h>
#include <string>
#include <vector>

namespace Wincast::Engine::AppKnowledge {

using AppShortcuts::Shortcut;

struct Result {
    std::wstring exe;                  // "code"
    std::vector<Shortcut> shortcuts;   // best source first
    std::wstring source;               // "your keybindings.json, its menus and what its window shows"
};

// Without UI Automation: settings / built-in list, the menus of `hwnd` (when given) and what was remembered from
// earlier reads of its window. Fast enough for the UI thread.
Result Quick(const std::wstring& exe, HWND hwnd);
// Quick plus a fresh read of the window (added to what's remembered). Call from a thread with COM set up; up to ~2 s.
Result Full(HWND hwnd);

// The text for an AI prompt: one "- Group › Name: keys (where)" line per shortcut, at most `max`, nothing destructive
std::wstring ForPrompt(const Result& result, size_t max);

// ---- Pure parts, for tests ----
// Menu lines ("Save", "Ctrl+S") -> shortcuts; a menu's accelerator is the whole text, so it must be one chord
std::vector<Shortcut> FromMenus(const std::vector<Automation::MenuShortcut>& menus);
// What UI Automation read -> shortcuts. An accelerator property counts as it is; a key in a label only at its end and
// when the label is short ("Bold (Ctrl+B)", not "Press Ctrl+K to search"); two-step chords and destructive keys are left out
std::vector<Shortcut> FromHarvest(const std::vector<Automation::HarvestedKey>& raw);
// Puts the sources together in their order (see the top of this file) and names them
Result Combine(const std::wstring& exe, std::vector<Shortcut> known, bool knownFromSettings, const std::wstring& knownSource,
               const std::vector<Shortcut>& menus, const std::vector<Shortcut>& window);

// For tests: where the remembered window reads are kept ("" = the real file in Wincast's local data folder)
void SetCacheFileForTests(const std::wstring& path);
// Adds a window read for a program build to what's remembered (the newer read wins), returns all that's remembered
std::vector<Shortcut> Remember(const std::wstring& exe, const std::wstring& exePath, const std::wstring& build,
                               const std::vector<Shortcut>& fresh);
// What's remembered for a program build; `build` "" = the build of the program file seen last time (the app needn't
// be running). Empty when the program changed since.
std::vector<Shortcut> Remembered(const std::wstring& exe, const std::wstring& build);
// A program file's build stamp (size and time written: changes with every update); "" when it can't be read
std::wstring BuildStamp(const std::wstring& exePath);

// ---- What worked in an app (speed plan, item 13) ----
// After an AI task in an app went through, the chain of its steps there by name ("type_text into “Text box: Search” + Enter
// → click_control “Button: Send”"), learned from the user's own runs (Tools::NotesFromSteps), never what was typed. At most
// three per app, newest first; open_app passes them to the model as hints, so it can send the steps without looking first.
std::vector<std::wstring> Notes(const std::wstring& exe);
void LearnNote(const std::wstring& exe, const std::wstring& note);
// Drops the notes that name the control `name` (a step by that name couldn't find it: the note would mislead again)
void DropNotesNaming(const std::wstring& exe, const std::wstring& name);
// Whether any are kept, and forgetting them all (with the saved chats they came from)
bool HasNotes();
void ForgetNotes();
// For tests: where the notes are kept ("" = the real file in Wincast's local data folder)
void SetNotesFileForTests(const std::wstring& path);

} // namespace Wincast::Engine::AppKnowledge
