#include "hotkey/KeyboardHook.h"
#include "hotkey/HotkeyRules.h"
#include "Config.h"
#include "Types.h"
#include "engine/ScreenBorrow.h"
#include "utils/Log.h"
#include <cstring>
#include <string>
#include <shellapi.h>
#include <vector>

namespace Wincast::Hotkey {

namespace {

// Game Mode: while a full-screen game (or presentation) is running, the Win key is left entirely to
// Windows and the game, exactly as if Wincast weren't installed.
bool FullScreenAppActive() {
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (FAILED(SHQueryUserNotificationState(&state))) return false;
    return state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE;
}

} // namespace

HWND KeyboardHook::s_targetWnd = nullptr;
bool KeyboardHook::s_acceptInjected = false;
// 0xE8 is an unassigned virtual key (the one AutoHotkey uses). Injecting VK_F24 instead made the whole
// screen dim on every tap (measured; some overlay software reacts to F24).
WORD KeyboardHook::s_maskVk = 0xE8;
Engine::Snippets::Matcher KeyboardHook::s_matcher;
std::vector<Engine::Snippets::Snippet> KeyboardHook::s_snippets;
HWND KeyboardHook::s_typedWindow = nullptr;
bool KeyboardHook::s_winDown = false;
bool KeyboardHook::s_otherKeyPressed = false;
ULONGLONG KeyboardHook::s_winDownTimestamp = 0;
WheelHold KeyboardHook::s_wheel;
bool KeyboardHook::s_hyperDown = false;
bool KeyboardHook::s_hyperPressed = false;
bool KeyboardHook::s_hyperWin = false;
ULONGLONG KeyboardHook::s_hyperDownAt = 0;

namespace {

bool IsModifierKey(DWORD vk) {
    switch (vk) {
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_MENU: case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN:
            return true;
        default:
            return false;
    }
}

INPUT KeyInput(WORD vk, bool up, WORD scan = 0, bool extended = false) {
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = scan;
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended || vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = kOwnInputTag;   // the hook lets its own keys through untouched
    return in;
}

// Ctrl, Alt, Shift (and Win) in order going down, the other way round going up
int HyperModifiers(bool up, bool win, INPUT* out) {
    const WORD keys[4] = { VK_LCONTROL, VK_LMENU, VK_LSHIFT, VK_LWIN };
    const int count = win ? 4 : 3;
    for (int i = 0; i < count; ++i) out[i] = KeyInput(keys[up ? count - 1 - i : i], up);
    return count;
}

} // namespace

// Caps Lock held is the Hyper key. Its modifiers are pressed only once another key comes, in one batch with that key
// (re-sent behind them), so Caps Lock tapped alone never reaches Windows as Ctrl+Alt+Shift+Win (which opens Office or
// Start): it does what Settings says instead.
bool KeyboardHook::HandleHyper(const KBDLLHOOKSTRUCT* kbd, WPARAM wParam) {
    const auto& config = ConfigManager::Instance().GetConfig();
    const bool on = config.hyperKey == L"all" || config.hyperKey == L"meh";
    const bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
    const DWORD vk = kbd->vkCode;

    if (vk == VK_CAPITAL) {
        if (down) {
            if (s_hyperDown) return true;   // auto-repeat
            if (!on || (config.gameMode && FullScreenAppActive())) return false;   // Caps Lock as usual
            s_hyperDown = true;
            s_hyperPressed = false;
            s_hyperWin = config.hyperKey == L"all";
            s_hyperDownAt = GetTickCount64();
            return true;
        }
        if (!s_hyperDown) return false;
        const bool tap = !s_hyperPressed && GetTickCount64() - s_hyperDownAt < 500;
        ReleaseHyper();
        if (tap && config.hyperTap != L"none") {
            const WORD key = config.hyperTap == L"escape" ? static_cast<WORD>(VK_ESCAPE) : static_cast<WORD>(VK_CAPITAL);
            INPUT press[2] = { KeyInput(key, false), KeyInput(key, true) };
            SendInput(2, press, sizeof(INPUT));
        }
        return true;
    }

    // Another key while Caps Lock is held: the modifiers first, then this key again behind them
    if (s_hyperDown && down && !s_hyperPressed && !IsModifierKey(vk)) {
        INPUT batch[5];
        int n = HyperModifiers(false, s_hyperWin, batch);
        batch[n++] = KeyInput(static_cast<WORD>(vk), false, static_cast<WORD>(kbd->scanCode), (kbd->flags & LLKHF_EXTENDED) != 0);
        SendInput(static_cast<UINT>(n), batch, sizeof(INPUT));
        s_hyperPressed = true;
        return true;
    }
    return false;
}

void KeyboardHook::ReleaseHyper() {
    if (s_hyperDown && s_hyperPressed) {
        INPUT batch[4];
        const int n = HyperModifiers(true, s_hyperWin, batch);
        SendInput(static_cast<UINT>(n), batch, sizeof(INPUT));
    }
    s_hyperDown = false;
    s_hyperPressed = false;
}

KeyboardHook& KeyboardHook::Instance() {
    static KeyboardHook s_instance;
    return s_instance;
}

KeyboardHook::KeyboardHook() {}

KeyboardHook::~KeyboardHook() {
    Uninstall();
}

void KeyboardHook::ReloadSnippets() {
    s_snippets = ConfigManager::Instance().GetConfig().snippetsEnabled ? Engine::Snippets::All() : std::vector<Engine::Snippets::Snippet>();
    s_matcher.Reset();
    const auto& cfg = ConfigManager::Instance().GetConfig();
    UINT mods = 0, vk = 0;
    const bool ok = ParseChord(cfg.desktopWheelKeys, mods, vk);
    s_wheel.Configure(mods, vk, ok && cfg.desktopWheelEnabled && WheelShortcutClash(cfg.desktopWheelKeys, cfg).empty());
}

// Snippets: remember the last few typed characters (nothing else, nothing stored) and tell the window when they
// end in a trigger. Shortcuts, Enter, Tab, arrows and a change of window all start over.
void KeyboardHook::TrackTyping(const KBDLLHOOKSTRUCT* kbd) {
    const DWORD vk = kbd->vkCode;

    HWND foreground = GetForegroundWindow();
    if (foreground != s_typedWindow) {
        s_matcher.Reset();
        s_typedWindow = foreground;
    }

    switch (vk) {
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
            return; // modifiers and lock keys don't end a word
        case VK_BACK:
            s_matcher.Backspace();
            return;
        default:
            break;
    }

    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool win = (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 || (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
    if ((ctrl != alt) || win) { // Ctrl+X, Alt+X, Win+X are shortcuts, not typing (Ctrl+Alt together is AltGr)
        s_matcher.Reset();
        return;
    }

    BYTE state[256] = {};
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) state[VK_SHIFT] = 0x80;
    if (GetKeyState(VK_CAPITAL) & 1) state[VK_CAPITAL] = 1;
    if (ctrl && alt) { state[VK_CONTROL] = 0x80; state[VK_MENU] = 0x80; }
    const DWORD thread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    wchar_t chars[8] = {};
    // Flag 0x4: translating must not disturb the dead-key state of the window being typed into
    const int n = ToUnicodeEx(vk, kbd->scanCode, state, chars, 8, 0x4, GetKeyboardLayout(thread));
    if (n != 1 || chars[0] < 32) { // Enter, Tab, Esc, arrows, function keys, dead keys...
        s_matcher.Reset();
        return;
    }

    s_matcher.Feed(chars[0]);
    if (auto hit = s_matcher.Take(s_snippets, ConfigManager::Instance().GetConfig().snippetExpand == L"space")) {
        auto* payload = new Engine::Snippets::Snippet(std::move(*hit));
        if (!s_targetWnd || !PostMessageW(s_targetWnd, WM_WINCAST_EXPAND, reinterpret_cast<WPARAM>(payload), reinterpret_cast<LPARAM>(foreground))) {
            delete payload;
        }
    }
}

bool KeyboardHook::Install(HWND targetWnd) {
    if (m_hHook) return true;
    s_targetWnd = targetWnd;
    ReloadSnippets();
    wchar_t flag[8] = {};
    wchar_t mask[8] = {};
    if (GetEnvironmentVariableW(L"WINCAST_TEST_MASK_VK", mask, 8) > 0) s_maskVk = static_cast<WORD>(wcstoul(mask, nullptr, 16));
    s_acceptInjected = GetEnvironmentVariableW(L"WINCAST_TEST_ACCEPT_INJECTED", flag, 8) > 0 && flag[0] == L'1';
    m_hHook = SetWindowsHookExW(
        WH_KEYBOARD_LL,
        LowLevelKeyboardProc,
        GetModuleHandleW(nullptr),
        0
    );
    if (m_hHook) Log::Info("hook", L"keyboard hook installed");
    else Log::Error("hook", L"keyboard hook could not be installed, error " + std::to_wstring(GetLastError()));
    return (m_hHook != nullptr);
}

bool KeyboardHook::Reinstall(const char* reason) {
    if (!m_hHook || s_winDown || s_hyperDown) return false;   // never in the middle of a Win-key or Hyper press
    // Windows silently drops a low-level hook that once answered too slowly, and Wincast can't ask whether it still
    // has one. Hooking again is cheap and harmless, so it's done after the moments that tend to cause it (unlock,
    // resume, display changes) and every so often.
    HHOOK fresh = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
    if (!fresh) {
        Log::Warn("hook", L"re-hooking after " + std::wstring(reason, reason + strlen(reason)) + L" failed, error " +
                          std::to_wstring(GetLastError()) + L"; keeping the old hook");
        return false;
    }
    UnhookWindowsHookEx(m_hHook);
    m_hHook = fresh;
    if (strcmp(reason, "timer") != 0) Log::Info("hook", L"keyboard hook renewed after " + std::wstring(reason, reason + strlen(reason)));
    return true;
}

void KeyboardHook::Uninstall() {
    ReleaseHyper();   // never leave Ctrl/Alt/Shift/Win pressed behind
    if (m_hHook) {
        UnhookWindowsHookEx(m_hHook);
        m_hHook = nullptr;
    }
}

LRESULT CALLBACK KeyboardHook::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        KBDLLHOOKSTRUCT* kbd = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);

