#pragma once

// Runs one action once, outside the controller engine (the keyboard & mouse wheel). Wincast's own actions are posted
// to the main window like the controller's (WM_WINCAST_PAD); held actions are pressed and let go; macros run on
// their own thread, one at a time.

#include <string>

namespace Wincast::Engine::ActionRunner {

// false when there was nothing to run (an empty slot, an unknown id, a refused chord, a macro already running)
bool RunOnce(const std::wstring& id);

} // namespace Wincast::Engine::ActionRunner
