#pragma once

// One list of things a controller button (and later a keyboard shortcut) can do: Wincast's features, Windows
// gestures, keys, the mouse, media. The catalog is pure data (unit-tested: unique ids, nothing destructive by
// default); Perform sends the input with Wincast's own tag so the keyboard hook leaves it alone.

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::Actions {

enum class Kind {
    Instant,   // happens once on the press
    Repeat,    // happens on the press, then repeats while the button stays down (arrows, volume, Backspace)
    Held,      // down on press, up on release (mouse buttons: hold to drag)
};

struct Action {
    const wchar_t* id;
    const wchar_t* title;      // "Copy"
    const wchar_t* group;      // "Wincast", "Windows", "Keys", "Mouse", "Media", "Edit"
    Kind kind;
    const wchar_t* keys;       // a key chord for key actions ("ctrl+c"), "" for the rest
    const wchar_t* description = L"";   // one line for the action picker: what happens
    bool padOnly = false;               // only makes sense on a controller (held mouse buttons, the pad keyboard)
};

const std::vector<Action>& All();
const Action* Find(const std::wstring& id);
// "Copy", or "Keys: ctrl+shift+t" for a custom chord ("keys:ctrl+shift+t"), "Nothing" for ""
std::wstring Title(const std::wstring& id);
// One line saying what the action does ("Presses Ctrl+Shift+T" for a custom chord, the macro's steps count...)
std::wstring Description(const std::wstring& id);
// The group shown as a heading in the picker: the catalog's group, "Macros" for macros, "" for nothing / keys
std::wstring Group(const std::wstring& id);
// True when the action can't run from the keyboard & mouse wheel (see Action::padOnly)
bool IsPadOnly(const std::wstring& id);
// The ids people can pick in Settings, in a sensible order (the catalog plus "" = nothing)
std::vector<std::wstring> PickList();
// The picker's rows for a filter typed by the user: ids whose title, description, group or keys contain every
// word of `filter` (case-insensitive), in PickList order. `forPad` false leaves out pad-only actions.
std::vector<std::wstring> Filter(const std::wstring& filter, bool forPad);
// The user's macros (id, name): their `macro:<id>` actions get a title and join the pick list. Any thread.
void SetMacroNames(const std::vector<std::pair<std::wstring, std::wstring>>& macros);
// Never bound by default and refused in a custom chord: Delete, Alt+F4, Ctrl+W, shut down...
bool IsDestructive(const std::wstring& id);

// Parses "ctrl+shift+t", "win+h", "alt+left", "f5" into virtual keys (modifiers first). Empty when unknown.
std::vector<WORD> ParseChord(const std::wstring& chord);

// Wincast's own features are run by the main window: these ids are posted to it instead of being performed here
bool IsWincastAction(const std::wstring& id);

// ---- Sending input (all tagged kOwnInputTag) ----
void KeyChord(const std::vector<WORD>& vks);            // press all, release in reverse
void KeyDown(WORD vk);
void KeyUp(WORD vk);
void MouseMove(int dx, int dy);
void MouseButton(int button, bool down);                // 0 left, 1 right, 2 middle
void Wheel(int amount, bool horizontal);                // 120 = one notch; positive = up / right

// Performs a non-Wincast action once (Held actions: `down` says which half). False when the id is unknown or the
// action is something only the main window can do.
bool Perform(const std::wstring& id, bool down = true);

// Alt+Tab that stays open while a button is held: the first step presses Alt, later steps move, End lets go
class AltTabSession {
public:
    void Step(bool forward);
    void End();
    bool Active() const { return m_active; }
private:
    bool m_active = false;
};

// Lets go of every key and mouse button Wincast may have pressed (after a disconnect, a game taking over, a lock)
void ReleaseAll();

// `Wincast.exe --brightness <delta>` helper mode: changes the laptop screen brightness through WMI and exits
int BrightnessHelperMain(int delta);

} // namespace Wincast::Engine::Actions
