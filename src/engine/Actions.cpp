#include "engine/Actions.h"
#include "engine/WindowManager.h"
#include "hotkey/HotkeyRules.h"
#include "utils/InputTag.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <mutex>
#include <set>
#include <comdef.h>
#include <wbemidl.h>

#pragma comment(lib, "wbemuuid.lib")

namespace Wincast::Engine::Actions {

namespace {

const std::vector<Action> kCatalog = {
    // Wincast's own features (run by the main window)
    { L"wincast_open",      L"Open Wincast",                 L"Wincast", Kind::Instant, L"", L"Opens the Wincast search bar" },
    { L"wincast_ai",        L"Ask Wincast's AI",             L"Wincast", Kind::Instant, L"", L"Opens the AI chat, ready to type or speak" },
    { L"wincast_dwim",      L"Say it, Wincast does it",      L"Wincast", Kind::Held,    L"", L"Hold, say what you want, let go: the AI does it", true },
    { L"wincast_writing",   L"Writing tools",                L"Wincast", Kind::Instant, L"", L"Rewrite, fix or translate the text you selected" },
    { L"wincast_clipboard", L"Clipboard history",            L"Wincast", Kind::Instant, L"", L"Shows what you copied recently, to paste again" },
    { L"wincast_ocr",       L"Copy text from the screen",    L"Wincast", Kind::Instant, L"", L"Select an area of the screen and copy its text" },
    { L"wincast_settings",  L"Wincast settings",             L"Wincast", Kind::Instant, L"", L"Opens Wincast's settings" },
    { L"wincast_emoji",     L"Emoji and symbols",            L"Wincast", Kind::Instant, L"", L"Opens Wincast's emoji search, to paste one" },
    { L"wincast_folder_jump", L"Jump to an open folder",     L"Wincast", Kind::Instant, L"", L"In an Open or Save box: go to a folder open in File Explorer" },
    // Windows
    { L"start",          L"Start menu",               L"Windows", Kind::Instant, L"lwin",           L"Opens the Windows Start menu" },
    { L"task_view",      L"All windows",              L"Windows", Kind::Instant, L"win+tab",        L"Shows every open window and your desktops" },
    { L"desktop",        L"Show the desktop",         L"Windows", Kind::Instant, L"win+d",          L"Hides every window; again brings them back" },
    { L"alt_tab_next",   L"Next window",              L"Windows", Kind::Repeat,  L"",               L"Switches to the next window, like Alt+Tab" },
    { L"alt_tab_prev",   L"Previous window",          L"Windows", Kind::Repeat,  L"",               L"Switches back, like Alt+Shift+Tab" },
    { L"desktop_next",   L"Next desktop",             L"Windows", Kind::Instant, L"ctrl+win+right", L"Moves to the virtual desktop on the right" },
    { L"desktop_prev",   L"Previous desktop",         L"Windows", Kind::Instant, L"ctrl+win+left",  L"Moves to the virtual desktop on the left" },
    { L"snap_left",      L"Window to the left",       L"Windows", Kind::Instant, L"win+left",       L"Snaps the window to the left half of the screen" },
    { L"snap_right",     L"Window to the right",      L"Windows", Kind::Instant, L"win+right",      L"Snaps the window to the right half of the screen" },
    { L"maximize",       L"Maximize the window",      L"Windows", Kind::Instant, L"win+up",         L"Makes the window fill the screen" },
    { L"minimize",       L"Minimize the window",      L"Windows", Kind::Instant, L"win+down",       L"Shrinks the window to the taskbar" },
    { L"quick_settings", L"Quick settings",           L"Windows", Kind::Instant, L"win+a",          L"Wi-Fi, Bluetooth, volume and brightness" },
    { L"notifications",  L"Notifications",            L"Windows", Kind::Instant, L"win+n",          L"Opens your notifications and the calendar" },
    { L"voice_typing",   L"Voice typing",             L"Windows", Kind::Instant, L"win+h",          L"Starts Windows voice typing in the current box" },
    { L"snip",           L"Screenshot (snip)",        L"Windows", Kind::Instant, L"win+shift+s",    L"Takes a screenshot of an area you select" },
    { L"osk",            L"On-screen keyboard",       L"Windows", Kind::Instant, L"win+ctrl+o",     L"Opens the Windows on-screen keyboard" },
    { L"explorer",       L"File Explorer",            L"Windows", Kind::Instant, L"win+e",          L"Opens a File Explorer window" },
    { L"lock",           L"Lock the PC",              L"Windows", Kind::Instant, L"",               L"Locks Windows; your apps keep running" },
    { L"back",           L"Back",                     L"Windows", Kind::Instant, L"alt+left",       L"Goes back in a browser or File Explorer" },
    { L"forward",        L"Forward",                  L"Windows", Kind::Instant, L"alt+right",      L"Goes forward in a browser or File Explorer" },
    { L"tab_prev",       L"Previous tab",             L"Windows", Kind::Instant, L"ctrl+shift+tab", L"Switches to the tab on the left" },
    { L"tab_next",       L"Next tab",                 L"Windows", Kind::Instant, L"ctrl+tab",       L"Switches to the tab on the right" },
    { L"new_tab",        L"New tab",                  L"Windows", Kind::Instant, L"ctrl+t",         L"Opens a new tab in the browser or app" },
    { L"address_bar",    L"Address bar",              L"Windows", Kind::Instant, L"ctrl+l",         L"Jumps to the browser's address bar" },
    { L"context_menu",   L"More options (menu)",      L"Windows", Kind::Instant, L"shift+f10",      L"Opens the right-click menu for what's selected" },
    { L"zoom_in",        L"Zoom in",                  L"Windows", Kind::Repeat,  L"ctrl+plus",      L"Makes the page or document bigger" },
    { L"zoom_out",       L"Zoom out",                 L"Windows", Kind::Repeat,  L"ctrl+minus",     L"Makes the page or document smaller" },
    { L"refresh",        L"Refresh",                  L"Windows", Kind::Instant, L"f5",             L"Reloads the page or folder" },
    // Keys
    { L"enter",       L"Enter",       L"Keys", Kind::Instant, L"enter",     L"Presses Enter: confirms or opens" },
    { L"escape",      L"Esc",         L"Keys", Kind::Instant, L"esc",       L"Presses Esc: closes or cancels" },
    { L"up",          L"Up",          L"Keys", Kind::Repeat,  L"up",        L"Arrow up" },
    { L"down",        L"Down",        L"Keys", Kind::Repeat,  L"down",      L"Arrow down" },
    { L"left",        L"Left",        L"Keys", Kind::Repeat,  L"left",      L"Arrow left" },
    { L"right",       L"Right",       L"Keys", Kind::Repeat,  L"right",     L"Arrow right" },
    { L"space",       L"Space",       L"Keys", Kind::Repeat,  L"space",     L"Presses Space: plays, pauses or ticks a box" },
    { L"backspace",   L"Backspace",   L"Keys", Kind::Repeat,  L"backspace", L"Deletes the character before the cursor" },
    { L"tab",         L"Tab",         L"Keys", Kind::Repeat,  L"tab",       L"Moves to the next field or button" },
    { L"shift_tab",   L"Shift+Tab",   L"Keys", Kind::Repeat,  L"shift+tab", L"Moves to the previous field or button" },
    { L"page_up",     L"Page up",     L"Keys", Kind::Repeat,  L"pageup",    L"Scrolls up one screen" },
    { L"page_down",   L"Page down",   L"Keys", Kind::Repeat,  L"pagedown",  L"Scrolls down one screen" },
    { L"home",        L"Home",        L"Keys", Kind::Instant, L"home",      L"Goes to the start of the line or page" },
    { L"end",         L"End",         L"Keys", Kind::Instant, L"end",       L"Goes to the end of the line or page" },
    // Editing
    { L"copy",         L"Copy",              L"Edit", Kind::Instant, L"ctrl+c",      L"Copies what's selected" },
    { L"paste",        L"Paste",             L"Edit", Kind::Instant, L"ctrl+v",      L"Pastes what you copied" },
    { L"cut",          L"Cut",               L"Edit", Kind::Instant, L"ctrl+x",      L"Cuts what's selected, to paste elsewhere" },
    { L"undo",         L"Undo",              L"Edit", Kind::Repeat,  L"ctrl+z",      L"Undoes the last change" },
    { L"redo",         L"Redo",              L"Edit", Kind::Repeat,  L"ctrl+y",      L"Does the undone change again" },
    { L"select_all",   L"Select all",        L"Edit", Kind::Instant, L"ctrl+a",      L"Selects everything in the box or page" },
    { L"select_left",  L"Select left",       L"Edit", Kind::Repeat,  L"shift+left",  L"Extends the selection one character left" },
    { L"select_right", L"Select right",      L"Edit", Kind::Repeat,  L"shift+right", L"Extends the selection one character right" },
    { L"select_up",    L"Select up",         L"Edit", Kind::Repeat,  L"shift+up",    L"Extends the selection one line up" },
    { L"select_down",  L"Select down",       L"Edit", Kind::Repeat,  L"shift+down",  L"Extends the selection one line down" },
    { L"save",         L"Save",              L"Edit", Kind::Instant, L"ctrl+s",      L"Saves the document" },
    { L"find",         L"Find",              L"Edit", Kind::Instant, L"ctrl+f",      L"Searches the page or document" },
    // Mouse
    { L"mouse_left",   L"Click (hold to drag)", L"Mouse", Kind::Held,    L"", L"Left mouse button; hold to drag", true },
    { L"mouse_right",  L"Right button (hold)",  L"Mouse", Kind::Held,    L"", L"Right mouse button, held while the button is", true },
    { L"right_click",  L"Right-click",          L"Mouse", Kind::Instant, L"", L"Right-clicks where the pointer is" },
    { L"mouse_middle", L"Middle-click",         L"Mouse", Kind::Held,    L"", L"Middle mouse button: opens links in a new tab", true },
    { L"double_click", L"Double-click",         L"Mouse", Kind::Instant, L"", L"Double-clicks where the pointer is" },
    { L"pad_keyboard", L"Controller keyboard",  L"Keys",  Kind::Instant, L"", L"Type with the sticks on Wincast's keyboard", true },
    // Media and system
    { L"play_pause",      L"Play / pause",     L"Media", Kind::Instant, L"", L"Plays or pauses music and videos" },
    { L"next_track",      L"Next track",       L"Media", Kind::Instant, L"", L"Skips to the next song or video" },
    { L"prev_track",      L"Previous track",   L"Media", Kind::Instant, L"", L"Goes back to the previous song or video" },
    { L"volume_up",       L"Volume up",        L"Media", Kind::Repeat,  L"", L"Turns the sound up" },
    { L"volume_down",     L"Volume down",      L"Media", Kind::Repeat,  L"", L"Turns the sound down" },
    { L"mute",            L"Mute",             L"Media", Kind::Instant, L"", L"Mutes or unmutes the sound" },
    { L"brightness_up",   L"Brightness up",    L"Media", Kind::Repeat,  L"", L"Makes a laptop screen brighter" },
    { L"brightness_down", L"Brightness down",  L"Media", Kind::Repeat,  L"", L"Makes a laptop screen dimmer" },
};

std::mutex g_lock;
std::set<WORD> g_keysDown;
bool g_mouseDown[3] = {};

bool IsExtended(WORD vk) {
    switch (vk) {
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_INSERT: case VK_DELETE: case VK_LWIN: case VK_RWIN: case VK_APPS: case VK_DIVIDE: case VK_RCONTROL: case VK_RMENU:
            return true;
        default:
            return false;
    }
}

INPUT KeyInput(WORD vk, bool up) {
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (IsExtended(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = kOwnInputTag;
    return in;
}

// Modifier names here; every other key name comes from the one shared table (Hotkey::KeyFromName)
WORD KeyFromName(const std::wstring& n) {
    if (n == L"ctrl" || n == L"control") return VK_CONTROL;
    if (n == L"shift") return VK_SHIFT;
    if (n == L"alt") return VK_MENU;
    if (n == L"win" || n == L"lwin" || n == L"windows" || n == L"super" || n == L"meta" || n == L"cmd") return VK_LWIN;
    return static_cast<WORD>(Hotkey::KeyFromName(n));
}

// The brightness helper runs as its own short process (WMI stays out of the launcher); one at a time
HANDLE g_brightnessProc = nullptr;

void SpawnBrightness(int delta) {
    if (g_brightnessProc) {
        if (WaitForSingleObject(g_brightnessProc, 0) == WAIT_TIMEOUT) return;
        CloseHandle(g_brightnessProc);
        g_brightnessProc = nullptr;
    }
    std::wstring cmd = L"\"" + Util::GetExePath() + L"\" --brightness " + std::to_wstring(delta);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        g_brightnessProc = pi.hProcess;
    }
}

} // namespace

const std::vector<Action>& All() { return kCatalog; }

const Action* Find(const std::wstring& id) {
    for (const auto& a : kCatalog) if (id == a.id) return &a;
    return nullptr;
}

namespace {
std::mutex g_macroLock;
std::vector<std::pair<std::wstring, std::wstring>> g_macroNames;
} // namespace

void SetMacroNames(const std::vector<std::pair<std::wstring, std::wstring>>& macros) {
    std::lock_guard g(g_macroLock);
    g_macroNames = macros;
}

std::wstring ParamPrefix(const std::wstring& id) {
    for (const wchar_t* p : kParamPrefixes) if (id.rfind(p, 0) == 0) return p;
    return {};
}

std::wstring ParamValue(const std::wstring& id) {
    const std::wstring prefix = ParamPrefix(id);
    return prefix.empty() ? std::wstring() : Util::TrimW(id.substr(prefix.size()));
}

bool IsKnown(const std::wstring& id) {
    if (id.empty() || Find(id)) return true;
    if (id.rfind(L"keys:", 0) == 0) return !ParseChord(id.substr(5)).empty();
    if (id.rfind(L"macro:", 0) == 0) return id.size() > 6;
    const std::wstring prefix = ParamPrefix(id), value = ParamValue(id);
    if (prefix.empty() || value.empty()) return false;
    WindowSnapType snap;
    return prefix != L"snap:" || WindowManager::TryParsePosition(value, snap);
}

std::wstring FromLegacyBinding(const std::wstring& type, const std::wstring& targetIn) {
    const std::wstring target = Util::TrimW(targetIn);
    if (type == L"ask_ai") return target.empty() ? L"wincast_ai" : L"ai:" + target;
    if (type == L"search") return target.empty() ? L"wincast_open" : L"search:" + target;
    if (target.empty()) return {};
    if (type == L"open_app") return L"app:" + target;
    if (type == L"open_item") return L"open:" + target;
    if (type == L"snap_window") return L"snap:" + target;
    return {};
}

namespace {
// "youtube.com/watch…" for a link, "Report.pdf" for a file, the folder's name for a folder
std::wstring ShortTarget(const std::wstring& target) {
    std::wstring t = target;
    const std::wstring lower = Util::ToLowerW(t);
    for (const wchar_t* scheme : { L"https://", L"http://" }) {
        if (lower.rfind(scheme, 0) == 0) {
            t = t.substr(wcslen(scheme));
            if (t.rfind(L"www.", 0) == 0) t = t.substr(4);
            while (!t.empty() && t.back() == L'/') t.pop_back();
            return t.size() > 40 ? t.substr(0, 39) + L"…" : t;
        }
    }
    std::wstring trimmed = t;
    while (trimmed.size() > 3 && (trimmed.back() == L'\\' || trimmed.back() == L'/')) trimmed.pop_back();
    const size_t slash = trimmed.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? trimmed : trimmed.substr(slash + 1);
    if (name.empty()) name = trimmed;
    return name.size() > 40 ? name.substr(0, 39) + L"…" : name;
}

std::wstring Quoted(const std::wstring& text, size_t max = 40) {
    return L"“" + (text.size() > max ? text.substr(0, max - 1) + L"…" : text) + L"”";
}
} // namespace

std::wstring Title(const std::wstring& id) {
    if (id.empty()) return L"Nothing";
    if (const std::wstring prefix = ParamPrefix(id); !prefix.empty()) {
        const std::wstring v = ParamValue(id);
        if (prefix == L"app:") return L"Open " + v;
        if (prefix == L"open:") return L"Open " + ShortTarget(v);
        if (prefix == L"ai:") return L"Ask the AI: " + Quoted(v);
        if (prefix == L"search:") return L"Search " + Quoted(v);
        if (prefix == L"skill:") return L"Skill: " + v;
        if (prefix == L"snap:") return L"Window: " + v;
    }
    if (id.rfind(L"macro:", 0) == 0) {
        std::lock_guard g(g_macroLock);
        for (const auto& [mid, name] : g_macroNames) if (L"macro:" + mid == id) return L"Macro: " + name;
        return L"Macro (deleted)";
    }
    if (id.rfind(L"keys:", 0) == 0) return L"Keys " + id.substr(5);
    if (const Action* a = Find(id)) return a->title;
    return id;
}

std::wstring Description(const std::wstring& id) {
    if (id.empty()) return L"Leaves this empty: nothing happens";
    if (const std::wstring prefix = ParamPrefix(id); !prefix.empty()) {
        const std::wstring v = ParamValue(id);
        if (prefix == L"app:") return L"Opens " + v + L", or switches to it; again while it's in front minimizes it";
        if (prefix == L"open:") return L"Opens " + v;
        if (prefix == L"ai:") return L"Sends this to Wincast's AI: " + v;
        if (prefix == L"search:") return L"Opens Wincast with “" + v + L"” typed in";
        if (prefix == L"skill:") return L"Runs your skill “" + v + L"”";
        if (prefix == L"snap:") return L"Moves the window in front: " + v;
    }
    if (id.rfind(L"macro:", 0) == 0) return L"Runs your macro, step by step";
    if (id.rfind(L"keys:", 0) == 0) return L"Presses " + id.substr(5);
    if (const Action* a = Find(id)) return a->description;
    return L"";
}

std::wstring Group(const std::wstring& id) {
    if (id.rfind(L"macro:", 0) == 0) return L"Macros";
    if (const std::wstring prefix = ParamPrefix(id); !prefix.empty()) {
        if (prefix == L"app:") return L"Apps";
        if (prefix == L"open:") return L"Links and files";
        if (prefix == L"snap:") return L"Windows";
        return L"Wincast";
    }
    if (const Action* a = Find(id)) return a->group;
    return L"";
}

bool IsPadOnly(const std::wstring& id) {
    const Action* a = Find(id);
    return a && a->padOnly;
}

std::vector<std::wstring> PickList() {
    std::vector<std::wstring> out{ L"" };
    {
        std::lock_guard g(g_macroLock);
        for (const auto& [mid, name] : g_macroNames) out.push_back(L"macro:" + mid);   // your macros first
    }
    for (const auto& a : kCatalog) out.push_back(a.id);
    return out;
}

std::vector<std::wstring> Filter(const std::wstring& filter, bool forPad) {
    std::vector<std::wstring> words;
    {
        std::wstring w;
        for (wchar_t c : Util::ToLowerW(filter) + L" ") {
            if (c == L' ') { if (!w.empty()) words.push_back(w); w.clear(); }
            else w += c;
        }
    }
    std::vector<std::wstring> out;
    for (const auto& id : PickList()) {
        if (!forPad && IsPadOnly(id)) continue;
        if (!words.empty()) {
            if (id.empty()) continue;   // "Nothing" only shows in the unfiltered list
            std::wstring hay = Title(id) + L" " + Description(id) + L" " + Group(id);
            if (const Action* a = Find(id)) hay += std::wstring(L" ") + a->keys;
            hay = Util::ToLowerW(hay);
            bool all = true;
            for (const auto& w : words) if (hay.find(w) == std::wstring::npos) { all = false; break; }
            if (!all) continue;
        }
        out.push_back(id);
    }
    return out;
}

bool IsDestructive(const std::wstring& id) {
    std::wstring chord = id;
    if (chord.rfind(L"keys:", 0) == 0) chord = chord.substr(5);
    else if (const Action* a = Find(id)) chord = a->keys;
    chord = Util::ToLowerW(chord);
    auto vks = ParseChord(chord);
    const bool ctrl = std::find(vks.begin(), vks.end(), VK_CONTROL) != vks.end();
    const bool alt = std::find(vks.begin(), vks.end(), VK_MENU) != vks.end();
    for (WORD vk : vks) {
        if (vk == VK_DELETE) return true;
        if (alt && vk == VK_F4) return true;
        if (ctrl && (vk == 'W' || vk == 'Q')) return true;
    }
    return id == L"shutdown" || id == L"restart" || id == L"sign_out";
}

std::vector<WORD> ParseChord(const std::wstring& chordIn) {
    std::wstring chord = Util::ToLowerW(Util::TrimW(chordIn));
    std::vector<WORD> mods, keys;
    size_t start = 0;
    while (start <= chord.size()) {
        size_t plus = chord.find(L'+', start);
        // "ctrl++" means ctrl and the plus key
        if (plus == start && plus != std::wstring::npos && plus + 1 == chord.size()) { keys.push_back(VK_OEM_PLUS); break; }
        std::wstring part = Util::TrimW(chord.substr(start, plus == std::wstring::npos ? std::wstring::npos : plus - start));
        if (part == L"hyper" || part == L"meh") {   // the same Hyper key meaning as keyboard shortcuts
            const UINT hm = part == L"meh" ? (Hotkey::kModCtrl | Hotkey::kModAlt | Hotkey::kModShift) : Hotkey::HyperMods();
            if (hm & Hotkey::kModCtrl) mods.push_back(VK_CONTROL);
            if (hm & Hotkey::kModAlt) mods.push_back(VK_MENU);
            if (hm & Hotkey::kModShift) mods.push_back(VK_SHIFT);
            if (hm & Hotkey::kModWin) mods.push_back(VK_LWIN);
        } else if (!part.empty()) {
            WORD vk = KeyFromName(part);
            if (!vk) return {};
            if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN) mods.push_back(vk);
            else keys.push_back(vk);
        }
        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }
    if (keys.empty() && mods.size() == 1 && mods[0] == VK_LWIN) return mods;   // the Windows key on its own
    if (keys.empty()) return {};
    mods.insert(mods.end(), keys.begin(), keys.end());
    return mods;
}

bool IsWincastAction(const std::wstring& id) { return id.rfind(L"wincast_", 0) == 0 || !ParamPrefix(id).empty(); }

void KeyChord(const std::vector<WORD>& vks) {
    if (vks.empty()) return;
    std::vector<INPUT> in;
    for (WORD vk : vks) in.push_back(KeyInput(vk, false));
    for (auto it = vks.rbegin(); it != vks.rend(); ++it) in.push_back(KeyInput(*it, true));
    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
}

void KeyDown(WORD vk) {
    { std::lock_guard g(g_lock); g_keysDown.insert(vk); }
    INPUT in = KeyInput(vk, false);
    SendInput(1, &in, sizeof(INPUT));
}

void KeyUp(WORD vk) {
    { std::lock_guard g(g_lock); g_keysDown.erase(vk); }
    INPUT in = KeyInput(vk, true);
    SendInput(1, &in, sizeof(INPUT));
}

void MouseMove(int dx, int dy) {
    if (!dx && !dy) return;
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    in.mi.dwExtraInfo = kOwnInputTag;
    SendInput(1, &in, sizeof(INPUT));
}

void MouseButton(int button, bool down) {
    static const DWORD kDown[3] = { MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN };
    static const DWORD kUp[3] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP };
    button = std::clamp(button, 0, 2);
    { std::lock_guard g(g_lock); g_mouseDown[button] = down; }
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = down ? kDown[button] : kUp[button];
    in.mi.dwExtraInfo = kOwnInputTag;
    SendInput(1, &in, sizeof(INPUT));
}

