#pragma once

#include <string>
#include <windows.h>

namespace Wincast::Engine::TextAccess {

struct Selection {
    std::wstring text;              // empty when nothing is selected
    bool viaClipboard = false;      // had to use Ctrl+C (the clipboard is restored afterwards)
    bool terminal = false;          // the app is a console / terminal: never driven with Ctrl+C / Ctrl+V
};

// Reads the text selected in the foreground app: UI Automation first (touches nothing), otherwise a
// Ctrl+C round trip that puts the previous clipboard back. Blocks for up to about a second: call it
// from a worker thread. Never sends keystrokes to a terminal (Ctrl+C there interrupts programs).
Selection Capture(HWND target);

// Puts `text` in place of the selection (or at the caret) in `target` with Ctrl+V, then restores the
// clipboard. Returns false when the window is gone, a terminal, or can't take the focus; the caller
// then offers the text through the clipboard instead. Call from a worker thread.
bool Replace(HWND target, const std::wstring& text);

// Terminals and consoles, where Ctrl+C means "interrupt" and Ctrl+V can run what it pastes.
bool IsTerminalWindow(HWND hwnd);

// The text selected inside `hwnd` even while another window (Wincast) has the focus: looks for text controls in the
// window with UI Automation and reads their selection. No keystrokes, the clipboard is never touched. Empty when
// nothing is selected or the app doesn't expose its text. Call from a worker thread.
std::wstring SelectionInWindow(HWND hwnd);

// Is the text box that has the keyboard focus a password field?
bool IsPasswordFieldFocused();

// Snippets: removes the last `eraseChars` typed characters (the trigger) with Backspace and types `text` in
// their place. One line is typed character by character, several lines are pasted (Enter would send a chat
// message). Does nothing and returns false in a terminal, in a password field, or when `target` no longer has
// the focus. Call from a worker thread.
bool ReplaceTypedText(HWND target, size_t eraseChars, const std::wstring& text);

} // namespace Wincast::Engine::TextAccess
