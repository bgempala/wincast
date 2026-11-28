#pragma once

// What every controller button does: layers (Point, Go = hold LB, Edit = hold RB, Control = LB + RB, Wheel = hold
// View), the default intent map, app profiles (DaVinci Resolve, Wincast itself) and the user's changes on top.
// Pure logic: unit-tested. Only the user's changes are saved, so later improvements to the defaults still arrive.

#include "engine/PadInput.h"
#include <map>
#include <string>
#include <vector>

namespace Wincast::Engine::Pad {

enum class Layer { Point = 0, Go, Edit, Control, Wheel, Paddle };
constexpr int kLayerCount = 6;
constexpr int kMaxWedges = 12;   // the most slices a wheel can have (Settings offers 4-12)
const wchar_t* LayerId(Layer layer);      // "point", "go"...
const wchar_t* LayerTitle(Layer layer);   // "Point", "Go (hold LB)"...
// Which layer the held buttons select: LB + RB = Control, LB = Go, RB = Edit, the wheel key = Wheel, else Point
Layer LayerFor(uint32_t held);
// The button held to show the wheel (Settings > Controller > Wheel): View (default), L3, R3 or the right paddle.
// Process-wide, set from the settings; LayerFor and LayerButtons follow it.
void SetWheelButton(uint32_t button);
uint32_t WheelButton();
uint32_t WheelButtonFromId(const std::wstring& id);   // "view", "l3", "r3", "p2"; anything else = View
// LB, RB, the left paddle and the wheel key pick layers; they can still have tap actions of their own in Point
constexpr uint32_t kFixedLayerButtons = LB | RB | P1;
uint32_t LayerButtons();

enum class When { Press = 0, Tap, Hold };
const wchar_t* WhenId(When when);         // "press", "tap", "hold"

enum class StickRole { None, Pointer, Scroll, Arrows, Select, Shuttle, Volume, Brightness, WindowThrow, Hop, MiddleDrag, PanDrag };

struct Binding {
    Layer layer = Layer::Point;
    uint32_t button = 0;
    When when = When::Press;
    std::wstring action;      // an Actions id ("copy", "keys:ctrl+b"), "" = nothing
};

struct Profile {
    std::wstring id;          // "global", "resolve", "wincast", "app:chrome" (made by AI / the user)
    std::wstring title;       // "Everywhere", "DaVinci Resolve", "Wincast"
    std::wstring exe;         // lower-case program name without ".exe" ("resolve"); empty = everywhere / by state
    std::vector<std::wstring> moreExes;   // other programs it applies to (the browsers)
    std::vector<Binding> bindings;
    std::wstring wedges[kMaxWedges];   // the Wheel: wedge 0 = up, then clockwise (the first 8 are the defaults)
    // what the sticks do here (Point layer; and the right stick in Edit)
    StickRole pointLeft = StickRole::Pointer;
    StickRole pointRight = StickRole::Scroll;
    StickRole editRight = StickRole::Select;
    bool custom = false;      // stored in config.json ("controller_profiles"), not built in
};

// Custom profiles (made by Wincast's AI from an app's shortcuts, or by the user):
// [{"id":"app:chrome","title":"Chrome","exe":"chrome","bindings":{"point.a.press":"keys:ctrl+t",...}}]
std::vector<Profile> ParseCustomProfiles(const std::string& json);
std::string SerializeCustomProfiles(const std::vector<Profile>& profiles);
// A profile key for a binding inside a custom profile ("point.a.press")
std::wstring BindingKey(const Binding& b);

const std::vector<Profile>& DefaultProfiles();
// Which built-in profiles are in effect besides the apps the user added: the full or the basic map, and the two
// chosen by what is on screen rather than by program (both off unless turned on in Settings > Controller)
struct MapChoice {
    bool full = false;          // the full intent map; else the basic one
    bool videoRemote = false;   // "media": a full-screen video makes the buttons a remote
    bool slideClicker = false;  // "slideshow": a PowerPoint slide show makes them a clicker
};
// The buttons Wincast suggests for an app (Resolve, browsers, Explorer, Teams, Zoom, Blender): nullptr when it has
// none. They never apply by themselves; Settings copies them into the user's own profile for that app on request.
const Profile* SuggestedFor(const std::wstring& exe);
// A stick's role as saved in a custom profile ("middle_drag") and back (unknown -> fallback)
const wchar_t* StickRoleId(StickRole role);
StickRole StickRoleFromId(const std::wstring& id, StickRole fallback);
// The basic map (the default): the pad as a mouse, LB switches apps, RB copy / paste, LB + RB sound; no app profiles
const std::vector<Profile>& BasicProfiles();
// The profile for the program in front ("resolve", "wincast"): nullptr when it has none (only the global one applies)
const Profile* ProfileForApp(const std::vector<Profile>& profiles, const std::wstring& exe);

// A window shown full screen (a video in a browser or a player): its rectangle is exactly its monitor's, it has no
// caption and it isn't maximized. A maximized window never counts: it overhangs the monitor by its invisible borders,
// and with an auto-hiding taskbar it covers the whole screen without being a video.
struct ScreenRect { long left = 0, top = 0, right = 0, bottom = 0; };
bool IsFullScreenWindow(const ScreenRect& window, const ScreenRect& monitor, bool maximized, bool caption);

// The user's changes: "<profile>/<layer>.<button>.<when>" -> action ("" = explicitly nothing), "<profile>/wheel.<n>"
using Overrides = std::map<std::wstring, std::wstring>;
std::wstring OverrideKey(const std::wstring& profile, Layer layer, uint32_t button, When when);
std::wstring WedgeKey(const std::wstring& profile, int wedge);
Overrides ParseOverrides(const std::string& json);
std::string SerializeOverrides(const Overrides& overrides);

// Resolves what a button does. The app profile wins: if it binds the button in that layer at all (or the user
// did), the global bindings for that button there are ignored. Returns "" when nothing is bound.
class Map {
public:
    Map();
    // Custom profiles come first, so an AI-made profile for an app wins over a built-in one for it.
    // starter = the full intent map with app profiles (Settings > Controller > Starter layouts); otherwise the basic
    // map (BasicProfiles). A Map made without this call uses the full map.
    void SetCustomProfiles(const std::vector<Profile>& custom, bool starter = true);
    // What Wincast runs with: the user's app profiles, the map they chose, Wincast's own window, and the screen-state
    // profiles they turned on. No built-in app profile applies unless the user added that app.
    void Configure(const std::vector<Profile>& custom, const MapChoice& choice);
    const std::vector<Profile>& Profiles() const { return m_profiles; }
    const Profile* FindProfile(const std::wstring& id) const { return Find(id); }
    void SetOverrides(Overrides overrides) { m_overrides = std::move(overrides); }
    const Overrides& GetOverrides() const { return m_overrides; }