void Wheel(int amount, bool horizontal) {
    if (!amount) return;
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.mouseData = static_cast<DWORD>(amount);
    in.mi.dwFlags = horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL;
    in.mi.dwExtraInfo = kOwnInputTag;
    SendInput(1, &in, sizeof(INPUT));
}

bool Perform(const std::wstring& id, bool down) {
    if (id.empty() || IsWincastAction(id)) return false;
    if (id.rfind(L"keys:", 0) == 0) {
        if (!down || IsDestructive(id)) return false;
        auto vks = ParseChord(id.substr(5));
        if (vks.empty()) return false;
        KeyChord(vks);
        return true;
    }
    const Action* a = Find(id);
    if (!a) return false;
    if (a->kind == Kind::Held) {
        if (id == L"mouse_left") MouseButton(0, down);
        else if (id == L"mouse_right") MouseButton(1, down);
        else if (id == L"mouse_middle") MouseButton(2, down);
        return true;
    }
    if (!down) return true;
    if (id == L"right_click") { MouseButton(1, true); MouseButton(1, false); return true; }
    if (id == L"double_click") { MouseButton(0, true); MouseButton(0, false); MouseButton(0, true); MouseButton(0, false); return true; }
    if (id == L"lock") return LockWorkStation() != FALSE;
    if (id == L"play_pause") { KeyChord({ VK_MEDIA_PLAY_PAUSE }); return true; }
    if (id == L"next_track") { KeyChord({ VK_MEDIA_NEXT_TRACK }); return true; }
    if (id == L"prev_track") { KeyChord({ VK_MEDIA_PREV_TRACK }); return true; }
    if (id == L"volume_up") { KeyChord({ VK_VOLUME_UP }); return true; }
    if (id == L"volume_down") { KeyChord({ VK_VOLUME_DOWN }); return true; }
    if (id == L"mute") { KeyChord({ VK_VOLUME_MUTE }); return true; }
    if (id == L"brightness_up") { SpawnBrightness(10); return true; }
    if (id == L"brightness_down") { SpawnBrightness(-10); return true; }
    if (a->keys && *a->keys) {
        auto vks = ParseChord(a->keys);
        if (vks.empty()) return false;
        KeyChord(vks);
        return true;
    }
    return false;
}

