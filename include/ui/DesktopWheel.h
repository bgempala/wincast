#pragma once

// The keyboard & mouse wheel: opened by holding its shortcut (the keyboard hook posts WM_WINCAST_WHEEL), drawn by
// PadOverlay at the pointer. Moving the mouse away from the centre, the arrows or 1-9 pick a slice; letting go of the
// shortcut (or Enter) runs it once the modifiers are up; Esc, or letting go in the centre, cancels.

#include <windows.h>

namespace Wincast::UI::DesktopWheel {

// `wnd` / `timerId`: the window whose WM_TIMER drives the wheel (call Tick for it)
void Open(HWND wnd, UINT_PTR timerId);
void OnKey(UINT vk);
void Release();
void Cancel();
void Tick();
bool IsOpen();

} // namespace Wincast::UI::DesktopWheel
