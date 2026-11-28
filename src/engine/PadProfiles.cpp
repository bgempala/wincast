#include "engine/PadProfiles.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <atomic>

namespace Wincast::Engine::Pad {

namespace {

std::atomic<uint32_t> g_wheelButton{ View };   // held to show the wheel (Settings > Controller > Wheel button)

Binding Bind(Layer l, uint32_t b, When w, const wchar_t* a) { return Binding{ l, b, w, a }; }

std::vector<Profile> BuildDefaults() {
    using L = Layer;
    using W = When;
    std::vector<Profile> out;

    // Everywhere: the intent map. A = do it, B = back out, X = more, Y = ask Wincast. LB moves you around, RB
    // changes things, both together control the system. Nothing destructive.
    Profile g;
    g.id = L"global";
    g.title = L"Everywhere";
    g.bindings = {
        // Point (nothing held)
        Bind(L::Point, A, W::Press, L"enter"), Bind(L::Point, Pad::B, W::Press, L"escape"), Bind(L::Point, X, W::Press, L"context_menu"),
        Bind(L::Point, Y, W::Tap, L"wincast_ai"), Bind(L::Point, Y, W::Hold, L"wincast_dwim"),
        Bind(L::Point, Up, W::Press, L"up"), Bind(L::Point, Down, W::Press, L"down"), Bind(L::Point, Left, W::Press, L"left"), Bind(L::Point, Right, W::Press, L"right"),
        Bind(L::Point, RT, W::Press, L"mouse_left"), Bind(L::Point, LT, W::Tap, L"right_click"),   // on a tap, so LT can be held with other buttons safely
        Bind(L::Point, LB, W::Tap, L"tab_prev"), Bind(L::Point, RB, W::Tap, L"tab_next"),
        Bind(L::Point, View, W::Tap, L"task_view"), Bind(L::Point, Menu, W::Tap, L"wincast_open"),
        Bind(L::Point, L3, W::Tap, L"back"), Bind(L::Point, R3, W::Tap, L"voice_typing"), Bind(L::Point, R3, W::Hold, L"pad_keyboard"),
        // the back paddles (once set up in Settings): left = previous window on a tap, the Paddle layer when held;
        // right = voice typing on a tap, talk to Wincast's AI when held
        Bind(L::Point, P1, W::Tap, L"alt_tab_next"), Bind(L::Point, P2, W::Tap, L"voice_typing"), Bind(L::Point, P2, W::Hold, L"wincast_dwim"),
        // Paddle (hold the left paddle): quick system moves and a home for your macros
        Bind(L::Paddle, Left, W::Press, L"desktop_prev"), Bind(L::Paddle, Right, W::Press, L"desktop_next"),
        Bind(L::Paddle, Up, W::Press, L"task_view"), Bind(L::Paddle, Down, W::Press, L"desktop"),
        Bind(L::Paddle, A, W::Press, L"save"), Bind(L::Paddle, X, W::Press, L"find"), Bind(L::Paddle, Y, W::Press, L"new_tab"),
        Bind(L::Paddle, Pad::B, W::Press, L"back"), Bind(L::Paddle, RT, W::Press, L"zoom_in"), Bind(L::Paddle, LT, W::Press, L"zoom_out"),
        // Go (hold LB)
        Bind(L::Go, Left, W::Press, L"alt_tab_prev"), Bind(L::Go, Right, W::Press, L"alt_tab_next"),
        Bind(L::Go, Up, W::Press, L"task_view"), Bind(L::Go, Down, W::Press, L"desktop"),
        Bind(L::Go, RT, W::Press, L"desktop_next"), Bind(L::Go, LT, W::Press, L"desktop_prev"),
        Bind(L::Go, X, W::Press, L"new_tab"), Bind(L::Go, Y, W::Press, L"address_bar"), Bind(L::Go, A, W::Press, L"start"),
        Bind(L::Go, Pad::B, W::Press, L"back"),
        // Edit (hold RB)
        Bind(L::Edit, Y, W::Press, L"copy"), Bind(L::Edit, A, W::Press, L"paste"), Bind(L::Edit, X, W::Press, L"cut"), Bind(L::Edit, Pad::B, W::Press, L"undo"),
        Bind(L::Edit, Up, W::Press, L"redo"), Bind(L::Edit, Down, W::Press, L"select_all"),
        Bind(L::Edit, Left, W::Press, L"backspace"), Bind(L::Edit, Right, W::Press, L"space"),
        Bind(L::Edit, RT, W::Press, L"wincast_writing"), Bind(L::Edit, LT, W::Press, L"wincast_clipboard"),
        Bind(L::Edit, View, W::Press, L"snip"), Bind(L::Edit, Menu, W::Press, L"wincast_ocr"),
        // Control (hold LB + RB)
        Bind(L::Control, A, W::Press, L"play_pause"), Bind(L::Control, Left, W::Press, L"prev_track"), Bind(L::Control, Right, W::Press, L"next_track"),
        Bind(L::Control, Up, W::Press, L"volume_up"), Bind(L::Control, Down, W::Press, L"volume_down"), Bind(L::Control, Pad::B, W::Press, L"mute"),
        Bind(L::Control, Y, W::Press, L"lock"), Bind(L::Control, Menu, W::Press, L"quick_settings"),
        Bind(L::Control, RT, W::Press, L"brightness_up"), Bind(L::Control, LT, W::Press, L"brightness_down"),
    };
    const wchar_t* wedges[8] = { L"wincast_ai", L"snip", L"explorer", L"quick_settings", L"desktop", L"pad_keyboard", L"notifications", L"wincast_settings" };
    for (int i = 0; i < 8; ++i) g.wedges[i] = wedges[i];
    out.push_back(g);

    // DaVinci Resolve: an editing deck. The Go / Edit / Control layers and the pointer stay as everywhere.
    Profile r;
    r.id = L"resolve";
    r.title = L"DaVinci Resolve";
    r.exe = L"resolve";
    r.bindings = {
        Bind(L::Point, A, W::Press, L"keys:space"),           // play / stop
        Bind(L::Point, Pad::B, W::Press, L"undo"),
        Bind(L::Point, X, W::Press, L"keys:ctrl+b"),          // split the clip at the playhead (Razor)
        Bind(L::Point, Y, W::Press, L"keys:backspace"),       // ripple delete the selection
        Bind(L::Point, LB, W::Tap, L"keys:i"), Bind(L::Point, RB, W::Tap, L"keys:o"),   // mark in / out
        Bind(L::Point, Left, W::Press, L"left"), Bind(L::Point, Right, W::Press, L"right"),  // one frame
        Bind(L::Point, Up, W::Press, L"up"), Bind(L::Point, Down, W::Press, L"down"),        // previous / next edit
        Bind(L::Point, View, W::Tap, L"keys:m"),              // a marker at the playhead
        // RT / LT keep clicking (the pointer must work in Resolve); the right stick shuttles left / right and zooms
        // the timeline up / down
    };
    r.pointRight = StickRole::Shuttle;
    out.push_back(r);

    // Wincast in front: move, open, back, actions, ask the AI, pages
    Profile w;
    w.id = L"wincast";
    w.title = L"Wincast";
    w.exe = L"wincast";
    w.bindings = {
        Bind(L::Point, A, W::Press, L"keys:enter"), Bind(L::Point, Pad::B, W::Press, L"keys:esc"),
        Bind(L::Point, X, W::Press, L"keys:ctrl+k"), Bind(L::Point, Y, W::Press, L"keys:tab"),
        Bind(L::Point, Up, W::Press, L"up"), Bind(L::Point, Down, W::Press, L"down"), Bind(L::Point, Left, W::Press, L"left"), Bind(L::Point, Right, W::Press, L"right"),
        Bind(L::Point, LB, W::Tap, L"keys:ctrl+left"), Bind(L::Point, RB, W::Tap, L"keys:ctrl+right"),
        Bind(L::Point, LT, W::Press, L"page_up"), Bind(L::Point, RT, W::Press, L"page_down"),
    };
    w.pointLeft = StickRole::Arrows;
    out.push_back(w);

    // Web browsers: B goes back a page, LB + up searches the open tabs
    Profile br;
    br.id = L"browser";
    br.title = L"Web browsers";
    br.exe = L"chrome";
    br.moreExes = { L"msedge", L"firefox", L"brave", L"opera", L"vivaldi", L"arc", L"zen", L"librewolf" };
    br.bindings = {
        Bind(L::Point, Pad::B, W::Press, L"back"),
        Bind(L::Go, Up, W::Press, L"keys:ctrl+shift+a"),        // tab search
        Bind(L::Go, Down, W::Press, L"refresh"),
    };
    out.push_back(br);

    // File Explorer: B back, Y renames (hold Y still talks to the AI), LB + up = the folder above
    Profile ex;
    ex.id = L"explorer";
    ex.title = L"File Explorer";
    ex.exe = L"explorer";
    ex.bindings = {
        Bind(L::Point, Pad::B, W::Press, L"back"),
        Bind(L::Point, Y, W::Tap, L"keys:f2"), Bind(L::Point, Y, W::Hold, L"wincast_dwim"),
        Bind(L::Go, Up, W::Press, L"keys:alt+up"),
    };
    out.push_back(ex);

    // A video full screen (browser or player): the pad is a remote. Chosen by state, not by program.
    Profile md;
    md.id = L"media";
    md.title = L"Video full screen";
    md.bindings = {
        Bind(L::Point, A, W::Press, L"keys:space"),             // play / pause
        Bind(L::Point, Left, W::Press, L"left"), Bind(L::Point, Right, W::Press, L"right"),   // seek
        Bind(L::Point, Up, W::Press, L"up"), Bind(L::Point, Down, W::Press, L"down"),         // volume
        Bind(L::Point, LT, W::Press, L"keys:j"), Bind(L::Point, RT, W::Press, L"keys:l"),     // 10 s back / on
        Bind(L::Point, X, W::Press, L"keys:m"),                 // mute
        Bind(L::Point, Y, W::Tap, L"keys:f"), Bind(L::Point, Y, W::Hold, L"wincast_dwim"),     // full screen on / off
        Bind(L::Point, Pad::B, W::Press, L"keys:esc"),          // leave full screen
    };
    out.push_back(md);

    // PowerPoint presenting (its slide show window): next / previous like a clicker
    Profile ss;
    ss.id = L"slideshow";
    ss.title = L"Slide show";
    ss.bindings = {
        Bind(L::Point, A, W::Press, L"right"), Bind(L::Point, Right, W::Press, L"right"), Bind(L::Point, RT, W::Press, L"right"),
        Bind(L::Point, Left, W::Press, L"left"), Bind(L::Point, LT, W::Press, L"left"),
        Bind(L::Point, Pad::B, W::Press, L"keys:esc"),          // end the show
        Bind(L::Point, X, W::Press, L"keys:b"),                 // black screen
    };
    out.push_back(ss);

    // Calls: mute and camera on the Control layer (leaving a call is never on a button)
    Profile tm;
    tm.id = L"teams";
    tm.title = L"Microsoft Teams";
    tm.exe = L"ms-teams";
    tm.moreExes = { L"teams" };
    tm.bindings = { Bind(L::Control, Pad::B, W::Press, L"keys:ctrl+shift+m"), Bind(L::Control, X, W::Press, L"keys:ctrl+shift+o") };
    out.push_back(tm);
    Profile zm;
    zm.id = L"zoom";
    zm.title = L"Zoom";
    zm.exe = L"zoom";
    zm.bindings = { Bind(L::Control, Pad::B, W::Press, L"keys:alt+a"), Bind(L::Control, X, W::Press, L"keys:alt+v") };
    out.push_back(zm);

    // Blender: the right stick orbits the view (middle-drag); in Edit (hold RB) it pans
    Profile bl;
    bl.id = L"blender";
    bl.title = L"Blender";
    bl.exe = L"blender";
    bl.pointRight = StickRole::MiddleDrag;
    bl.editRight = StickRole::PanDrag;
    out.push_back(bl);
    return out;
}

// The basic map, used unless Starter layouts is on: the pad is a mouse with a few moves that need no learning.
// A clicks, the triggers click, B backs out, the D-pad is arrows; LB switches apps, RB copies and pastes,
// LB + RB is sound. No app profiles (only Wincast's own window), so every app gets the same buttons.
std::vector<Profile> BuildBasic() {
    using L = Layer;
    using W = When;
    std::vector<Profile> out;
    Profile g;
    g.id = L"global";
    g.title = L"Everywhere";
    g.bindings = {
        Bind(L::Point, A, W::Press, L"mouse_left"), Bind(L::Point, Pad::B, W::Press, L"escape"), Bind(L::Point, X, W::Tap, L"right_click"),
        Bind(L::Point, Y, W::Tap, L"wincast_open"),
        Bind(L::Point, Up, W::Press, L"up"), Bind(L::Point, Down, W::Press, L"down"), Bind(L::Point, Left, W::Press, L"left"), Bind(L::Point, Right, W::Press, L"right"),
        Bind(L::Point, RT, W::Press, L"mouse_left"), Bind(L::Point, LT, W::Tap, L"right_click"),
        Bind(L::Point, View, W::Tap, L"task_view"), Bind(L::Point, Menu, W::Tap, L"wincast_open"),
        Bind(L::Point, R3, W::Tap, L"voice_typing"), Bind(L::Point, R3, W::Hold, L"pad_keyboard"),
        // Go (hold LB): switch apps
        Bind(L::Go, Left, W::Press, L"alt_tab_prev"), Bind(L::Go, Right, W::Press, L"alt_tab_next"),
        Bind(L::Go, Up, W::Press, L"task_view"), Bind(L::Go, Down, W::Press, L"desktop"),
        // Edit (hold RB): the four everyone knows
        Bind(L::Edit, Y, W::Press, L"copy"), Bind(L::Edit, A, W::Press, L"paste"), Bind(L::Edit, X, W::Press, L"cut"), Bind(L::Edit, Pad::B, W::Press, L"undo"),
        // Control (hold LB + RB): sound
        Bind(L::Control, A, W::Press, L"play_pause"), Bind(L::Control, Up, W::Press, L"volume_up"), Bind(L::Control, Down, W::Press, L"volume_down"),
        Bind(L::Control, Left, W::Press, L"prev_track"), Bind(L::Control, Right, W::Press, L"next_track"), Bind(L::Control, Pad::B, W::Press, L"mute"),
    };
    const auto& starter = DefaultProfiles();
    for (int i = 0; i < kMaxWedges; ++i) g.wedges[i] = starter[0].wedges[i];
    out.push_back(g);
    for (const auto& p : starter) if (p.id == L"wincast") out.push_back(p);   // Wincast's own window keeps its keys
    return out;
}

const uint32_t kButtonOrder[] = { A, Pad::B, X, Y, Up, Down, Left, Right, LB, RB, LT, RT, View, Menu, L3, R3, P1, P2 };

} // namespace

const wchar_t* LayerId(Layer layer) {
    switch (layer) {
        case Layer::Go: return L"go";
        case Layer::Edit: return L"edit";
        case Layer::Control: return L"control";
        case Layer::Wheel: return L"wheel";
        case Layer::Paddle: return L"paddle";
        default: return L"point";
    }
}

const wchar_t* LayerTitle(Layer layer) {
    switch (layer) {
        case Layer::Go: return L"Go (hold LB)";
        case Layer::Edit: return L"Edit (hold RB)";
        case Layer::Control: return L"Control (hold LB + RB)";
        case Layer::Wheel:
            return g_wheelButton == L3 ? L"Wheel (hold L3)" : g_wheelButton == R3 ? L"Wheel (hold R3)"
                 : g_wheelButton == P2 ? L"Wheel (hold the right paddle)" : L"Wheel (hold View)";
        case Layer::Paddle: return L"Paddle (hold the left paddle)";
        default: return L"Point";
    }
}

void SetWheelButton(uint32_t button) {
    g_wheelButton = (button == L3 || button == R3 || button == P2) ? button : View;
}

uint32_t WheelButton() { return g_wheelButton; }

uint32_t WheelButtonFromId(const std::wstring& id) {
    if (id == L"l3") return L3;
    if (id == L"r3") return R3;
    if (id == L"p2") return P2;
    return View;
}

uint32_t LayerButtons() { return kFixedLayerButtons | g_wheelButton; }

Layer LayerFor(uint32_t held) {
    if (held & P1) return Layer::Paddle;   // the paddle is the outermost key: whatever else is held, it wins
    const bool lb = held & LB, rb = held & RB;
    if (lb && rb) return Layer::Control;
    if (lb) return Layer::Go;
    if (rb) return Layer::Edit;
    if (held & g_wheelButton) return Layer::Wheel;
    return Layer::Point;
}

const wchar_t* WhenId(When when) {
    return when == When::Tap ? L"tap" : when == When::Hold ? L"hold" : L"press";
}

const std::vector<Profile>& DefaultProfiles() {
    static const std::vector<Profile> profiles = BuildDefaults();
    return profiles;
}

const Profile* ProfileForApp(const std::vector<Profile>& profiles, const std::wstring& exe) {
    if (exe.empty()) return nullptr;
    for (const auto& p : profiles) {
        if (!p.exe.empty() && p.exe == exe) return &p;
        for (const auto& more : p.moreExes) if (more == exe) return &p;
    }
    return nullptr;
}

bool IsFullScreenWindow(const ScreenRect& w, const ScreenRect& m, bool maximized, bool caption) {
    if (maximized || caption) return false;
    if (m.right <= m.left || m.bottom <= m.top) return false;
    return w.left == m.left && w.top == m.top && w.right == m.right && w.bottom == m.bottom;
}

std::wstring BindingKey(const Binding& b) {
    return std::wstring(LayerId(b.layer)) + L"." + ButtonId(b.button) + L"." + WhenId(b.when);
}

namespace {
bool ParseBindingKey(const std::wstring& key, Binding& out) {
    const size_t a = key.find(L'.'), c = key.rfind(L'.');
    if (a == std::wstring::npos || c == std::wstring::npos || a == c) return false;
    const std::wstring layer = key.substr(0, a), button = key.substr(a + 1, c - a - 1), when = key.substr(c + 1);
    bool found = false;
    for (int l = 0; l < kLayerCount; ++l) if (layer == LayerId(static_cast<Layer>(l))) { out.layer = static_cast<Layer>(l); found = true; }
    if (!found) return false;
    out.button = ButtonFromId(button);
    if (!out.button) return false;
    if (when == L"press") out.when = When::Press;
    else if (when == L"tap") out.when = When::Tap;
    else if (when == L"hold") out.when = When::Hold;
    else return false;
    return true;
}
} // namespace

std::vector<Profile> ParseCustomProfiles(const std::string& json) {
    std::vector<Profile> out;
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed || !parsed->is_array()) return out;
    for (size_t i = 0; i < parsed->size() && out.size() < 40; ++i) {
        const auto& o = (*parsed)[i];
        if (!o.is_object() || !o.contains("exe") || !o["exe"].is_string()) continue;
        Profile p;
        p.custom = true;
        p.exe = Util::ToLowerW(Util::ToWide(o["exe"].as_string()));
        if (p.exe.empty() || p.exe.size() > 60) continue;
        p.id = o.contains("id") && o["id"].is_string() ? Util::ToWide(o["id"].as_string()) : L"app:" + p.exe;
        if (p.id.rfind(L"app:", 0) != 0) p.id = L"app:" + p.exe;   // never shadows a built-in id
        p.title = o.contains("title") && o["title"].is_string() ? Util::ToWide(o["title"].as_string()).substr(0, 60) : p.exe;
        auto stick = [&](const char* key, StickRole& role) {
            if (o.contains(key) && o[key].is_string()) role = StickRoleFromId(Util::ToWide(o[key].as_string()), role);
        };
        stick("left_stick", p.pointLeft);
        stick("right_stick", p.pointRight);
        stick("edit_right_stick", p.editRight);
        if (o.contains("bindings") && o["bindings"].is_object()) {
            for (const auto& [key, value] : o["bindings"].as_object()) {
                if (!value.is_string()) continue;
                Binding b;
                if (!ParseBindingKey(Util::ToWide(key), b)) continue;
                b.action = Util::ToWide(value.as_string()).substr(0, 120);
                p.bindings.push_back(std::move(b));
                if (p.bindings.size() >= 80) break;
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::string SerializeCustomProfiles(const std::vector<Profile>& profiles) {
    Util::JsonValue::ArrayType arr;
    for (const auto& p : profiles) {
        if (!p.custom) continue;
        Util::JsonValue::ObjectType o;
        o["id"] = Util::ToUtf8(p.id);
        o["title"] = Util::ToUtf8(p.title);
        o["exe"] = Util::ToUtf8(p.exe);
        Util::JsonValue::ObjectType binds;
        for (const auto& b : p.bindings) binds[Util::ToUtf8(BindingKey(b))] = Util::ToUtf8(b.action);
        o["bindings"] = binds;
        // only sticks that differ from the usual (pointer, scroll, select)
        if (p.pointLeft != StickRole::Pointer) o["left_stick"] = Util::ToUtf8(StickRoleId(p.pointLeft));
        if (p.pointRight != StickRole::Scroll) o["right_stick"] = Util::ToUtf8(StickRoleId(p.pointRight));
        if (p.editRight != StickRole::Select) o["edit_right_stick"] = Util::ToUtf8(StickRoleId(p.editRight));
        arr.emplace_back(o);
    }
    return Util::JsonValue(arr).serialize(false);
}

std::wstring OverrideKey(const std::wstring& profile, Layer layer, uint32_t button, When when) {
    return profile + L"/" + LayerId(layer) + L"." + ButtonId(button) + L"." + WhenId(when);
}

std::wstring WedgeKey(const std::wstring& profile, int wedge) {
    return profile + L"/wheel." + std::to_wstring(wedge);
}

Overrides ParseOverrides(const std::string& json) {
    Overrides out;
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed || !parsed->is_object()) return out;
    for (const auto& [key, value] : parsed->as_object()) {
        if (!value.is_string() || key.size() > 80) continue;
        std::wstring action = Util::ToWide(value.as_string());
        if (action.size() > 120) continue;
        out[Util::ToWide(key)] = action;
    }
    return out;
}

std::string SerializeOverrides(const Overrides& overrides) {
    Util::JsonValue::ObjectType obj;
    for (const auto& [key, action] : overrides) obj[Util::ToUtf8(key)] = Util::ToUtf8(action);
    return Util::JsonValue(obj).serialize(false);
}

Map::Map() : m_profiles(DefaultProfiles()) {}

const std::vector<Profile>& BasicProfiles() {
    static const std::vector<Profile> profiles = BuildBasic();
    return profiles;
}

void Map::Configure(const std::vector<Profile>& custom, const MapChoice& choice) {
    m_profiles = custom;
    for (auto& p : m_profiles) p.custom = true;
    m_profiles.push_back(choice.full ? DefaultProfiles().front() : BasicProfiles().front());
    for (const auto& p : DefaultProfiles()) {
        if (p.id == L"wincast" || (p.id == L"media" && choice.videoRemote) || (p.id == L"slideshow" && choice.slideClicker))
            m_profiles.push_back(p);
    }
}

const Profile* SuggestedFor(const std::wstring& exe) {
    if (exe.empty()) return nullptr;
    for (const auto& p : DefaultProfiles()) {
        if (p.id == L"global" || p.id == L"wincast" || p.exe.empty()) continue;
        if (p.exe == exe) return &p;
        for (const auto& more : p.moreExes) if (more == exe) return &p;
    }
    return nullptr;
}

namespace {
struct StickName { StickRole role; const wchar_t* id; };
const StickName kStickNames[] = {
    { StickRole::None, L"none" }, { StickRole::Pointer, L"pointer" }, { StickRole::Scroll, L"scroll" }, { StickRole::Arrows, L"arrows" },
    { StickRole::Select, L"select" }, { StickRole::Shuttle, L"shuttle" }, { StickRole::Volume, L"volume" }, { StickRole::Brightness, L"brightness" },
    { StickRole::WindowThrow, L"window_throw" }, { StickRole::Hop, L"hop" }, { StickRole::MiddleDrag, L"middle_drag" }, { StickRole::PanDrag, L"pan_drag" },
};
} // namespace

const wchar_t* StickRoleId(StickRole role) {
    for (const auto& s : kStickNames) if (s.role == role) return s.id;
    return L"none";
}

StickRole StickRoleFromId(const std::wstring& id, StickRole fallback) {
    for (const auto& s : kStickNames) if (id == s.id) return s.role;
    return fallback;
}

void Map::SetCustomProfiles(const std::vector<Profile>& custom, bool starter) {
    m_profiles = custom;
    for (auto& p : m_profiles) p.custom = true;
    const auto& defaults = starter ? DefaultProfiles() : BasicProfiles();
    m_profiles.insert(m_profiles.end(), defaults.begin(), defaults.end());
}

const Profile* Map::Find(const std::wstring& id) const {
    for (const auto& p : m_profiles) if (p.id == id) return &p;
    return nullptr;
}

std::wstring Map::Lookup(const std::wstring& profile, Layer layer, uint32_t button, When when, bool& found) const {
    found = false;
    if (auto it = m_overrides.find(OverrideKey(profile, layer, button, when)); it != m_overrides.end()) {
        found = true;
        return it->second;
    }
    if (const Profile* p = Find(profile)) {
        for (const auto& b : p->bindings) {
            if (b.layer == layer && b.button == button && b.when == when) { found = true; return b.action; }
        }
    }
    return {};
}

bool Map::ProfileTouches(const std::wstring& profile, Layer layer, uint32_t button) const {
    for (When w : { When::Press, When::Tap, When::Hold }) {
        bool found = false;
        std::wstring a = Lookup(profile, layer, button, w, found);
        if (found && (!a.empty() || m_overrides.count(OverrideKey(profile, layer, button, w)))) return true;
    }
    return false;
}

std::wstring Map::Action(const std::wstring& appProfile, Layer layer, uint32_t button, When when) const {
    bool found = false;
    if (!appProfile.empty() && appProfile != L"global" && ProfileTouches(appProfile, layer, button)) {
        return Lookup(appProfile, layer, button, when, found);
    }
    return Lookup(L"global", layer, button, when, found);
}

bool Map::HasTapOrHold(const std::wstring& appProfile, Layer layer, uint32_t button) const {
    return !Action(appProfile, layer, button, When::Tap).empty() || !Action(appProfile, layer, button, When::Hold).empty();
}

std::wstring Map::Wedge(const std::wstring& appProfile, int wedge) const {
    if (wedge < 0 || wedge >= kMaxWedges) return {};
    for (const std::wstring& id : { appProfile, std::wstring(L"global") }) {
        if (id.empty()) continue;
        if (auto it = m_overrides.find(WedgeKey(id, wedge)); it != m_overrides.end()) return it->second;
        if (const Profile* p = Find(id); p && !p->wedges[wedge].empty()) return p->wedges[wedge];
    }
    return {};
}

StickRole Map::LeftStick(const std::wstring& appProfile, Layer layer) const {
    const Profile* p = Find(appProfile);
    switch (layer) {
        case Layer::Point: return p ? p->pointLeft : StickRole::Pointer;
        case Layer::Go: return StickRole::WindowThrow;
        case Layer::Control: return StickRole::Brightness;
        case Layer::Wheel: return StickRole::None;
        default: return StickRole::Pointer;
    }
}

StickRole Map::RightStick(const std::wstring& appProfile, Layer layer) const {
    const Profile* p = Find(appProfile);
    switch (layer) {
        case Layer::Point: return p ? p->pointRight : StickRole::Scroll;
        case Layer::Go: return StickRole::Hop;   // flick: jump to the next button that way
        case Layer::Edit: return p ? p->editRight : StickRole::Select;
        case Layer::Control: return StickRole::Volume;
        case Layer::Wheel: return StickRole::None;   // picks a wedge
        default: return StickRole::Scroll;
    }
}

std::vector<Binding> Map::Effective(const std::wstring& appProfile, Layer layer) const {
    std::vector<Binding> out;
    for (uint32_t button : kButtonOrder) {
        for (When w : { When::Press, When::Tap, When::Hold }) {
            std::wstring a = Action(appProfile, layer, button, w);
            if (!a.empty()) out.push_back({ layer, button, w, a });
        }
    }
    return out;
}

std::vector<Binding> Map::EditableRows(const std::wstring& profile, Layer layer) const {
    std::vector<Binding> out;
    for (uint32_t button : kButtonOrder) {
        // the layer's own keys can't do anything inside it (they're being held to get there)
        if (layer == Layer::Go && button == LB) continue;
        if (layer == Layer::Edit && button == RB) continue;
        if (layer == Layer::Control && (button == LB || button == RB)) continue;
        if (layer == Layer::Wheel) continue;   // the Wheel is edited wedge by wedge
        if (button == P1 && layer != Layer::Point) continue;   // the Paddle layer's own key
        if (layer != Layer::Point && (button == LB || button == RB)) continue;
        if (layer == Layer::Point && profile != L"global" && (button == View || button == Menu || button == L3 || button == R3)) {
            bool f = false;
            if (Lookup(profile, layer, button, When::Press, f).empty() && Lookup(profile, layer, button, When::Tap, f).empty()) continue;
        }
        bool any = false;
        for (When w : { When::Press, When::Tap, When::Hold }) {
            bool found = false;
            std::wstring a = Lookup(profile, layer, button, w, found);
            if (found && (!a.empty() || m_overrides.count(OverrideKey(profile, layer, button, w)))) {
                out.push_back({ layer, button, w, a });
                any = true;
            }
        }
        if (!any) {
            const When w = (layer == Layer::Point && (LayerButtons() & button)) || button == Menu || button == L3 || button == R3 || button == P2 ? When::Tap : When::Press;
            out.push_back({ layer, button, w, L"" });
        }
    }
    return out;
}

void Map::Set(const std::wstring& profile, Layer layer, uint32_t button, When when, const std::wstring& action) {
    const std::wstring key = OverrideKey(profile, layer, button, when);
    m_overrides.erase(key);
    bool found = false;
    const std::wstring def = Lookup(profile, layer, button, when, found);
    if (def != action || (!found && !action.empty())) m_overrides[key] = action;
}

void Map::SetWedge(const std::wstring& profile, int wedge, const std::wstring& action) {
    if (wedge < 0 || wedge >= kMaxWedges) return;
    const std::wstring key = WedgeKey(profile, wedge);
    m_overrides.erase(key);
    const Profile* p = Find(profile);
    if (!p || p->wedges[wedge] != action) m_overrides[key] = action;
}

} // namespace Wincast::Engine::Pad
