#pragma once

#include <functional>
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
// `background`: finds or starts it without bringing it forward (a minimised window is shown again behind the others,
// so its picture can be taken); an app that brings itself forward when it starts still does.
bool FocusApp(const std::wstring& name, Target& out, std::wstring& error, bool background = false);

// Shows a minimised window again without bringing it forward (background steps need it drawn). False when it isn't
// a window.
bool ShowBehind(HWND hwnd);

// The visible top-level windows of the window's process, front to back (tooltips left out): a window that appears in
// it during a background step is one the step opened, whatever is in front
std::vector<HWND> ProcessWindows(HWND hwnd);

// Chromium-based windows (Chrome, Edge, Electron and CEF apps): once fully covered they stop drawing and stop updating
// what UI Automation reads, so a background step there could run but not be checked (background probe, 9 Dec 2026).
// WebView2 inside another app's window keeps drawing.
bool StopsDrawingWhenCovered(HWND hwnd);
// Some part of the window is on screen and not covered by another window (points across it checked)
bool PartlyVisible(HWND hwnd);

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
// Keyboard shortcuts the window's command controls show (menu items, buttons, check boxes, tabs, links; not text or
// lists): the AcceleratorKey property, or a tooltip / name that mentions a key ("Bold (Ctrl+B)"). Raw: AppKnowledge
// decides what counts. Menus are never opened. COM thread; UI Automation gives up after 2 s.
struct HarvestedKey {
    std::wstring name;          // the control's name ("Bold")
    std::wstring text;          // where the key is written: the accelerator ("Ctrl+B") or the label ("Bold (Ctrl+B)")
    bool fromAccelerator = false;
};
std::vector<HarvestedKey> HarvestShortcuts(HWND hwnd, int maxScan);
// The full path of the program that owns a window ("" when it can't be read)
std::wstring ExePathOfWindow(HWND hwnd);
// The shortcuts in a window's classic menu bar, every submenu included without opening anything ("Save<Tab>Ctrl+S"
// -> { "File", "Save", "Ctrl+S" }). Empty for apps that draw their own menus. Fast; any thread.
struct MenuShortcut { std::wstring group, name, accel; };
std::vector<MenuShortcut> MenuShortcuts(HWND hwnd, size_t max = 400);

// Clicks / activates / focuses a control: by its number from the list above ("3", "#3", "[3]"), or the
// control whose name best matches `name`. `expected` is the line the model was shown for that number ("Button: Send"):
// when the app changed since and the number now means another control, the control with that line is used, or the
// click is refused ("look again") when it is gone.
bool ClickControl(HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected = {});

// The same with the AI's options. A name never picks one of several controls that fit it equally well: the click fails
// and the message lists them ("Button: Search", "Text box: Search chats"), so the next try can name the one it means.
struct ClickOptions {
    // The app looks the same as when its controls were last listed (the caller compared pictures): the control is
    // taken from that list and found again with one small query, instead of reading every control of the app again
    bool reuseList = false;
    int waitMs = 0;   // a name that isn't there yet: wait up to this long for it to appear (the chat that opens a moment later)
    bool boxesOnly = false;   // only text boxes, text areas and dropdowns (type_text's `into`): a name never means a button
    // Called with the control's line ("Button: Send") once it is known and before anything is clicked; false = not
    // clicked (the result is NotAllowed, `message` the line)
    std::function<bool(const std::wstring& line)> allow;
    // The window may be covered (background mode, unification plan 4.1): UI Automation actions only, no focus and no
    // mouse. A text box is chosen, not focused (the typing step fills it by its value); a control only a real mouse
    // click would reach gives NeedsScreen, with nothing done.
    bool background = false;
    std::wstring* chosen = nullptr;   // filled with the control's line ("Text box: Search") once it is found
    int* chosenNumber = nullptr;      // and its number in the list (0 when unknown): an unnamed box is found again by it
};
enum class ClickResult { Done, Failed, NotAllowed, NeedsScreen };
ClickResult ClickControlWith(HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected, const ClickOptions& options);

struct FocusState;   // (below)
// Background typing: finds the text box as type_text's `into` names it (number, name or whole line; boxes only) and sets
// its value to what it holds plus `text` (UI Automation's Value pattern: no keys, no focus, no mouse), then reads it
// back. `before` / `after`: the box as the step checks compare it. NeedsScreen (nothing done) when the box takes no
// value that way (no Value pattern, read-only, a password box).
ClickResult SetBoxText(HWND hwnd, const std::wstring& box, const std::wstring& text, const std::wstring& expected, const ClickOptions& options,
                       std::wstring& message, FocusState& before, FocusState& after);

// Background scrolling: the scrollable part under `at` (screen pixels; the largest one when null) scrolls by about
// `notches` wheel steps through UI Automation. `beforePct` / `afterPct`: its scroll position (0-100) before and after.
// NeedsScreen (nothing done) when no part of the window scrolls that way.
ClickResult ScrollInBackground(HWND hwnd, const POINT* at, bool horizontal, int notches, double& beforePct, double& afterPct, std::wstring& message);

// Which listed control a name means. `lines` are the list's lines ("Button: Send", "Text box: (unnamed)"); `wanted` is a
// name as shown ("Search or start a new chat") or a whole line ("Button: Send"). Ranked as MatchNames (below) ranks it,
// each line's texts being the parts between " · " ("List item: Mom · See you at 6"). Several different lines at the
// best level: none is picked and `candidates` lists them; identical lines count once (the first, as the numbering does).
// Pure, unit tested.
struct NameMatch {
    int index = -1;               // into `lines`; -1 = none or several
    std::vector<int> candidates;  // several fit: which
    int rank = 0;                 // how well the best ones fit (NameRank); 0 = nothing fits
};
NameMatch MatchControlName(const std::vector<std::wstring>& lines, const std::wstring& wanted);

