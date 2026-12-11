#pragma once

#include <string>
#include <string_view>
#include <windows.h>

namespace Wincast::Hotkey {

// Modifier bits, same values as the MOD_* flags used by RegisterHotKey (without MOD_NOREPEAT).
constexpr UINT kModAlt = MOD_ALT;
constexpr UINT kModCtrl = MOD_CONTROL;
constexpr UINT kModShift = MOD_SHIFT;
constexpr UINT kModWin = MOD_WIN;

// The one key-name table every part of Wincast reads (keyboard hotkeys, the AI's press_keys, the controller's keys:
// actions, macros, app shortcut lists). Takes one lower-case key name that is not a modifier: "w", "f5", "space",
// "num4", "numplus", "menu", "=", "pgup"... Returns its virtual key, or 0 for an unknown name.
UINT KeyFromName(std::wstring_view lowerName);

// Parses "Ctrl+Shift+W", "alt + f13", "Ctrl+Alt+Comma"... Returns false for unknown key names
// or text without a main key.
bool ParseChord(std::wstring_view text, UINT& mods, UINT& vk);

// "Ctrl+Alt+Shift+Win+Key" with a stable order and capitalisation. While the Hyper key is on, its modifiers are
// written "Hyper+Key".
std::wstring FormatChord(UINT mods, UINT vk);

// What "Hyper" in a shortcut means: Ctrl+Alt+Shift+Win, or Ctrl+Alt+Shift when Settings says so ("meh")
UINT HyperMods();

// Name of a single virtual key as used by FormatChord ("W", "F5", "Space", "Left"...). Empty if unknown.
std::wstring KeyName(UINT vk);

enum class Severity {
    Ok,        // fine to use
    Warning,   // allowed, but it will shadow a shortcut some apps use (explained in `message`)
    Blocked    // never allowed: reserved by Windows or a standard shortcut everyone relies on
};

struct ChordCheck {
    Severity severity = Severity::Ok;
    std::wstring message;
};

// Decides whether a chord is safe to claim as a *global* hotkey. Blocks everything Windows reserves
// (Win+..., Ctrl+Alt+Del, Alt+Tab, Ctrl+Shift+Esc...), every single-modifier shortcut (Ctrl+C, Alt+F4,
// Shift+A...), unmodified keys, and well-known standard combos (Ctrl+Shift+Z, text-selection keys...).
// Warns about combos that popular apps use (Ctrl+Shift+W closes a browser window, Ctrl+Alt+letter is
// AltGr on many keyboards).
ChordCheck CheckChord(UINT mods, UINT vk);

// Alternatives tried in order when a feature's default shortcut already belongs to another program.
// Each must pass CheckChord without a warning (a unit test checks this).
inline constexpr const wchar_t* kWritingFallbacks[] = { L"Ctrl+Shift+Space", L"Alt+Shift+Space", L"Ctrl+Alt+Shift+W" };
inline constexpr const wchar_t* kFolderJumpFallbacks[] = { L"Alt+Shift+J", L"Ctrl+Alt+Shift+J" };
inline constexpr const wchar_t* kOcrFallbacks[] = { L"Alt+Shift+O", L"Alt+Shift+X" };
inline constexpr const wchar_t* kClipboardFallbacks[] = { L"Alt+Shift+V", L"Alt+Shift+H" };

} // namespace Wincast::Hotkey
