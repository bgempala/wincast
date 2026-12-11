#pragma once

// The one place an action id runs, whatever started it: a controller button (through the controller engine), the
// keyboard & mouse wheel, a keyboard shortcut, a macro step. Wincast's own actions and the parameterised ones
// (app:, open:, ai:...) are posted to the main window (WM_WINCAST_PAD); held actions are pressed and let go; macros
// run on their own thread, one at a time.

#include <functional>
#include <string>

namespace Wincast::Engine::Pad::Macros { struct Macro; }

namespace Wincast::Engine::ActionRunner {

// false when there was nothing to run (an empty slot, an unknown id, a refused chord, a macro already running)
bool RunOnce(const std::wstring& id);

// For a keyboard shortcut: the keys of the shortcut itself are still down when it fires, and they would join the keys
// or clicks the action sends (Ctrl+Alt+K -> "copy" would press Ctrl+Alt+C). Waits on its own thread until Ctrl, Alt,
// Shift and Win are let go (up to 2 s; still held then = nothing runs), then runs the action.
void RunAfterKeysUp(const std::wstring& id);

// Hands a Wincast / parameterised id to the main window: a press and a release
void PostToMainWindow(const std::wstring& id);

// Runs a macro on its own thread; false when one is already running. `cancelled` is asked before each step.
bool StartMacro(const Pad::Macros::Macro& macro, std::function<bool()> cancelled);
bool MacroRunning();

} // namespace Wincast::Engine::ActionRunner
