#pragma once

#include "engine/Automation.h"
#include "utils/JsonUtil.h"
#include <map>
#include <string>
#include <vector>

namespace Wincast::Engine::Ai {

// A task the model asked Wincast to perform, e.g. {"type":"open_app","name":"Chrome"}.
struct Action {
    std::wstring type;                          // lower-case, e.g. "open_app"
    std::map<std::wstring, std::wstring> args;

    std::wstring Arg(const std::wstring& name) const;
};

struct ParsedReply {
    std::wstring text;              // The reply with all ACTION lines removed
    std::vector<Action> actions;
};

struct ActionResult {
    bool ok = false;
    std::wstring message;           // Shown in the chat, e.g. "Opened Google Chrome"
};

// Instructions that teach the model what it can do and how to ask for it.
std::wstring BuildSystemPrompt(bool actionsEnabled);

// Settings > AI > Personal: "About you", what the AI was asked to remember (memory.md) and the answer length, as
// lines added to the chat's system prompt. Empty when none of them is set.
std::wstring PersonalPrompt();
std::wstring PersonalPromptFor(const std::wstring& aboutMe, const std::wstring& memory, const std::wstring& answerLength);   // pure
// The file "remember ..." writes to (%APPDATA%\Wincast\memory.md), and adding one line to it
std::wstring MemoryFile();
bool Remember(const std::wstring& fact, std::wstring& error);
// Settings > AI > Creativity as a temperature; < 0 = the model's default
double CreativityTemperature(const std::wstring& creativity);

// JSON schema handed to Ollama's structured-output mode: {"reply": "...", "actions": [{"type": ...}]}.
// Small local models follow a schema far more reliably than free-form instructions.
Util::JsonValue BuildReplySchema();

// Decodes the "reply" string of a (possibly still incomplete) structured response.
// The result only ever grows as more of the response arrives, so callers can stream the difference.
std::wstring ExtractReplyText(const std::string& rawJson);

// Turns the "actions" array of a finished structured response into `ACTION: {...}` lines.
std::vector<std::wstring> ActionLinesFromJson(const std::string& rawJson);

// Pulls `ACTION: {...}` lines (or a bare JSON action object) out of a model reply.
ParsedReply ParseReply(const std::wstring& reply);

// True while a streamed reply looks like it is (or starts with) an action block.
bool LooksLikeAction(const std::wstring& partialReply);

// Removes <think>...</think> blocks emitted inline by some reasoning models.
std::wstring StripThinking(const std::wstring& text);
// The text inside <think>...</think> blocks (also an unfinished one), blocks joined by a blank line
std::wstring ExtractThinking(const std::wstring& text);

// Does the request refer to the clipboard? ("summarize my clipboard")
bool WantsClipboard(const std::wstring& userText);

// Safety net against over-eager models: an action only runs when the user's own message
// plausibly asks for it ("wassup" never opens a browser, "open chrome" may open an app).
bool IsActionJustified(const Action& action, const std::wstring& userText);

// The action is justified by the user's own words even without a trigger verb: the app, site or text
// it acts on appears in the request ("ouvre Chrome" -> open_app Chrome). Works for any language.
bool ArgsMatchRequest(const Action& action, const std::wstring& userText);

// What the app really checks: a trigger verb, or - for requests that aren't in English, where trigger
// verbs can't be judged - the action's target named in the request.
bool IsActionAllowed(const Action& action, const std::wstring& userText);

// Could this message be a request to DO something? Plain questions and small talk return false, so they
// get the short chat prompt and a normal streamed answer instead of the JSON action format.
// Errs towards "yes": a task wrongly treated as chat is worse than the reverse.
bool MayWantAction(const std::wstring& userText);

// A reply typed while a step waits for approval: 1 = yes ("ok", "yes please", "go ahead", "do it"), -1 = no ("no",
// "cancel", "don't"), 2 = yes and remember it ("always", "don't ask again"), 0 = something else (a new request).
int ApprovalAnswer(const std::wstring& userText);

// State shared by the steps of one task (which app window the AI is working in).
struct ExecContext {
    Automation::Target target;
};

// Typing, key presses and clicks inside other apps: these can do real damage if the model gets
// them wrong, so they can be made to wait for the user's go-ahead.
bool IsAutomation(const Action& action);

// Read-only look at an app's controls; the answer is fed back to the model for its next step.
bool IsObservation(const Action& action);

// One-line description for the chat ("Click “New chat”").
std::wstring Describe(const Action& action);

// Runs one action. Safe to call from any thread (steps that wait, like focus_app, block).
ActionResult Execute(const Action& action, ExecContext& ctx);
ActionResult Execute(const Action& action);

} // namespace Wincast::Engine::Ai
