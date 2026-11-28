#include "hotkey/WheelHold.h"
#include "hotkey/HotkeyRules.h"
#include "Types.h"

namespace Wincast::Hotkey {

void WheelHold::Configure(UINT mods, UINT vk, bool enabled) {
    m_mods = mods;
    m_vk = vk & 0xFF;
    m_enabled = enabled && vk != 0 && mods != 0;   // a bare key would steal normal typing
    if (!m_enabled) m_active = false;
}

void WheelHold::Reset() {
    m_active = false;
}

bool WheelHold::IsModifier(UINT vk) {
    return ModOf(vk) != 0;
}

UINT WheelHold::ModOf(UINT vk) {
    switch (vk) {
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return kModCtrl;
        case VK_MENU: case VK_LMENU: case VK_RMENU: return kModAlt;
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return kModShift;
        case VK_LWIN: case VK_RWIN: return kModWin;
        default: return 0;
    }
}

bool WheelHold::IsWheelKey(UINT vk) {
    if (vk >= '1' && vk <= '9') return true;
    if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9) return true;
    switch (vk) {
        case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_RETURN: case VK_ESCAPE: return true;
        default: return false;
    }
}

WheelHold::Result WheelHold::OnKey(UINT vk, bool down, UINT heldMods) {
    Result r;
    vk &= 0xFF;
    if (!down && m_swallowedDown.test(vk)) {   // its press never reached the app: neither does its release
        m_swallowedDown.reset(vk);
        r.swallow = true;
    }
    if (!m_active) {
        if (down && m_enabled && vk == m_vk && heldMods == m_mods) {
            m_active = true;
            m_swallowedDown.set(vk);
            r.swallow = true;
            r.msg = Msg::Open;
        }
        return r;
    }
    // the wheel is open
    if (down) {
        if (vk == m_vk) { r.swallow = true; return r; }   // auto-repeat of the held key
        if (IsModifier(vk)) return r;                      // more modifiers: let them through
        if (IsWheelKey(vk)) {
            m_swallowedDown.set(vk);
            r.swallow = true;
            r.msg = Msg::Key;
            r.vk = vk;
            return r;
        }
        m_active = false;   // another shortcut: the user is doing something else
        r.msg = Msg::Cancel;
        return r;
    }
    if (vk == m_vk || (ModOf(vk) & m_mods) != 0) {
        m_active = false;
        r.msg = Msg::Release;
    }
    return r;
}

std::wstring WheelShortcutClash(const std::wstring& chord, const AppConfig& cfg) {
    UINT mods = 0, vk = 0;
    if (!ParseChord(chord, mods, vk)) return L"";
    auto same = [&](const std::wstring& other) {
        UINT m = 0, v = 0;
        return !other.empty() && ParseChord(other, m, v) && m == mods && v == vk;
    };
    if (same(cfg.activationKey)) return L"Opening Wincast";
    if (cfg.clipboardHistory && same(cfg.clipboardHotkey)) return L"Clipboard history";
    if (same(cfg.writingHotkey)) return L"Writing tools";
    if (same(cfg.folderJumpHotkey)) return L"Folder jump";
    if (same(cfg.ocrHotkey)) return L"Copy text from the screen";
    for (const auto& b : cfg.hotkeys)
        if (same(b.keys)) return b.label.empty() ? std::wstring(L"One of your shortcuts") : b.label;
    return L"";
}

} // namespace Wincast::Hotkey
