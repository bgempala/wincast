#pragma once

// The wheel: a ring of 4-12 slices, each running one action (Actions ids). Two presets: the controller's (hold
// View, aim the right stick; per-app wheels live in the controller profiles) and the keyboard & mouse one (hold a
// shortcut, move the mouse or press arrows). Pure logic, unit-tested; the drawing is PadVisuals::DrawWheel.

#include "engine/PadProfiles.h"
#include <string>
#include <vector>

namespace Wincast::Engine::Wheel {

constexpr int kMinSlices = 4;
constexpr int kMaxSlices = 12;
static_assert(kMaxSlices <= Pad::kMaxWedges, "a controller profile stores every slice");

// The slice counts offered in Settings (4, 6, 8, 10, 12) and the nearest allowed one for any number
const std::vector<int>& SliceChoices();
int ClampSlices(int slices);

// Where slice `i` of `slices` sits, for Settings rows: compass names for 4 and 8 ("Up", "Down-left"), clock
// positions for the rest ("2 o'clock"); slice 0 is always at the top and they go clockwise
std::wstring SliceName(int index, int slices);

// The slice a direction points at. dx/dy in screen terms (y grows downward); -1 inside `deadRadius`.
int SliceAt(double dx, double dy, int slices, double deadRadius);
// The slice an arrow key moves to from `current` (-1 = none yet): Up/Down/Left/Right pick the slice nearest that
// direction first; then Left / Up go anticlockwise and Right / Down clockwise
int SliceForArrow(int current, int slices, int vk);

// The keyboard & mouse wheel's built-in slices (the controller's minus what needs a controller)
std::vector<std::wstring> DefaultDesktop();
// The keyboard & mouse wheel as configured: `saved` (empty = the defaults) sized to `slices`
std::vector<std::wstring> DesktopSlices(const std::vector<std::wstring>& saved, int slices);
// The controller's wheel for an app profile ("" = everywhere), `slices` long
std::vector<std::wstring> ControllerSlices(const Pad::Map& map, const std::wstring& appProfile, int slices);

// Copies between the presets. To the keyboard & mouse wheel, actions that need a controller are left empty and
// their titles go to `skipped`. To the controller, everything fits (the Everywhere profile is changed).
std::vector<std::wstring> CopyToDesktop(const std::vector<std::wstring>& controller, std::vector<std::wstring>& skipped);
void CopyToController(Pad::Map& map, const std::vector<std::wstring>& desktop);

} // namespace Wincast::Engine::Wheel
