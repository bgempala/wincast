#pragma once

// Drawing for the controller overlay: the connect card (with its animation), the hint panel, the wheel and toasts.
// Draws into any Direct2D render target in DIPs, so wincast_snap can render every screen to a PNG.
// The gamepad drawing is an original outline (no console maker's artwork).

#include "ui/Theme.h"
#include <dwrite.h>
#include <string>
#include <vector>

namespace Wincast::UI::PadVisuals {

// ---- Connect card ----
struct CardState {
    float t = 10.0f;            // seconds since it appeared (>= 1.4 = the animation is over)
    float fadeOut = 0.0f;       // 0 shown .. 1 gone (answered)
    float countdown = 1.0f;     // 1 .. 0 while the 12 s run out
    bool reducedMotion = false; // Windows' "Animation effects" off: no movement, only fades
    std::wstring chip;          // "Xbox-style controller · wired"
    int hover = -1;             // mouse over button 0 Yes, 1 Always, 2 Not now
};
constexpr float kCardW = 500.0f, kCardH = 184.0f, kCardMargin = 24.0f;   // the panel plus room for its shadow
D2D1_SIZE_F CardSize();
// Where the three buttons are (in card DIPs), for mouse hits
D2D1_RECT_F CardButton(int index);
void DrawCard(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const CardState& s);
bool CardAnimating(const CardState& s);

// ---- Hint panel: what each button does in the layer being held ----
struct HintItem {
    std::wstring button;   // "A", "◀", "RT"
    std::wstring label;    // "Paste"
};
D2D1_SIZE_F HintsSize(size_t items);
void DrawHints(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::wstring& title,
               const std::vector<HintItem>& items, float alpha);

// ---- Wheel: 4-12 slices, picked with the right stick, the mouse or the arrow keys ----
constexpr float kWheelSize = 380.0f;
// The square the wheel needs: bigger from 10 slices, so the labels still fit
inline float WheelSize(size_t slices) { return slices > 8 ? 460.0f : kWheelSize; }
// `centre`: the hint in the middle (empty = the controller's "Push the right stick" / "Let go of View")
void DrawWheel(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::vector<std::wstring>& labels, int selected,
               float alpha, const std::wstring& centre = L"");

// ---- Toast ----
D2D1_SIZE_F ToastSize(IDWriteFactory* dw, const std::wstring& text);
void DrawToast(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::wstring& text, float alpha);

// ---- Window switcher: big tiles, the chosen one highlighted ----
struct SwitcherItem {
    std::wstring title;            // the window's title
    std::wstring app;              // "chrome", "notepad"
    ID2D1Bitmap* icon = nullptr;   // the app's icon (made for the render target); null = a letter tile
};
constexpr float kSwitchTile = 112.0f, kSwitchGap = 12.0f;
constexpr size_t kSwitchVisible = 7;
D2D1_SIZE_F SwitcherSize(size_t items);
void DrawSwitcher(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::vector<SwitcherItem>& items,
                  int selected, float alpha);

// ---- The controller keyboard: eight groups around a circle, suggestions beside it ----
struct KeyboardView {
    std::wstring groups[8];             // four characters each (up, right, down, left)
    int selected = 0;
    bool shift = false, symbols = false;
    std::vector<std::wstring> suggestions;
    std::wstring word;                  // being typed
};
D2D1_SIZE_F KeyboardSize();
void DrawKeyboard(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const KeyboardView& view, float alpha);

// ---- The one-minute practice: one step at a time ----
D2D1_SIZE_F PracticeSize();
void DrawPractice(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, int step, int total, const std::wstring& text, float alpha);

// ---- Rings: around the control a hop landed on, and around the pointer on a big screen ----
constexpr float kRingPad = 10.0f;     // the ring's window is this much bigger than the control on each side
void DrawHopRing(ID2D1RenderTarget* rt, const ThemeColors& theme, D2D1_SIZE_F size, float alpha);
constexpr float kPointerRing = 64.0f;
void DrawPointerRing(ID2D1RenderTarget* rt, const ThemeColors& theme, float alpha);

// ---- The gamepad drawing on its own (Settings' button test): `lit` = Pad::Button bits to light up ----
void DrawGamepad(ID2D1RenderTarget* rt, const ThemeColors& theme, D2D1_RECT_F box, float draw, float fill, unsigned lit, float alpha);

// ---- The task card: the AI working while Wincast is hidden (background mode, stages 3-4) ----
// Working: the app, a picture of its window (once a second), what it's doing and the last steps; Take over · Stop.
// Waiting: a step needs the screen and the user is busy; the line fills while they stay still; Go now · Stop.
struct TaskCardView {
    bool waiting = false;
    std::wstring app;                    // "WhatsApp" ("" = no app window yet)
    std::wstring status;                 // "Thinking", "Clicked “Send”"
    std::vector<std::wstring> steps;     // the last few step lines ("✓ Opened WhatsApp")
    ID2D1Bitmap* picture = nullptr;      // the app's window (made for the render target); null = none yet
    bool hasPicture = false;             // a picture box is shown (an app is being worked in), even before the first one
    float wait = 0.0f;                   // waiting: 0 .. 1 of the pause reached
    int hover = -1;                      // the button under the mouse (0 Take over / Go now, 1 Stop)
};
constexpr float kTaskW = 320.0f;
D2D1_SIZE_F TaskCardSize(const TaskCardView& v);
D2D1_RECT_F TaskCardButton(const TaskCardView& v, int index);   // in card DIPs, for mouse hits
void DrawTaskCard(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const TaskCardView& v, float alpha);

// High contrast: the system's own colours instead of the theme
ThemeColors HighContrastTheme();
bool HighContrastOn();
bool ReducedMotion();

} // namespace Wincast::UI::PadVisuals