// ---- The pure parts of finding a control and clicking it (unit tested) ----

// A name as matching compares it: lower case, runs of spaces as one, without the quotes, ":", "*" or cut-off "…" a
// label carries ("Email:", "Phone *", “Send”)
std::wstring NormalName(const std::wstring& s);

// One listed control as name matching sees it. texts[0] is its name: its own, or for a row without one the first text
// inside it ("Mom"); the rest are its other texts ("See you at 6", "10:42"). `key` is what a row is known by while its
// other texts change: "Mom" of "Mom · See you at 6", "Dana" of an app's own "Dana, typing…, 10:28".
struct NameEntry {
    std::wstring kind;                 // "List item"
    std::wstring label;                // what its line shows after the kind ("Mom · See you at 6 · 10:42")
    std::vector<std::wstring> texts;
    std::wstring key;
};
// The entry for a list line ("List item: Mom · See you at 6"): the parts between " · " are its texts
NameEntry EntryFromLine(const std::wstring& line);
// The key of a control with this name of its own and these texts inside it (see NameEntry)
std::wstring KeyOf(const std::wstring& ownName, const std::vector<std::wstring>& inner);
// How well an entry fits a name (already NormalName'd): 9 its whole name, key or line; 8 its name starts with it; 7 one
// of its other texts exactly; 6 a word of its name starts with it; 5 another text starts with it; 4 inside its name;
// 3 inside another text; 1 its name (4+ letters) is among the words given, as whole words; 0 not at all
int NameRank(const NameEntry& entry, const std::wstring& wanted);
// Which entry a name (or a whole line, "List item: Mom · See you at 6") means: the best rank wins; several different
// entries at the best rank = none, with the candidates (a click is never a guess). Entries with the same kind and label
// count once (the first). Empty entries (blanked: not of the kind wanted) are skipped.
NameMatch MatchNames(const std::vector<NameEntry>& entries, const std::wstring& wanted);

// Finding the control the model saw again after the app changed (a new message moved the chat, a row was added above).
// `seen` is the list the model was shown and seen[seenIndex] the control it named; `live` the controls there now. The
// same line = that one. Otherwise the same kind and key: when several fit, those that are exactly another seen line are
// dropped (they are those others); still several = the one sharing the most other texts with what was seen, or the only
// one with the same AutomationId; still several or none = no match (index -1), with the candidates. Never a guess.
struct SeenControl {
    NameEntry entry;
    std::wstring line;           // "List item: Mom · See you at 6"
    std::wstring automationId;   // the app's own id for it ("" when it has none)
};
struct IdentityMatch {
    int index = -1;               // into `live`
    std::vector<int> candidates;  // several could be it
    std::wstring how;             // what told it: "the same line", "its name", "its name and texts", "its id"
};
IdentityMatch MatchIdentity(const std::vector<SeenControl>& seen, size_t seenIndex, const std::vector<SeenControl>& live);

// Where a real mouse click on a control lands. Its box on screen cut by `clips` (the window, the list or page that
// scrolls it, the screen): the part that shows. Empty rectangles in `clips` are ignored.
RECT VisiblePart(const RECT& element, const std::vector<RECT>& clips);
// Points to click in a visible part, best first: its middle, then the middles of its left and right thirds and of its
// upper and lower halves, each at least `inset` pixels (at 96 DPI) inside its edges. None when it is smaller than
// `minSide` pixels (at 96 DPI) either way at this DPI: too little of it shows to click it safely.
std::vector<POINT> AimPoints(const RECT& visible, unsigned dpi, int minSide = 6, int inset = 2);
// Pixels at 96 DPI as pixels at `dpi`, rounded: 6 px at 144 DPI (150%) = 9 px
int ScaleForDpi(int px96, unsigned dpi);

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
    RECT rect{};                              // its box on screen (physical pixels); empty when it has none
};
FocusState FocusedControl();

// After opening a page or a deep link: waits (up to timeoutMs) for the window in front to change from `before` (another
// window, or the same one with a new title) and not to be Wincast's own. Fills `out` with it; false when nothing changed.
bool WaitForOpenedWindow(HWND before, const std::wstring& beforeTitle, int timeoutMs, Target& out);

// Waits (up to timeoutMs, clamped to 0.3-8 s) until a control with that name, or that number, exists.
// Replaces guessing with fixed pauses after opening something.
bool WaitForControl(HWND hwnd, const std::wstring& name, int timeoutMs, std::wstring& message);

// Types text into whatever has keyboard focus ('\n' presses Enter; with softBreaks, Shift+Enter: a new line in a chat
// app's message box instead of sending it). Before each chunk it checks that the app in front when it began (any
// window of it) is still in front; otherwise it stops there and `error` says how much was typed.
bool TypeText(std::wstring_view text, std::wstring& error, bool softBreaks = false);

// Presses key chords such as "ctrl+t", "ctrl+l enter", "alt+left". Anything dangerous is refused. Like TypeText, it stops
// before a chord when another app has come to the front.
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

// Speed plan, item 11: the app a request clearly names starts while the model's first round is still thinking, so its
// open_app step finds it there. Already running: its controls are read once in the background (a web-based app builds
// its accessibility tree on the first read, the slow part), nothing else. Not running: it is started, and FocusApp waits
// for that start instead of starting it a second time. `appTitle` is an installed app's title (InstalledAppNamed).
// Blocks (the app list, UI Automation): a worker thread only.
void StartAppEarly(const std::wstring& appTitle);
// The installed app called exactly `name` ("whatsapp"; "chrome" for Google Chrome), as its title; "" when none (or Wincast)
std::wstring InstalledAppNamed(const std::wstring& name);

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
