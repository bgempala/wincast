#pragma once

#include "engine/Snippets.h"
#include "utils/InputTag.h"
#include "hotkey/WheelHold.h"
#include <windows.h>
#include <functional>

namespace Wincast::Hotkey {

// Custom window messages
constexpr UINT WM_WINCAST_TOGGLE = WM_USER + 101;
constexpr UINT WM_WINCAST_SNAP   = WM_USER + 102;
// A snippet trigger was typed: wParam = new Engine::Snippets::Snippet (the receiver deletes it), lParam = the window typed into
constexpr UINT WM_WINCAST_EXPAND = WM_USER + 111;
// The keyboard & mouse wheel's hold shortcut: wParam = WheelHold::Msg (Open, Release, Key, Cancel), lParam = the key
constexpr UINT WM_WINCAST_WHEEL = WM_USER + 117;

class KeyboardHook {
public:
    static KeyboardHook& Instance();

    bool Install(HWND targetWnd);
    void Uninstall();
    bool IsInstalled() const { return m_hHook != nullptr; }
    // Hooks again (new hook first, then the old one is removed). Returns false if not installed, a Win-key press is
    // in progress, or Windows refused. `reason` goes to the log ("unlock", "resume", "display", "timer").
    bool Reinstall(const char* reason);

    // Re-reads the snippet list and the wheel's hold shortcut (after settings or config.json changed). Call on the
    // thread that installed the hook.
    void ReloadSnippets();
    // The wheel window gave up on the hold (a missed key-up, a timeout)
    void ResetWheel() { s_wheel.Reset(); }

private:
    KeyboardHook();
    ~KeyboardHook();

    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static void TrackTyping(const KBDLLHOOKSTRUCT* kbd);
    // Hyper key (Caps Lock held = Ctrl+Alt+Shift[+Win]). Returns true when the key event was taken.
    static bool HandleHyper(const KBDLLHOOKSTRUCT* kbd, WPARAM wParam);
    static void ReleaseHyper();                             // lets go of the modifiers it pressed (if any)

    HHOOK m_hHook = nullptr;
    static Engine::Snippets::Matcher s_matcher;            // the last typed characters, in memory only
    static std::vector<Engine::Snippets::Snippet> s_snippets;
    static HWND s_typedWindow;                              // the window those characters were typed into
    static bool s_acceptInjected;
    static WORD s_maskVk;
    static HWND s_targetWnd;
    static bool s_winDown;
    static bool s_otherKeyPressed;
    static ULONGLONG s_winDownTimestamp;
    static WheelHold s_wheel;
    static bool s_hyperDown;                                // Caps Lock is held as the Hyper key
    static bool s_hyperPressed;                             // its modifiers were pressed (another key came)
    static bool s_hyperWin;                                 // ...including Win ("all"), as set when it went down
    static ULONGLONG s_hyperDownAt;
};

} // namespace Wincast::Hotkey
