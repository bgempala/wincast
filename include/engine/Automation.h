#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::Automation {

// The application window the AI is currently working in.
struct Target {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;
};

// Brings an app to the front, launching it first when it isn't running. May block for several
// seconds (waiting for a freshly launched app to show its window): call from a worker thread.
bool FocusApp(const std::wstring& name, Target& out, std::wstring& error);

// The app's window is the one in front (fg = the foreground window when the shortcut was pressed): its top-level
// window is that app's best match, or it belongs to the same program (Store apps, which share one host process,
// only match their own window). Returns that top-level window, or nullptr.
HWND AppWindowInFront(const std::wstring& name, HWND fg);

// Gives the window keyboard focus (works around Windows' foreground-lock rules).
bool BringToForeground(HWND hwnd);

// The foreground window, unless it belongs to Wincast itself.
bool CurrentForeignWindow(Target& out);

// Lists the buttons, tabs, menu items, text boxes... of a window using UI Automation, one per line and
// numbered ("[3] Button: New chat"). Used to let the AI see what it can click.
std::wstring InspectControls(HWND hwnd, int maxItems, int* countOut = nullptr);
// The on-screen rectangles of the controls one can click or focus in `hwnd` (buttons, links, tabs, list and menu
// items, text boxes...), in UI Automation tree order. At most `maxItems`; UI Automation gives up after `timeoutMs`.
// Call from a thread with COM set up.
std::vector<RECT> ClickableRects(HWND hwnd, int maxItems, int timeoutMs);
// Keyboard shortcuts the window shows: (name, accelerator) for elements with an AcceleratorKey, and (name, tooltip /
// help text) where those mention a key combination ("Bold (Ctrl+B)"). Menus are never opened. COM thread.
std::vector<std::pair<std::wstring, std::wstring>> HarvestShortcuts(HWND hwnd, int maxScan);
// The shortcuts in a window's classic menu bar, every submenu included without opening anything ("Save<Tab>Ctrl+S"
// -> { "File", "Save", "Ctrl+S" }). Empty for apps that draw their own menus. Fast; any thread.
struct MenuShortcut { std::wstring group, name, accel; };
std::vector<MenuShortcut> MenuShortcuts(HWND hwnd, size_t max = 400);

// Clicks / activates / focuses a control: by its number from the list above ("3", "#3", "[3]"), or the
// control whose name best matches `name`. `expected` is the line the model was shown for that number ("Button: Send"):
// when the app changed since and the number now means another control, the control with that line is used, or the
// click is refused ("look again") when it is gone.
bool ClickControl(HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected = {});

// The numbered controls of the inspect_app list with where they are on screen, for drawing them on a screenshot.
// `number` is the same number inspect_app and click_control use; `rect` is empty for controls with no on-screen box.
struct Mark {
    int number = 0;
    RECT rect{};
    std::wstring line;       // "Button: Send"
};
std::vector<Mark> CollectMarks(HWND hwnd, int maxItems);

// The control that has the keyboard focus right now: its kind, name and text (when the app shows it). For checking
// what typing and clicks did. COM thread; cheap (one UI Automation query).
struct FocusState {
    bool known = false;
    std::wstring type, name, value;
    bool editable = false, hasValue = false, password = false;
};
FocusState FocusedControl();

// After opening a page or a deep link: waits (up to timeoutMs) for the window in front to change from `before` (another
// window, or the same one with a new title) and not to be Wincast's own. Fills `out` with it; false when nothing changed.
bool WaitForOpenedWindow(HWND before, const std::wstring& beforeTitle, int timeoutMs, Target& out);

// Waits (up to timeoutMs, clamped to 0.3-8 s) until a control with that name, or that number, exists.
// Replaces guessing with fixed pauses after opening something.
bool WaitForControl(HWND hwnd, const std::wstring& name, int timeoutMs, std::wstring& message);

// Types text into whatever has keyboard focus ('\n' presses Enter).
bool TypeText(std::wstring_view text, std::wstring& error);

// Presses key chords such as "ctrl+t", "ctrl+l enter", "alt+left". Anything dangerous is refused.
bool PressKeys(std::wstring_view keys, std::wstring& error);

// ---- Mouse, for apps whose controls UI Automation can't list (editors, games, canvases) ----
// Screen points are physical pixels. button: "left" (default), "right", "middle".
bool ClickAt(POINT pt, const std::wstring& button, bool doubleClick, std::wstring& error);
// notches > 0 scrolls down (or right when horizontal)
bool ScrollAt(POINT pt, int notches, bool horizontal, std::wstring& error);
bool DragBetween(POINT from, POINT to, std::wstring& error);
// What is under a screen point, as UI Automation names it ("Button: Send"); empty when unknown.
std::wstring ElementLabelAt(POINT pt);
// The top-level window under a screen point (popup menus count as their own window).
HWND RootWindowAt(POINT pt);

// Opens an app deep link (whatsapp://, spotify:, mailto:, ms-settings:...). Only known-safe schemes.
bool OpenUri(std::wstring_view uri, std::wstring& error);
bool IsAllowedUriScheme(std::wstring_view uri);

// ---- For the AI's tools ----------------------------------------------------------------------------------

// A visible top-level app window (Wincast's own are left out).
struct WindowEntry {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;
    std::wstring app;        // program name without ".exe" (lower-case), e.g. "chrome", "notepad"
};
std::vector<WindowEntry> ListWindows();

// The window of an app that is already running ("chrome", "notepad", part of a title). Never launches anything.
bool WindowForApp(const std::wstring& name, Target& out);

// Fills `out` from a window handle (title, process). False when the window is gone.
bool TargetFromWindow(HWND hwnd, Target& out);

// Program name of the process that owns `hwnd`, lower-case, without ".exe".
std::wstring AppOfWindow(HWND hwnd);

// The web address shown in a browser window (Chrome, Edge, Firefox, Brave...), read with UI Automation.
// Empty for other windows or when it can't be read.
std::wstring BrowserAddress(HWND hwnd);

// Windows the AI may never type, press keys or click in, whatever the settings say: terminals and consoles,
// the Run dialog, Registry Editor, Task Manager, Disk Management and other admin consoles, Wincast itself.
// `why` gets a short reason for the user.
bool IsProtectedWindow(HWND hwnd, std::wstring* why = nullptr);
// The PC is locked (or a sign-in / UAC screen has the input): no tool may type, press keys, click or look then.
bool IsSessionLocked();

// File Explorer windows and the desktop, where Delete means deleting files.
bool IsFileManagerWindow(HWND hwnd);
// Windows' own overlays (Alt+Tab "Task Switching", Task View, Start, Search, the taskbar, a context menu): never the
// window the user is working in.
bool IsShellOverlay(HWND hwnd);
// `hwnd`, or when it is a shell overlay the first ordinary window below it (not `self`); null when there is none.
HWND SkipShellOverlay(HWND hwnd, HWND self);

} // namespace Wincast::Engine::Automation
