#pragma once

// "Make a controller layout for this app": Wincast reads the app's keyboard shortcuts with UI Automation (menu
// accelerators, "Bold (Ctrl+B)" in tooltips), asks the user's AI to place the useful ones on buttons following the
// controller's layer rules, then checks every proposal before anything is saved. Everything here is pure (tested);
// reading the app and calling the AI happen in the main window.

#include "engine/PadProfiles.h"
#include <string>
#include <utility>
#include <vector>

namespace Wincast::Engine::Pad::LayoutAi {

struct Shortcut {
    std::wstring name;   // "Bold"
    std::wstring keys;   // "ctrl+b"
};

// The key combination in a piece of UI text ("Bold (Ctrl+B)", "Save\tCtrl+S", "Ctrl+Shift+N", "F5"), normalised
// to "ctrl+b"; empty when there is none (or it isn't one Wincast can press)
std::wstring FindChord(const std::wstring& text);

// (name, accelerator or other text) pairs read from the app -> unique shortcuts, without destructive ones
std::vector<Shortcut> CollectShortcuts(const std::vector<std::pair<std::wstring, std::wstring>>& raw, size_t max = 80);

std::wstring SystemPrompt();
std::wstring UserPrompt(const std::wstring& app, const std::vector<Shortcut>& shortcuts);

// One binding the AI proposed, checked
struct Proposal {
    Binding binding;
    std::wstring why;
    bool keep = true;
};

// Checks one binding against the controller's rules: a real layer, button and gesture; no layer key inside its own
// layer; RT / LT keep clicking and the sticks stay as they are in the default layer; a known action or a key
// combination that parses; nothing destructive, no macros. `why` explains a refusal.
bool CheckBinding(const std::wstring& layer, const std::wstring& button, const std::wstring& when, const std::wstring& action,
                  Binding& out, std::wstring& why);

// The AI's reply ({"title": ..., "bindings": [{"layer","button","when","action","why"}]}, possibly wrapped in text
// or a code fence) -> the proposals that pass CheckBinding (at most 24, one per button and gesture). `error` is set
// when nothing usable came back.
std::vector<Proposal> ParseReply(const std::wstring& reply, std::wstring& title, std::wstring& error);

} // namespace Wincast::Engine::Pad::LayoutAi
