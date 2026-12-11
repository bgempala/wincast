#pragma once

// "Make a controller layout for this app": Wincast gathers the app's keyboard shortcuts (engine/AppKnowledge.h: its
// settings file, menus, Wincast's list and what its window shows), asks the user's AI to place the useful ones on
// buttons following the controller's layer rules, then checks every proposal before anything is saved. Everything here
// is pure (tested); reading the app and calling the AI happen in the main window.

#include "engine/PadProfiles.h"
#include <string>
#include <utility>
#include <vector>

namespace Wincast::Engine::Pad::LayoutAi {

// The key combination in a piece of UI text ("Bold (Ctrl+B)", "Save\tCtrl+S", "Ctrl+Shift+N", "F5"), normalised
// to "ctrl+b"; empty when there is none (or it isn't one Wincast can press)
std::wstring FindChord(const std::wstring& text);

std::wstring SystemPrompt();
// `shortcuts`: AppKnowledge::ForPrompt lines; `source`: where they came from ("its menus and Wincast's list")
std::wstring UserPrompt(const std::wstring& app, const std::wstring& shortcuts, const std::wstring& source);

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
