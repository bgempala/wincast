#include "engine/PadLayoutAi.h"
#include "engine/Actions.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <set>

namespace Wincast::Engine::Pad::LayoutAi {

namespace {

bool IsKeyChar(wchar_t c) {
    return iswalnum(c) || c == L'=' || c == L'-' || c == L',' || c == L'.' || c == L'/' || c == L'[' || c == L']' || c == L';' ||
           c == L'\'' || c == L'`' || c == L'\\';
}

// "ctrl+shift+n" from the text starting at `pos` (a modifier), or ""
std::wstring ChordAt(const std::wstring& lower, size_t pos) {
    std::wstring out;
    size_t i = pos;
    for (;;) {
        size_t j = i;
        while (j < lower.size() && IsKeyChar(lower[j])) ++j;
        if (j == i) return {};
        std::wstring part = lower.substr(i, j - i);
        if (part == L"control") part = L"ctrl";
        if (part == L"pgup") part = L"pageup";
        if (part == L"pgdn") part = L"pagedown";
        if (part == L"del") part = L"delete";
        out += (out.empty() ? L"" : L"+") + part;
        const bool modifier = part == L"ctrl" || part == L"alt" || part == L"shift" || part == L"win";
        if (j < lower.size() && lower[j] == L'+' && modifier) { i = j + 1; continue; }
        // a lone "+" key after a modifier: "ctrl++"
        if (modifier && j + 1 < lower.size() && lower[j] == L'+' && lower[j + 1] == L'+') { out += L"+plus"; break; }
        if (modifier) return {};   // a modifier with no key
        break;
    }
    return out;
}

} // namespace

std::wstring FindChord(const std::wstring& text) {
    const std::wstring lower = Util::ToLowerW(text);
    for (const wchar_t* mod : { L"ctrl+", L"control+", L"alt+", L"shift+", L"win+" }) {
        for (size_t pos = lower.find(mod); pos != std::wstring::npos; pos = lower.find(mod, pos + 1)) {
            if (pos > 0 && iswalnum(lower[pos - 1])) continue;   // inside a word
            const std::wstring chord = ChordAt(lower, pos);
            if (!chord.empty() && !Actions::ParseChord(chord).empty()) return chord;
        }
    }
    // a function key on its own ("F5", "Refresh (F5)")
    for (size_t pos = lower.find(L'f'); pos != std::wstring::npos; pos = lower.find(L'f', pos + 1)) {
        if (pos > 0 && iswalnum(lower[pos - 1])) continue;
        size_t j = pos + 1;
        while (j < lower.size() && iswdigit(lower[j])) ++j;
        if (j == pos + 1 || j - pos > 3 || (j < lower.size() && iswalnum(lower[j]))) continue;
        const std::wstring key = lower.substr(pos, j - pos);
        const int n = _wtoi(key.c_str() + 1);
        if (n >= 1 && n <= 24 && !Actions::ParseChord(key).empty()) return key;
    }
    return {};
}

std::vector<Shortcut> CollectShortcuts(const std::vector<std::pair<std::wstring, std::wstring>>& raw, size_t max) {
    std::vector<Shortcut> out;
    std::set<std::wstring> seen;
    for (const auto& [nameIn, accel] : raw) {
        std::wstring keys = FindChord(accel);
        if (keys.empty()) keys = FindChord(nameIn);
        if (keys.empty() || Actions::IsDestructive(L"keys:" + keys) || !seen.insert(keys).second) continue;
        // the name without the shortcut in it ("Bold (Ctrl+B)" -> "Bold")
        std::wstring name = nameIn;
        for (wchar_t stop : { L'(', L'\t' }) {
            const size_t cut = name.find(stop);
            if (cut != std::wstring::npos && cut > 0) name = name.substr(0, cut);
        }
        name = Util::TrimW(name);
        name.erase(std::remove(name.begin(), name.end(), L'&'), name.end());   // menu mnemonics
        if (name.empty() || name.size() > 60) continue;
        out.push_back({ name, keys });
        if (out.size() >= max) break;
    }
    return out;
}

std::wstring SystemPrompt() {
    return
        L"You design game-controller layouts for Wincast, a Windows launcher that lets an Xbox-style controller drive the PC.\n"
        L"Layers (what is held decides what the buttons do):\n"
        L"- point: nothing held. Fixed: RT = left click, LT = right click, left stick = pointer, right stick = scroll. "
        L"By default A = Enter/confirm, B = back/Escape, X = context menu, Y = ask Wincast's AI.\n"
        L"- go: LB held. Moving around: tabs, panels, pages, navigation.\n"
        L"- edit: RB held. Changing things: formatting, tools, editing commands.\n"
        L"- control: LB and RB held. Playback, view and app-wide toggles.\n"
        L"- paddle: the left back paddle held. Extra commands.\n"
        L"Buttons: a, b, x, y, dpad_up, dpad_down, dpad_left, dpad_right, lt, rt, l3, r3, view, menu. "
        L"Gestures: press (default), tap, hold (tap and hold only differ for one button).\n"
        L"Rules: use only shortcuts from the list given, or shortcuts you are sure this app has. Never anything that closes, "
        L"quits, deletes or discards (no Delete, Alt+F4, Ctrl+W, Ctrl+Q). Do not bind lt or rt in point. Keep A and B "
        L"meaning confirm and back in point unless this app's main action fits A better. Put the 4-8 most frequent tasks of "
        L"this app on face buttons and the D-pad; group related commands in one layer. Between 8 and 20 bindings.\n"
        L"Answer with JSON only, no other text: {\"title\": \"<app name>\", \"bindings\": [{\"layer\": \"point\", "
        L"\"button\": \"x\", \"when\": \"press\", \"action\": \"keys:ctrl+b\", \"why\": \"Bold\"}]}. "
        L"action is \"keys:\" followed by the combination in lower case with + between keys (ctrl, alt, shift, win, letters, "
        L"digits, f1-f24, enter, tab, space, up, down, left, right, home, end, pageup, pagedown, plus, minus).";
}

std::wstring UserPrompt(const std::wstring& app, const std::vector<Shortcut>& shortcuts) {
    std::wstring s = L"App: " + app + L"\n";
    if (shortcuts.empty()) {
        s += L"No shortcuts could be read from its window: use the shortcuts you are sure this app has.\n";
    } else {
        s += L"Shortcuts read from its window:\n";
        for (const auto& sc : shortcuts) s += L"- " + sc.name + L": " + sc.keys + L"\n";
    }
    s += L"Make the controller layout.";
    return s;
}

bool CheckBinding(const std::wstring& layerIn, const std::wstring& buttonIn, const std::wstring& whenIn, const std::wstring& actionIn,
                  Binding& out, std::wstring& why) {
    const std::wstring layer = Util::ToLowerW(Util::TrimW(layerIn)), button = Util::ToLowerW(Util::TrimW(buttonIn));
    const std::wstring when = Util::ToLowerW(Util::TrimW(whenIn));
    std::wstring action = Util::TrimW(actionIn);
    bool found = false;
    for (int l = 0; l < kLayerCount; ++l) {
        if (layer == LayerId(static_cast<Layer>(l))) { out.layer = static_cast<Layer>(l); found = true; }
    }
    if (!found || out.layer == Layer::Wheel) { why = L"unknown layer “" + layerIn + L"”"; return false; }
    out.button = ButtonFromId(button == L"up" ? L"dpad_up" : button == L"down" ? L"dpad_down" : button == L"left" ? L"dpad_left"
                              : button == L"right" ? L"dpad_right" : button);
    if (!out.button || out.button == Home || out.button == P1 || out.button == P2) { why = L"unknown button “" + buttonIn + L"”"; return false; }
    out.when = when == L"tap" ? When::Tap : when == L"hold" ? When::Hold : When::Press;
    // layer keys: only as a tap in the default layer (holding them opens their layer)
    if (out.button & LayerButtons()) {
        if (out.layer != Layer::Point) { why = L"a layer's own key"; return false; }
        out.when = When::Tap;
    }
    if (out.layer == Layer::Point && (out.button == LT || out.button == RT)) { why = L"LT / RT keep clicking"; return false; }
    if (out.layer == Layer::Control && (out.button == LB || out.button == RB)) { why = L"a layer's own key"; return false; }
    // the action: a catalog id or a key combination
    if (action.rfind(L"macro:", 0) == 0) { why = L"macros are made by you"; return false; }
    if (action.rfind(L"keys:", 0) == 0) {
        std::wstring chord = Util::ToLowerW(action.substr(5));
        chord.erase(std::remove(chord.begin(), chord.end(), L' '), chord.end());
        if (Actions::ParseChord(chord).empty()) { why = L"“" + action + L"” isn't a key combination"; return false; }
        action = L"keys:" + chord;
    } else if (!Actions::Find(action)) {
        // a bare combination is fine too
        std::wstring chord = Util::ToLowerW(action);
        chord.erase(std::remove(chord.begin(), chord.end(), L' '), chord.end());
        if (Actions::ParseChord(chord).empty()) { why = L"unknown action “" + actionIn + L"”"; return false; }
        action = L"keys:" + chord;
    }
    if (Actions::IsDestructive(action)) { why = L"it can close or delete things"; return false; }
    out.action = action;
    return true;
}

std::vector<Proposal> ParseReply(const std::wstring& reply, std::wstring& title, std::wstring& error) {
    std::vector<Proposal> out;
    const size_t a = reply.find(L'{'), b = reply.rfind(L'}');
    if (a == std::wstring::npos || b == std::wstring::npos || b <= a) { error = L"The AI didn't send a layout."; return out; }
    auto parsed = Util::JsonValue::parse(Util::ToUtf8(reply.substr(a, b - a + 1)));
    if (!parsed || !parsed->is_object() || !parsed->contains("bindings") || !(*parsed)["bindings"].is_array()) {
        error = L"The AI's answer wasn't a layout it could read.";
        return out;
    }
    if (parsed->contains("title") && (*parsed)["title"].is_string()) title = Util::ToWide((*parsed)["title"].as_string()).substr(0, 60);
    const auto& list = (*parsed)["bindings"];
    std::set<std::wstring> taken;
    auto str = [](const Util::JsonValue& o, const char* k) { return o.contains(k) && o[k].is_string() ? Util::ToWide(o[k].as_string()) : std::wstring(); };
    for (size_t i = 0; i < list.size() && out.size() < 24; ++i) {
        const auto& o = list[i];
        if (!o.is_object()) continue;
        Proposal p;
        std::wstring why;
        if (!CheckBinding(str(o, "layer"), str(o, "button"), str(o, "when"), str(o, "action"), p.binding, why)) continue;
        if (!taken.insert(BindingKey(p.binding)).second) continue;
        p.why = str(o, "why").substr(0, 80);
        out.push_back(std::move(p));
    }
    if (out.empty()) error = L"None of the AI's suggestions passed the controller's rules.";
    return out;
}

} // namespace Wincast::Engine::Pad::LayoutAi
