#pragma once
// The welcome tour: a few animated pages that show what Wincast does before the first-run choices (and again from
// Settings > About, or by typing "tour"). The pages say the user's real shortcuts. Drawing is in RendererTour.cpp.

#include "Types.h"
#include <string>
#include <vector>

namespace Wincast::UI::Tour {

// What a page's stage shows (each is a small looping animation)
enum class Scene { Hello, Search, Ai, Writing, Clipboard, Wheel, Controller, Ready };

struct Page {
    Scene scene = Scene::Hello;
    std::wstring title;
    std::wstring body;
    std::wstring keys;    // the shortcut the page is about, drawn as keycaps ("Alt+Shift+W"); "" = none
};

// The pages, with the shortcuts from these settings. replay = opened from Settings (the last page says how to
// come back instead of leading into the first-run choices).
std::vector<Page> Pages(const AppConfig& cfg, bool replay);

// "ctrl+alt+space" -> "Ctrl+Alt+Space" (the wheel's chord is stored in Actions syntax)
std::wstring ChordTitle(const std::wstring& chord);

// How long one loop of a scene lasts, and the moment shown with reduced motion (everything in place)
double LoopSeconds(Scene scene);
double RestSeconds(Scene scene);

// Animation helpers: 0..1 progress of a step that starts at `start` and lasts `length` (eased), and the scene time
// inside its loop
float Phase(double t, double start, double length);
double LoopTime(double t, Scene scene);

} // namespace Wincast::UI::Tour
