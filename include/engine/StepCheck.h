#pragma once

#include <cstdint>
#include <string>
#include <vector>

// What a step inside an app really did, told apart from what it sent. Before and after each click, typing or key press
// Wincast notes the window in front, the focused control (and its text, when the app shows it) and a tiny grey picture
// of the work window; comparing the two says what changed. The task's steps and their outcomes then decide what the
// final answer may claim. Pure (no Windows calls): the observations are made in AiTools, tested in wincast_tests.
namespace Wincast::Engine::StepCheck {

enum class Outcome {
    Done,          // ran; nothing to check (volume set, file moved: the tool itself knows it worked)
    Verified,      // ran, and the app shows the effect (text arrived, a window opened, part of the window changed)
    Unconfirmed,   // ran, but the app doesn't show whether it worked
    NoChange,      // ran, and nothing changed: it most likely missed
    Failed,        // didn't run, or the tool says it failed
    Declined,      // the user said no
};

bool IsGood(Outcome o);   // Done or Verified

struct Focus {
    bool known = false;        // the app told which control has the keyboard focus
    std::wstring type;         // "Text box", "Button", "Pane"...
    std::wstring name;
    bool editable = false;     // takes typed text (a text box, a text area, a writable value)
    bool hasValue = false;     // the app shows the control's text
    bool password = false;
    std::wstring value;        // that text (cut to a few thousand characters)
};

constexpr int kThumbW = 96, kThumbH = 60;

struct Observation {
    std::uintptr_t foreground = 0;   // the window in front (its handle as a number)
    std::wstring title;              // its title
    Focus focus;
    std::vector<uint8_t> thumb;      // kThumbW x kThumbH grey levels of the work window; empty when it couldn't be captured
    // The same kind of picture of the text box being typed into (apps that don't show their text, such as WhatsApp,
    // still show it on screen): empty when there is no box or it couldn't be captured
    std::vector<uint8_t> box;
};
// Whether the two looks differ in a way a check would count (the window in front, its title, the focus, the focused
// text, part of the picture or of the text box)
bool LooksChanged(const Observation& before, const Observation& after);

// A picture (top-down BGRA) -> its grey thumbnail (each cell the average of the pixels under it)
std::vector<uint8_t> Thumb(const uint8_t* bgra, int width, int height);
// The share of cells (0..1) whose grey level moved noticeably; -1 when either picture is missing
double ChangedShare(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b);

// "Text box “Search”", "Button", "unnamed Text area"
std::wstring FocusLabel(const Focus& focus);
// Before typing: why the focused control can't take text (a button, a link, a list row...), or empty when it can or
// when the app doesn't say. Panes and custom controls (canvases, games, terminals) may take typing: allowed.
std::wstring CantType(const Focus& focus);

struct Effect {
    Outcome outcome = Outcome::Unconfirmed;
    std::wstring forModel;     // what changed, in a sentence or two
    std::wstring note;         // short, for the chat line ("nothing changed"); empty when it worked
};

// The focused control shows the typed text (compared loosely: case, line breaks and runs of spaces don't matter)
bool HasTyped(const Focus& focus, const std::wstring& typed);

Effect AfterClick(const Observation& before, const Observation& after);
Effect AfterTyping(const Observation& before, const Observation& after, const std::wstring& typed);
// `emptyBox`: the text box's picture from before the typing that came ahead of these keys (Context::Box), so Enter in an
// app that hides its text can still be checked: the box looking as it did before the typing = the text went
Effect AfterKeys(const Observation& before, const Observation& after, const std::wstring& keys, const std::vector<uint8_t>& emptyBox = {});

bool IsEnterKey(const std::wstring& keys);   // "enter", "Return", "ctrl+enter"

// ---- The task ledger ----

struct Step {
    std::wstring tool;
    std::string args;          // the arguments as sent (the same step again has the same text)
    std::wstring display;      // its chat line
    Outcome outcome = Outcome::Done;
    bool acts = false;         // it changes something (not a look or a read)
};

// The steps whose outcome the final answer has to own up to: the last acting step if it didn't clearly work, a step
// the user declined and that never ran later, typing that no later typing confirmed, and failures no later acting
// step made good. Indexes into `steps`, in order.
std::vector<size_t> Unresolved(const std::vector<Step>& steps);
// The answer already says something didn't work or isn't sure ("couldn't", "not sent", "please check"...)
bool AdmitsTrouble(const std::wstring& answer);
// The line shown under the answer for such a step: "⚠ Nothing changed after: Clicked “Send”"
std::wstring FactLine(const Step& step);
// A success the answer claims that no step backs: "Sent" with no step that pressed Enter or a Send button, "Playing" with
// no step that started anything. Says what is missing; empty when the claim is backed, absent, or the answer owns up.
std::wstring UnbackedClaim(const std::wstring& answer, const std::vector<Step>& steps);
// The hidden note asking the model to make its answer match the steps (one extra round, only on a mismatch)
std::wstring SelfCheckNote(const std::vector<Step>& steps, const std::vector<size_t>& unresolved, const std::wstring& claimGap = {});
// What the user reads instead of an answer the steps don't back (or of one stopped halfway): plain, no claim of success
std::wstring HonestAnswer(const std::vector<Step>& steps, const std::vector<size_t>& unresolved, const std::wstring& claimGap, bool stopped);

} // namespace Wincast::Engine::StepCheck
