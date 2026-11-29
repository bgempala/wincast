#pragma once

#include "engine/Automation.h"
#include "engine/StepCheck.h"
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace Wincast::Engine::Code { struct Session; }

namespace Wincast::Engine::Ai::Tools {

// Native tool calling: what the AI can use on this PC, the rules for when it has to ask first, the hard limits
// no setting can lift, and running each tool. Used with models that list Ollama's "tools" capability.

struct Call {
    std::wstring name;
    std::map<std::wstring, std::wstring> args;   // every value as text ("10", "true", "left")
    std::string rawArgs;                         // the arguments object as the model sent it (connector tools get this)
    std::wstring Arg(const std::wstring& key) const;
};

// Ollama's message.tool_calls array -> calls ({"function":{"name":..., "arguments":{...}}}).
std::vector<Call> ParseCalls(const std::string& toolCallsJson);

// Settings > AI > Safety > Never touch: why this call is blocked (an app it would use or read, a site it would open),
// or empty. `workApp` is the program of the window it acts on ("chrome"). Pure, unit tested.
std::wstring BlockedReason(const Call& call, const std::wstring& workApp, const std::vector<std::wstring>& blocked);

// The "tools" array sent with every request: Wincast's own tools, then the connectors' (it only changes when the
// connectors do, so prompt caches stay valid).
std::string DefinitionsJson();
// Only the tools of these packs (Harness::Pack), in the same order: the same packs always give the same bytes
std::string DefinitionsJson(unsigned packs);
const std::string& BuiltInDefinitionsJson(); // Wincast's own tools only (what Wincast's MCP server offers)
std::vector<std::wstring> Names();           // Wincast's own tool names
bool IsBuiltIn(const std::wstring& name);
std::wstring SystemPrompt();
// The prompt for these packs: only the rules of the tools offered, plus a line naming the ones left out (of `allowed`)
std::wstring SystemPrompt(unsigned packs, unsigned allowed);
// The sandboxed command line (run_command, save_work_files) is off until the user turns it on in Settings > AI: while
// off it isn't offered to the model (DefinitionsJson, SystemPrompt) and Classify refuses it. Wincast's own MCP server
// offers it only when on, too.
void SetCommandLineEnabled(bool on);
bool CommandLineEnabled();                 // instructions for tool mode (plus a line about connectors when there are any)

// One task (one user request and the tool rounds that follow it).
struct Context {
    Automation::Target origin;                // the window the user was in when they opened Wincast
    Automation::Target target;                // the app the task works in (set by open_app / switch_to_window)
    bool readUntrusted = false;               // the model has seen text the user didn't write in this task
    std::map<int, std::wstring> controls;     // the last inspect_app list: number -> "Button: Send"
    int inspects = 0;
    bool modelHasVision = false;
    struct Shot {                             // the last look_at_screen picture: click_at / drag / scroll points refer to it
        HWND hwnd = nullptr;
        RECT source{};                        // the screen area it shows
        int width = 0, height = 0;
    } shot;
    std::wstring workFolder;                  // the sandbox folder of this chat (made by the first run_command)
    std::wstring lastFolder;                  // the folder this chat last looked in or changed ("that folder", follow-ups)
    std::map<std::string, int> failures;      // tool call (name + arguments) -> how often it failed in this task
    std::wstring lastTyped;                   // shown when Enter needs the user's OK
    const std::atomic<bool>* cancel = nullptr;   // set while a round runs (long commands stop when the user cancels)
    bool approved = false;                    // the user OK'd the steps being run now
    std::shared_ptr<Code::Session> code;      // project work: the active project, todos, checkpoints (whole chat)
    int trust = 2;                            // the model's profile: below 2 it may not click by position (Harness::Profile)
    std::set<std::wstring> knownUrls;         // addresses the user gave or a result showed (read_page of others asks after outside text)
    // The last open_app / switch_to_window / open_url didn't open anything: until one works, steps have no window to act
    // in (they don't fall back to the window the user was in, which the model never meant)
    bool appMissing = false;
    std::wstring typeRefused;                 // text type_text didn't type because the focus was on a button or link (sent again: typed)
    struct Miss {                             // the last in-app step that changed nothing: the same step again is refused
        std::wstring name;
        std::string args;
        double x = -1, y = -1;                // click_at's picture point (a click a few pixels off is the same miss)
    } miss;
};

// Web addresses in a text ("https://…" up to a space or a closing bracket), without a trailing full stop or comma
std::vector<std::wstring> UrlsIn(const std::wstring& text);
// Adds the addresses in `text` to ctx.knownUrls (text the user typed, or results that listed them)
void RememberUrls(Context& ctx, const std::wstring& text);

enum class Mode { Auto, AlwaysAsk };
Mode ModeFromConfig(const std::wstring& aiPermission);

enum class Verdict { Run, Ask, Block };
struct Decision {
    Verdict verdict = Verdict::Run;
    std::wstring reason;                      // why it asks / why it's refused, for the user
};

bool IsKnown(const std::wstring& name);
bool IsReadOnly(const std::wstring& name);    // only looks: never asks, never changes anything

// Run, ask first, or never. Hard limits come first and apply in every mode.
Decision Classify(const Call& call, const Context& ctx, Mode mode);

struct Result {
    bool ok = false;
    std::wstring display;                     // the chat line ("Opened Notepad")
    std::wstring forModel;                    // the tool message the model reads next
    bool untrusted = false;                   // forModel carries outside text (clipboard, file, screen, page title)
    std::string imageBase64;                  // a screenshot for vision models
    // Set when the step turned out to need the user's OK only once it could look (what is under the mouse point once
    // the app is in front): nothing was done; ask with this reason and run it again with Context::approved.
    std::wstring askReason;
    std::wstring detail;                      // shown under the chat line: an edit's diff, a command's output
    // What the step really did: in-app steps compare the app before and after (StepCheck); others are Done or Failed
    StepCheck::Outcome outcome = StepCheck::Outcome::Done;
};

// Runs one tool. Blocks (launching apps, OCR, timers of a few hundred ms): call from a worker thread with COM set up.
Result Execute(const Call& call, Context& ctx);

// "Click “Send”", "Type “hello”" - for approval chips and logs.
std::wstring Describe(const Call& call, const Context& ctx);

// What open_url tells the model after opening a web page in the user's browser (points to a browser connector if any).
std::wstring OpenedUrlForModel(const std::wstring& url);

// The window type / click / key steps would act on (task app, else the window the user came from).
HWND WorkWindow(const Context& ctx);

// The line added to the newest user message: current time and the app the user was in. Cheap (no UI Automation).
std::wstring ContextLine(const Automation::Target& origin);

} // namespace Wincast::Engine::Ai::Tools