        // Ignore injected / synthetic keystrokes. Our own mask key is always ignored; other injected
        // input is only honoured when automated tests ask for it (WINCAST_TEST_ACCEPT_INJECTED=1).
        if ((kbd->flags & LLKHF_INJECTED) && (kbd->dwExtraInfo == kOwnInputTag || !s_acceptInjected)) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        // The user's own key while an AI step has borrowed the screen: it would land in that app, not in their window, so
        // it's kept from it (key-ups pass, so nothing stays held), and the screen is theirs again from the next step
        if (!(kbd->flags & LLKHF_INJECTED) && Engine::ScreenBorrow::OnUserKey(wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) return 1;

        DWORD vk = kbd->vkCode;
        bool isWin = (vk == VK_LWIN || vk == VK_RWIN);
        const auto& config = ConfigManager::Instance().GetConfig();

        // The Hyper key (Settings > Shortcuts): Caps Lock held = several modifiers
        if ((vk == VK_CAPITAL || s_hyperDown) && HandleHyper(kbd, wParam)) return 1;

        // The keyboard & mouse wheel: hold its shortcut anywhere but in Wincast itself (and not over a full-screen game)
        {
            const bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
            UINT held = 0;
            if (GetAsyncKeyState(VK_CONTROL) & 0x8000) held |= kModCtrl;
            if (GetAsyncKeyState(VK_MENU) & 0x8000) held |= kModAlt;
            if (GetAsyncKeyState(VK_SHIFT) & 0x8000) held |= kModShift;
            if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) held |= kModWin;
            const bool wasActive = s_wheel.Active();
            WheelHold::Result r = s_wheel.OnKey(vk, down, held);
            if (r.msg == WheelHold::Msg::Open && (GetForegroundWindow() == s_targetWnd || !s_targetWnd || (config.gameMode && FullScreenAppActive()))) {
                s_wheel.Reset();   // not here: the key goes to the app as usual
                s_wheel.OnKey(vk, false, held);   // forget that its press was kept
                r = {};
            }
            if (r.msg == WheelHold::Msg::Open && (held & (kModAlt | kModWin))) {
                // Alt / Win were pressed alone as far as the app knows: a key between keeps their release from
                // opening the menu bar or Start
                INPUT mask[2] = {};
                mask[0].type = mask[1].type = INPUT_KEYBOARD;
                mask[0].ki.wVk = mask[1].ki.wVk = s_maskVk;
                mask[0].ki.dwExtraInfo = mask[1].ki.dwExtraInfo = kOwnInputTag;
                mask[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, mask, sizeof(INPUT));
                if (held & kModWin) s_otherKeyPressed = true;
            }
            if (r.msg != WheelHold::Msg::None && s_targetWnd)
                PostMessageW(s_targetWnd, WM_WINCAST_WHEEL, static_cast<WPARAM>(r.msg), static_cast<LPARAM>(r.vk));
            if (r.swallow) return 1;
            if ((wasActive || s_wheel.Active()) && !WheelHold::IsModifier(vk)) return CallNextHookEx(nullptr, nCode, wParam, lParam);   // no snippets while it is open
        }

