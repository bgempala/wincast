#include "hotkey/HotkeyRules.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <cwctype>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace Wincast::Hotkey {

namespace {

struct NamedKey {
    const wchar_t* name;
    UINT vk;
};

const NamedKey kNamedKeys[] = {
    { L"space", VK_SPACE },       { L"enter", VK_RETURN },     { L"tab", VK_TAB },
    { L"esc", VK_ESCAPE },        { L"backspace", VK_BACK },   { L"delete", VK_DELETE },
    { L"insert", VK_INSERT },     { L"home", VK_HOME },        { L"end", VK_END },
    { L"pageup", VK_PRIOR },      { L"pagedown", VK_NEXT },
    { L"up", VK_UP },             { L"down", VK_DOWN },        { L"left", VK_LEFT },        { L"right", VK_RIGHT },
    { L"plus", VK_OEM_PLUS },     { L"minus", VK_OEM_MINUS },  { L"comma", VK_OEM_COMMA },  { L"period", VK_OEM_PERIOD },
    { L"slash", VK_OEM_2 },       { L"semicolon", VK_OEM_1 },  { L"quote", VK_OEM_7 },      { L"lbracket", VK_OEM_4 },
    { L"rbracket", VK_OEM_6 },    { L"backslash", VK_OEM_5 },  { L"backtick", VK_OEM_3 },
    { L"numadd", VK_ADD },        { L"numsub", VK_SUBTRACT },  { L"nummul", VK_MULTIPLY },  { L"numdiv", VK_DIVIDE },
    { L"printscreen", VK_SNAPSHOT }, { L"pause", VK_PAUSE },   { L"scrolllock", VK_SCROLL },
};

// Alternative spellings accepted when parsing
const NamedKey kAliases[] = {
    { L"return", VK_RETURN },  { L"escape", VK_ESCAPE }, { L"bksp", VK_BACK },   { L"del", VK_DELETE },
    { L"ins", VK_INSERT },     { L"pgup", VK_PRIOR },     { L"pgdn", VK_NEXT },   { L"=", VK_OEM_PLUS },
    { L"-", VK_OEM_MINUS },    { L",", VK_OEM_COMMA },    { L".", VK_OEM_PERIOD },{ L"/", VK_OEM_2 },
    { L";", VK_OEM_1 },        { L"'", VK_OEM_7 },        { L"[", VK_OEM_4 },     { L"]", VK_OEM_6 },
    { L"\\", VK_OEM_5 },       { L"`", VK_OEM_3 },        { L"equals", VK_OEM_PLUS }, { L"prtsc", VK_SNAPSHOT },
};

bool IsModifierVk(UINT vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_MENU || vk == VK_LMENU ||
           vk == VK_RMENU || vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LWIN || vk == VK_RWIN;
}

bool IsFunctionKey(UINT vk, int from, int to) {
    return vk >= static_cast<UINT>(VK_F1 + from - 1) && vk <= static_cast<UINT>(VK_F1 + to - 1);
}

bool IsLetter(UINT vk) { return vk >= 'A' && vk <= 'Z'; }
bool IsDigit(UINT vk) { return vk >= '0' && vk <= '9'; }

bool IsNavigationKey(UINT vk) {
    return vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END ||
           vk == VK_PRIOR || vk == VK_NEXT;
}

int ModifierCount(UINT mods) {
    return ((mods & kModCtrl) ? 1 : 0) + ((mods & kModAlt) ? 1 : 0) + ((mods & kModShift) ? 1 : 0) + ((mods & kModWin) ? 1 : 0);
}

ChordCheck Blocked(std::wstring why) { return { Severity::Blocked, std::move(why) }; }
ChordCheck Warn(std::wstring why) { return { Severity::Warning, std::move(why) }; }

// What popular apps do with Ctrl+Shift+<letter>
const wchar_t* CtrlShiftLetterUse(UINT vk) {
    switch (vk) {
        case 'N': return L"opens an incognito/private window in browsers and creates a new folder in Explorer";
        case 'T': return L"reopens the last closed tab in browsers";
        case 'W': return L"closes the whole window in Chrome, Edge and VS Code";
        case 'P': return L"opens the command palette in VS Code and a private window in Firefox";
        case 'I': return L"opens developer tools in browsers";
        case 'J': return L"opens the downloads page or developer console in browsers";
        case 'B': return L"toggles the bookmarks bar in browsers";
        case 'O': return L"opens the bookmark manager in browsers";
        case 'R': return L"hard-reloads the page in browsers";
        case 'S': return L"is \"Save As\" in many apps";
        case 'Q': return L"quits the browser";
        case 'A': return L"searches open tabs in Chrome";
        case 'D': return L"bookmarks all open tabs in browsers";
        case 'M': return L"switches the browser profile";
        case 'F': return L"searches across files in VS Code";
        case 'E': return L"opens the explorer/extensions view in VS Code";
        case 'X': return L"opens the extensions view in VS Code";
        default: return nullptr;
    }
}

} // namespace

