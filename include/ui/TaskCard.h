#pragma once

// The task card (background mode, stages 3-4, unification plan 4.3-4.4): a small card in the corner of the screen while
// the AI works with Wincast hidden. Working: the app, a picture of its window once a second, what it's doing and the
// last steps, with Take over and Stop. Waiting: a step needs the screen and the user is busy, with Go now and Stop.
// A topmost window that never takes the focus, drawn with per-pixel transparency. Created when shown and destroyed
// when hidden, so nothing is kept between tasks. UI thread only.

#include "ui/Theme.h"
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::UI::TaskCard {

enum class Button { TakeOver, Stop, GoNow };

void SetTheme(const ThemeColors& theme);
// Called on the UI thread when a button is clicked (the card may be hidden from inside it)
void SetOnButton(std::function<void(Button)> onButton);

// `work`: the window to picture (null = none yet); `app`: its name; `status`: what it's doing; `steps`: the last lines
void ShowWorking(HWND work, const std::wstring& app, const std::wstring& status, const std::vector<std::wstring>& steps);
// A step needs the screen: the wait line fills while the user stays still (ScreenBorrow::IdleMs)
void ShowWaiting(const std::wstring& app);
void Hide();
bool Showing();

} // namespace Wincast::UI::TaskCard