        if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
            if (config.snippetsEnabled && !isWin) TrackTyping(kbd);
            if (isWin) {
                s_winDown = true;
                // If any modifier key was already held, this is not a clean solo Win tap
                bool modDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 ||
                               (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 ||
                               (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                s_otherKeyPressed = modDown;
                s_winDownTimestamp = GetTickCount64();
            } else if (s_winDown) {
                s_otherKeyPressed = true;

                // Check for Window Snapping Hotkeys: Alt + Win + [Key]
                if (config.enableWindowHotkeys && (GetAsyncKeyState(VK_MENU) & 0x8000) && !(config.gameMode && FullScreenAppActive())) {
                    WindowSnapType snapType = WindowSnapType::Center;
                    bool isSnapKey = false;

                    switch (vk) {
                        case VK_LEFT:
                            snapType = WindowSnapType::LeftHalf;
                            isSnapKey = true;
                            break;
                        case VK_RIGHT:
                            snapType = WindowSnapType::RightHalf;
                            isSnapKey = true;
                            break;
                        case VK_UP:
                            snapType = WindowSnapType::Maximize;
                            isSnapKey = true;
                            break;
                        case VK_DOWN:
                            snapType = WindowSnapType::Minimize;
                            isSnapKey = true;
                            break;
                        case 'C':
                        case 'c':
                            snapType = WindowSnapType::Center;
                            isSnapKey = true;
                            break;
                        default:
                            break;
                    }

                    if (isSnapKey && s_targetWnd) {
                        PostMessageW(s_targetWnd, WM_WINCAST_SNAP, static_cast<WPARAM>(snapType), 0);
                        return 1; // Suppress hotkey from reaching active window
                    }
                }
            }
        } else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
            if (isWin) {
                if (s_winDown && !s_otherKeyPressed) {
                    ULONGLONG duration = GetTickCount64() - s_winDownTimestamp;
                    if (duration < 600 && !(config.gameMode && FullScreenAppActive())) {
                        // Clean single tap of Win key
                        if (config.activationKey == L"Win") {
                            // Inject dummy key (down and up) to suppress Windows Start Menu
                            // Windows Shell registers that a key combo occurred, avoiding Start Menu
                            INPUT input[2] = { 0 };
                            input[0].type = INPUT_KEYBOARD;
                            input[0].ki.wVk = s_maskVk;
                            input[0].ki.dwExtraInfo = kOwnInputTag;
                            input[1].type = INPUT_KEYBOARD;
                            input[1].ki.wVk = s_maskVk;
                            input[1].ki.dwFlags = KEYEVENTF_KEYUP;
                            input[1].ki.dwExtraInfo = kOwnInputTag;
                            SendInput(2, input, sizeof(INPUT));

                            if (s_targetWnd) {
                                PostMessageW(s_targetWnd, WM_WINCAST_TOGGLE, 0, 0);
                            }

                            s_winDown = false;
                            s_otherKeyPressed = false;
                            // Let the Win keyup pass through so OS clears VK_LWIN modifier state!
                            return CallNextHookEx(nullptr, nCode, wParam, lParam);
                        }
                    }
                }
                s_winDown = false;
                s_otherKeyPressed = false;
            }
        }
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

} // namespace Wincast::Hotkey