    std::wstring Action(const std::wstring& appProfile, Layer layer, uint32_t button, When when) const;
    // Does the button have tap / hold actions there (then a press waits to see which it is)?
    bool HasTapOrHold(const std::wstring& appProfile, Layer layer, uint32_t button) const;
    std::wstring Wedge(const std::wstring& appProfile, int wedge) const;
    StickRole LeftStick(const std::wstring& appProfile, Layer layer) const;
    StickRole RightStick(const std::wstring& appProfile, Layer layer) const;

    // For the hint panel and Settings: every binding in effect in that layer, in button order
    std::vector<Binding> Effective(const std::wstring& appProfile, Layer layer) const;
    // Settings rows for one profile and layer: each button's bound triggers, or one "press" row when unbound
    std::vector<Binding> EditableRows(const std::wstring& profile, Layer layer) const;

    void Set(const std::wstring& profile, Layer layer, uint32_t button, When when, const std::wstring& action);
    void SetWedge(const std::wstring& profile, int wedge, const std::wstring& action);
    void ResetAll() { m_overrides.clear(); }

private:
    const Profile* Find(const std::wstring& id) const;
    // the profile's own binding (with the user's change applied); found = the profile says something about it
    std::wstring Lookup(const std::wstring& profile, Layer layer, uint32_t button, When when, bool& found) const;
    bool ProfileTouches(const std::wstring& profile, Layer layer, uint32_t button) const;

    std::vector<Profile> m_profiles;
    Overrides m_overrides;
};

} // namespace Wincast::Engine::Pad
