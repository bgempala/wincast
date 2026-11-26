#pragma once

#include <functional>
#include <string>
#include <windows.h>

namespace Wincast::UI::Accessibility {

// Screen-reader support for the main window (Narrator, NVDA, JAWS) through UI Automation. Wincast draws everything
// itself, so the window answers WM_GETOBJECT with a provider: an edit box named "Wincast" whose value is what was
// typed. What the keyboard selection lands on (a result, a settings row, a finished AI answer) is spoken through UIA
// notifications. uiautomationcore.dll is only loaded once a screen reader (or other UIA client) asks.

// Call from WM_GETOBJECT; returns true (and the result to return) when it was the UIA root object request.
// `value` gives the current search text; it is called on the window's thread.
bool OnGetObject(HWND hwnd, WPARAM wp, LPARAM lp, LRESULT& result, std::function<std::wstring()> value);

// Says `text` when a UIA client listens and it differs from the last thing said. Cheap when nobody listens.
void Announce(const std::wstring& text);

// The window is going away: disconnect the provider
void Shutdown(HWND hwnd);

} // namespace Wincast::UI::Accessibility