void AltTabSession::Step(bool forward) {
    if (!m_active) {
        KeyDown(VK_MENU);
        m_active = true;
    }
    if (forward) KeyChord({ VK_TAB });
    else KeyChord({ VK_SHIFT, VK_TAB });
}

void AltTabSession::End() {
    if (!m_active) return;
    m_active = false;
    KeyUp(VK_MENU);
}

void ReleaseAll() {
    std::set<WORD> keys;
    bool mouse[3];
    {
        std::lock_guard g(g_lock);
        keys = g_keysDown;
        g_keysDown.clear();
        std::copy(std::begin(g_mouseDown), std::end(g_mouseDown), mouse);
        std::fill(std::begin(g_mouseDown), std::end(g_mouseDown), false);
    }
    for (WORD vk : keys) { INPUT in = KeyInput(vk, true); SendInput(1, &in, sizeof(INPUT)); }
    for (int b = 0; b < 3; ++b) {
        if (!mouse[b]) continue;
        static const DWORD kUp[3] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP };
        INPUT in = {};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = kUp[b];
        in.mi.dwExtraInfo = kOwnInputTag;
        SendInput(1, &in, sizeof(INPUT));
    }
}

// `Wincast.exe --brightness <delta>`: changes the laptop panel's brightness through WMI, then exits
int BrightnessHelperMain(int delta) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE, nullptr);
    int rc = 1;
    IWbemLocator* locator = nullptr;
    IWbemServices* services = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void**>(&locator))) &&
        SUCCEEDED(locator->ConnectServer(_bstr_t(L"ROOT\\WMI"), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services))) {
        CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        int current = -1;
        IEnumWbemClassObject* en = nullptr;
        if (SUCCEEDED(services->ExecQuery(_bstr_t(L"WQL"), _bstr_t(L"SELECT CurrentBrightness FROM WmiMonitorBrightness"),
                                          WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en))) {
            IWbemClassObject* obj = nullptr;
            ULONG got = 0;
            if (en->Next(3000, 1, &obj, &got) == S_OK && got) {
                VARIANT v;
                VariantInit(&v);
                if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) current = v.vt == VT_UI1 ? v.bVal : static_cast<int>(v.lVal);
                VariantClear(&v);
                obj->Release();
            }
            en->Release();
        }
        if (current >= 0) {
            const int target = std::clamp(current + delta, 0, 100);
            IEnumWbemClassObject* methods = nullptr;
            if (SUCCEEDED(services->ExecQuery(_bstr_t(L"WQL"), _bstr_t(L"SELECT * FROM WmiMonitorBrightnessMethods"),
                                              WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &methods))) {
                IWbemClassObject* inst = nullptr;
                ULONG got = 0;
                if (methods->Next(3000, 1, &inst, &got) == S_OK && got) {
                    VARIANT path;
                    VariantInit(&path);
                    IWbemClassObject* cls = nullptr;
                    IWbemClassObject* inDef = nullptr;
                    IWbemClassObject* args = nullptr;
                    if (SUCCEEDED(inst->Get(L"__PATH", 0, &path, nullptr, nullptr)) &&
                        SUCCEEDED(services->GetObject(_bstr_t(L"WmiMonitorBrightnessMethods"), 0, nullptr, &cls, nullptr)) &&
                        SUCCEEDED(cls->GetMethod(L"WmiSetBrightness", 0, &inDef, nullptr)) &&
                        SUCCEEDED(inDef->SpawnInstance(0, &args))) {
                        VARIANT t; VariantInit(&t); t.vt = VT_I4; t.lVal = 0;
                        VARIANT b; VariantInit(&b); b.vt = VT_UI1; b.bVal = static_cast<BYTE>(target);
                        args->Put(L"Timeout", 0, &t, 0);
                        args->Put(L"Brightness", 0, &b, 0);
                        if (SUCCEEDED(services->ExecMethod(path.bstrVal, _bstr_t(L"WmiSetBrightness"), 0, nullptr, args, nullptr, nullptr))) rc = 0;
                    }
                    if (args) args->Release();
                    if (inDef) inDef->Release();
                    if (cls) cls->Release();
                    VariantClear(&path);
                    inst->Release();
                }
                methods->Release();
            }
        }
    }
    if (services) services->Release();
    if (locator) locator->Release();
    CoUninitialize();
    return rc;
}

} // namespace Wincast::Engine::Actions