bool ParseChord(std::wstring_view text, UINT& outMods, UINT& outVk) {
    UINT mods = 0;
    UINT vk = 0;

    // Split on '+', but keep a literal "+" key written as "Ctrl++" working
    std::wstring s = Util::ToLowerW(std::wstring(text));
    std::vector<std::wstring> tokens;
    std::wstring cur;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'+') {
            if (cur.empty() && (i + 1 >= s.size() || s[i + 1] == L'+' ) && !tokens.empty()) {
                tokens.push_back(L"plus");
                continue;
            }
            tokens.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(s[i]);
        }
    }
    tokens.push_back(cur);

    for (auto& raw : tokens) {
        std::wstring tok = Util::TrimW(raw);
        if (tok.empty()) continue;
        if (tok == L"ctrl" || tok == L"control") { mods |= kModCtrl; continue; }
        if (tok == L"alt" || tok == L"menu") { mods |= kModAlt; continue; }
        if (tok == L"shift") { mods |= kModShift; continue; }
        if (tok == L"win" || tok == L"windows" || tok == L"super") { mods |= kModWin; continue; }

        if (vk != 0) return false; // two main keys

        UINT found = 0;
        for (const auto& k : kNamedKeys) if (tok == k.name) found = k.vk;
        for (const auto& k : kAliases) if (tok == k.name) found = k.vk;
        if (!found && tok.size() == 1 && ((tok[0] >= L'a' && tok[0] <= L'z') || (tok[0] >= L'0' && tok[0] <= L'9'))) {
            found = static_cast<UINT>(towupper(tok[0]));
        }
        if (!found && tok.size() >= 2 && tok[0] == L'f') {
            int n = _wtoi(tok.c_str() + 1);
            bool digitsOnly = std::all_of(tok.begin() + 1, tok.end(), [](wchar_t c) { return iswdigit(c); });
            if (digitsOnly && n >= 1 && n <= 24) found = static_cast<UINT>(VK_F1 + n - 1);
        }
        if (!found) return false;
        vk = found;
    }

    if (vk == 0) return false;
    outMods = mods;
    outVk = vk;
    return true;
}

std::wstring KeyName(UINT vk) {
    if (IsLetter(vk) || IsDigit(vk)) return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    for (const auto& k : kNamedKeys) {
        if (k.vk == vk) {
            std::wstring n = k.name;
            n[0] = static_cast<wchar_t>(towupper(n[0]));
            if (n == L"Pageup") return L"PageUp";
            if (n == L"Pagedown") return L"PageDown";
            if (n == L"Printscreen") return L"PrintScreen";
            if (n == L"Scrolllock") return L"ScrollLock";
            if (n == L"Lbracket") return L"LBracket";
            if (n == L"Rbracket") return L"RBracket";
            return n;
        }
    }
    return {};
}

std::wstring FormatChord(UINT mods, UINT vk) {
    std::wstring out;
    auto add = [&](const wchar_t* part) {
        if (!out.empty()) out += L"+";
        out += part;
    };
    if (mods & kModCtrl) add(L"Ctrl");
    if (mods & kModAlt) add(L"Alt");
    if (mods & kModShift) add(L"Shift");
    if (mods & kModWin) add(L"Win");
    std::wstring key = KeyName(vk);
    if (!key.empty()) add(key.c_str());
    return out;
}

