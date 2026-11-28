#pragma once

// The keyboard & mouse wheel's hold shortcut, seen by the low-level keyboard hook: pure logic (no Windows calls), so
// it can be unit-tested. Pressing the chord opens the wheel; while it is open, arrows, 1-9, Enter and Esc go to the
// wheel instead of the app; letting go of any key of the chord closes it and runs the slice.

#include <windows.h>
#include <bitset>
#include <string>

namespace Wincast { struct AppConfig; }

namespace Wincast::Hotkey {

class WheelHold {
public:
    enum class Msg { None, Open, Release, Key, Cancel };
    struct Result {
        bool swallow = false;   // keep this key from the app
        Msg msg = Msg::None;
        UINT vk = 0;            // for Msg::Key
    };

    // mods = kMod* bits (HotkeyRules.h), vk = the main key; enabled false = never opens
    void Configure(UINT mods, UINT vk, bool enabled);
    // One key event. heldMods = the kMod* modifiers held right now (before this event).
    Result OnKey(UINT vk, bool down, UINT heldMods);
    bool Active() const { return m_active; }
    // The window lost track of the keys (a missed key-up): forget the hold
    void Reset();

    static bool IsModifier(UINT vk);
    static UINT ModOf(UINT vk);           // the kMod* bit a modifier key sets (0 for other keys)
    static bool IsWheelKey(UINT vk);      // arrows, 1-9 (and the number pad), Enter, Esc

private:
    UINT m_mods = 0;
    UINT m_vk = 0;
    bool m_enabled = false;
    bool m_active = false;
    std::bitset<256> m_swallowedDown;     // keys whose press was kept from the app: their release is too
};

// What of Wincast's own already uses the wheel's shortcut ("Opening Wincast", "Clipboard history", a shortcut's
// label...); empty when nothing does. The wheel stays off while it clashes.
std::wstring WheelShortcutClash(const std::wstring& chord, const AppConfig& cfg);

} // namespace Wincast::Hotkey
