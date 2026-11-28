#pragma once

// The controller overlay: one small topmost window that never takes the focus (WS_EX_NOACTIVATE), drawn with
// per-pixel transparency. It shows the connect card, the hint panel, the wheel or a toast (the most important one
// that is up). Created when first needed, destroyed when nothing is showing. UI thread only.

#include "ui/PadVisuals.h"
#include <array>
#include <windows.h>
#include <string>
#include <vector>

namespace Wincast::UI::PadOverlay {

void SetTheme(const ThemeColors& theme);

void ShowCard(const std::wstring& chip);
void HideCard(bool accepted);
bool CardShowing();

void ShowToast(const std::wstring& text);

void ShowHints(const std::wstring& title, const std::vector<PadVisuals::HintItem>& items);
void HideHints();

// The wheel (4-12 labels, slice 0 at the top). `centre` replaces the controller's hint in the middle; `anchor`
// (screen pixels) centres it there and keeps it there while the pointer moves (the keyboard & mouse wheel),
// otherwise it sits in the middle of the screen under the pointer.
void ShowWheel(const std::vector<std::wstring>& labels, int selected, const std::wstring& centre = L"", const POINT* anchor = nullptr);
void HideWheel();
bool WheelShowing();

// The window switcher (hold LB, D-pad left / right): one tile per window; icons may be null
struct SwitcherEntry { std::wstring title; std::wstring app; HICON icon = nullptr; };
void ShowSwitcher(const std::vector<SwitcherEntry>& entries, int selected);
void SetSwitcherSelection(int selected);
void HideSwitcher();

// The controller keyboard (bottom of the screen); HideKeyboard when it closes
void ShowKeyboard(const PadVisuals::KeyboardView& view);
void HideKeyboard();

// The one-minute practice card (step 0-based); HidePractice when it's over
void ShowPractice(int step, int total, const std::wstring& text);
void HidePractice();

// A ring around the control a hop landed on (screen pixels); fades out by itself
void ShowHopRing(const RECT& screenRect);
// The ring around the pointer on a big screen, shown while the controller moves the pointer
void SetPointerRing(bool enabled);

// Big-screen mode: Settings' choice, or (Auto) a monitor of 40 inches or more under the pointer
bool BigScreen();

void Destroy();

} // namespace Wincast::UI::PadOverlay
