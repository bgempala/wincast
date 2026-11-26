#pragma once

// Moving between buttons with the controller (hold LB, flick the right stick): the pointer jumps to the nearest
// button, link, tab or list item in that direction, the way a TV menu moves its focus. Desktop apps have no such
// thing, so the targets come from UI Automation (each control's rectangle) and the choice from a scoring rule like
// the W3C spatial-navigation proposal: distance along the direction, a heavy penalty for being off to the side,
// and a bonus for controls in line with the pointer.

#include <cstdint>
#include <functional>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::Pad::Hop {

struct Candidate {
    RECT rect = {};
    int order = 0;    // UI Automation tree order (ties go to the earlier one)
};

// The best candidate from `from` in `dir` (Pad::Up / Down / Left / Right), or -1. A control containing `from` is
// where the pointer already is and never chosen; tiny ones (< 6 px) and huge containers are ignored. Pure.
int Pick(const std::vector<Candidate>& candidates, POINT from, uint32_t dir, const RECT* window = nullptr);

// Looks for the next control on a worker thread (UI Automation can take a moment in big apps; the controller's
// reading thread never waits): collects the controls of `window` and of that app's open menus and popups (cached
// for 1.5 s), picks one, glides the pointer to its centre and calls `done` (on the worker thread) with the result.
void Request(HWND window, POINT from, uint32_t dir, std::function<void(bool found, RECT rect)> done);

// Ends the worker thread (Wincast is closing)
void Shutdown();

} // namespace Wincast::Engine::Pad::Hop
