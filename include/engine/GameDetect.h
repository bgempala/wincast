#pragma once

// Is a game in front? Games read the controller at the same time as Wincast (Windows can't give one app the
// controller to itself), so Wincast steps aside for them. The decision is pure (unit-tested); Gather reads the
// signals from Windows.

#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::GameDetect {

struct Signals {
    std::wstring exeName;          // lower-case, without ".exe"
    std::wstring exePath;          // lower-case full path
    bool exclusiveFullScreen = false;  // a Direct3D game has the screen to itself
    bool inGamesList = false;      // Windows' own list of games it has seen (Game Bar's GameConfigStore)
};

struct Lists {
    std::vector<std::wstring> never;    // the user's "never in these apps" (exe names): always a game for this purpose
    std::vector<std::wstring> always;   // apps where the controller always works (never step aside)
};

// True when Wincast should step aside for the app in front
bool IsGame(const Signals& s, const Lists& lists);

// Reads the signals for a window (normally the foreground one). The games list is read from the registry at most
// every few minutes.
Signals Gather(HWND hwnd);

// "Forza Horizon 5" style name for the toast: the window title, shortened
std::wstring DisplayName(HWND hwnd, const Signals& s);

} // namespace Wincast::Engine::GameDetect