ChordCheck CheckChord(UINT mods, UINT vk) {
    mods &= (kModCtrl | kModAlt | kModShift | kModWin);
    const bool ctrl = mods & kModCtrl, alt = mods & kModAlt, shift = mods & kModShift;
    const int count = ModifierCount(mods);

    if (vk == 0 || IsModifierVk(vk)) {
        return Blocked(L"Press a normal key together with the modifiers (for example Ctrl+Shift+W).");
    }
    if (mods & kModWin) {
        return Blocked(L"Shortcuts that use the Windows key are reserved for Windows.");
    }
    if (vk == VK_F12) {
        return Blocked(L"F12 is reserved by Windows for debuggers.");
    }
    if (vk == VK_ESCAPE || vk == VK_TAB) {
        return Blocked(L"Tab and Esc shortcuts are used by Windows (Alt+Tab, Ctrl+Shift+Esc, Ctrl+Esc...) and by every app.");
    }
    if (vk == VK_SNAPSHOT) {
        return Blocked(L"Print Screen is used by Windows for screenshots.");
    }
    if (vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL || vk == VK_APPS) {
        return Blocked(L"This key has a system function of its own.");
    }

    if (count == 0) {
        if (IsFunctionKey(vk, 13, 24)) return {};   // keys that normal keyboards don't have: safe to claim
        return Blocked(L"Add at least two modifiers (for example Ctrl+Shift) so it can't clash with normal typing.");
    }

    if (count == 1) {
        if (IsFunctionKey(vk, 13, 24)) return {};
        if (ctrl) return Blocked(L"Ctrl+key is used by almost every app (copy, paste, save, find, close tab...). Use at least two modifiers.");
        if (alt) return Blocked(L"Alt+key opens menus and system commands (Alt+F4, Alt+Left...). Use at least two modifiers.");
        return Blocked(L"Shift+key is used for typing capitals and selecting text. Use at least two modifiers.");
    }

    // ---- Two or more modifiers --------------------------------------------------------------------
    if (ctrl && alt && vk == VK_DELETE) {
        return Blocked(L"Ctrl+Alt+Delete is the Windows security screen and can never be overridden.");
    }
    if (IsNavigationKey(vk)) {
        if (ctrl && shift) return Blocked(L"Ctrl+Shift+arrows/Home/End select text in every editor.");
        if (ctrl && alt) return Blocked(L"Ctrl+Alt+arrows rotate the screen with some graphics drivers.");
        if (alt && shift) return Blocked(L"Alt+Shift+arrows move lines and windows in many apps.");
    }
    if (vk == VK_BACK || vk == VK_DELETE) {
        if (ctrl && shift && vk == VK_DELETE) return Warn(L"Ctrl+Shift+Delete opens \"Clear browsing data\" in browsers.");
    }
    if (ctrl && shift && !alt) {
        if (vk == 'Z') return Blocked(L"Ctrl+Shift+Z is Redo in almost every app.");
        if (vk == 'C' || vk == 'V') return Blocked(L"Ctrl+Shift+C / Ctrl+Shift+V copy and paste in terminals and \"paste without formatting\" in other apps.");
        if (IsLetter(vk)) {
            if (const wchar_t* use = CtrlShiftLetterUse(vk)) {
                return Warn(L"Ctrl+Shift+" + KeyName(vk) + L" " + use + L". Wincast's shortcut will take priority everywhere.");
            }
        }
    }
    if (ctrl && alt && !shift && (IsLetter(vk) || IsDigit(vk))) {
        return Warn(L"Ctrl+Alt is the same as AltGr on many keyboard layouts, so this might stop a typed character from working.");
    }
    if (vk == VK_RETURN && alt) {
        return Warn(L"Alt+Enter shows properties / toggles full screen in many apps.");
    }
    return {};
}

} // namespace Wincast::Hotkey
