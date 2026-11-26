#pragma once

// Controller macros: a named list of steps (a key combination, text to type, any controller action, a pause) that a
// button runs as `macro:<id>`. Stored in config.json as "controller_macros". Parsing, validation and the step text
// are pure (unit-tested); running needs the input functions, passed in so the engine decides how each step is done.

#include <functional>
#include <string>
#include <vector>

namespace Wincast::Engine::Pad::Macros {

struct Step {
    enum class Kind { Keys, Text, Action, Wait };
    Kind kind = Kind::Keys;
    std::wstring value;   // Keys: "ctrl+s"; Text: what to type; Action: an action id ("snip", "wincast_ai")
    int ms = 0;           // Wait
};

struct Macro {
    std::wstring id;      // "m1", "m2"... (stable: bindings refer to it)
    std::wstring name;
    std::vector<Step> steps;
};

constexpr size_t kMaxSteps = 40;
constexpr int kMaxWaitMs = 5000;
constexpr size_t kMaxText = 500;

std::vector<Macro> Parse(const std::string& json);
std::string Serialize(const std::vector<Macro>& macros);

// "Keys Ctrl+S", "Type “hello”", "Wait 0.2 s", "Screenshot (snip)"
std::wstring StepText(const Step& step);
std::wstring Summary(const Macro& macro);   // "3 steps: Ctrl+S, wait, type…"

// Refuses what a button must never send (Delete, Alt+F4, Ctrl+W, shutting down...), unknown keys and actions,
// another macro (no loops), and over-long macros. `why` says what was wrong.
bool Validate(const Macro& macro, std::wstring& why);

// A new id not used by `macros`
std::wstring NewId(const std::vector<Macro>& macros);

const Macro* Find(const std::vector<Macro>& macros, const std::wstring& id);

// Runs the steps in order on the calling thread (it waits). Stops between steps when `cancelled` says so. Invalid
// steps are skipped, never sent.
struct Runner {
    std::function<void(const std::wstring& chord)> keys;
    std::function<void(const std::wstring& text)> type;
    std::function<void(const std::wstring& actionId)> action;
    std::function<bool()> cancelled;
};
void Run(const Macro& macro, const Runner& runner);

} // namespace Wincast::Engine::Pad::Macros
