#pragma once

#include "engine/Snippets.h"
#include "utils/InputTag.h"
#include <windows.h>
#include <functional>

namespace Wincast::Hotkey {

// Custom window messages
constexpr UINT WM_WINCAST_TOGGLE = WM_USER + 101;
constexpr UINT WM_WINCAST_SNAP   = WM_USER + 102;
// A snippet trigger was typed: wParam = new Engine::Snippets::Snippet (the receiver deletes it), lParam = the window typed into
constexpr UINT WM_WINCAST_EXPAND = WM_USER + 111;

class KeyboardHook {
public:
    static KeyboardHook& Instance();

    bool Install(HWND targetWnd);
    void Uninstall();
    bool IsInstalled() const { return m_hHook != nullptr; }
    // Hooks again (new hook first, then the old one is removed). Returns false if not installed, a Win-key press is
    // in progress, or Windows refused. `reason` goes to the log ("unlock", "resume", "display", "timer").
    bool Reinstall(const char* reason);

    // Re-reads the snippet list (after settings or config.json changed). Call on the thread that installed the hook.
    void ReloadSnippets();

private:
    KeyboardHook();
    ~KeyboardHook();

    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static void TrackTyping(const KBDLLHOOKSTRUCT* kbd);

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
};

} // namespace Wincast::Hotkey
