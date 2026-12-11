#pragma once

#include "engine/AppShortcuts.h"
#include "engine/Automation.h"
#include "engine/Permissions.h"
#include "engine/StepCheck.h"
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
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
// The prompt for these packs: only the rules of the tools offered, plus a line naming the ones left out (of `allowed`).
// `listedOnly`: the model can only call tools it was given (cloud APIs): it asks for a left-out group with more_tools.
std::wstring SystemPrompt(unsigned packs, unsigned allowed, bool listedOnly = false);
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
    // The user's request in their own words, and the text they were just shown (the answer before it, the writing
    // version, the text read from the screen): "send Gourav "HI"" / "send him this summary" asks for exactly that
    std::wstring request;
    std::wstring shownText;
    // Read-only calls already made in this task (name + arguments) and how many acting steps had run then: the same look
    // or search again, with nothing done in between, gets "you already have that" instead of running again
    std::map<std::string, int> reads;
    int actingSteps = 0;
    // Apps that don't show their text to Wincast (WhatsApp, Discord...): a small grey picture of the text box the typing
    // went into, taken while it was still empty, so Enter can be checked by the box looking empty again
    struct Box {
        RECT rect{};                          // the text box on screen
        std::vector<uint8_t> emptyLook;       // its picture (Observation::box) before the typing
    } box;
    // What was last typed into a search box and searched with Enter ("Gourav" in WhatsApp's chat search): the chat or
    // page that opened is the one the user named when the request names it too
    std::wstring lastSearch;
    // How the window looked when its controls were last listed (open_app, inspect_app, look_at_screen): a click while it
    // still looks the same takes its control from that list instead of reading the whole app again
    struct Listed {
        HWND hwnd = nullptr;
        std::wstring title;
        std::vector<uint8_t> look;            // Observation::thumb, just after the list was read
        unsigned long long at = 0;            // GetTickCount64
    } listed;
    // Steps in apps that worked in this task, by name, in order (LearnedStep): what worked becomes a note on the app once
    // the task goes through (NotesFromSteps, AppKnowledge::LearnNote; speed plan, item 13)
    struct Learned {
        std::wstring exe;                     // "whatsapp"
        std::wstring step;                    // "type_text into “Text box: Search or start a new chat” + Enter"
    };
    std::vector<Learned> learned;
    // Background-first (unification plan 4.1, Settings > AI "Work in the background"): clicks, filled-in text boxes and
    // scrolls go through UI Automation into the app wherever it is, behind the user's own windows; steps that need the
    // screen (keys, Enter, the mouse) bring it forward as before
    bool background = false;
    // The text box a background click chose (nothing gets the focus in the background): type_text without `into` fills
    // it, and a step that needs the screen focuses it first. Cleared once a step brings the app forward or clicks
    // something else.
    struct BgBox {
        HWND hwnd = nullptr;
        std::wstring line;                    // "Text box: Search"
        int number = 0;                       // its number in the list (an unnamed box has no name to find it by)
    } bgBox;
    // Background mode, stage 3: called before a step that needs the screen (keys, Enter, the mouse) brings its app
    // forward. It waits until the user pauses and takes the screen (ScreenBorrow::Acquire); false = the task was stopped.
    // Set by the step thread for its own run and never passed on (unset: the screen is taken at once, as before).
    std::function<bool(const std::wstring& app)> borrowScreen;
    // Remembered approvals and the leak rule (engine/Permissions)
    bool readPrivate = false;   // a step in this chat read the user's files or private data: steps that reach the internet ask
    bool pasted = false;        // keys pasted something into an app in this task: a remembered OK doesn't cover what goes out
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
// Whether the step can run without the screen in background mode (a click by UI Automation, typing without Enter, a
// scroll, a look); the step itself still falls back to the screen when the app doesn't allow it
bool MayRunInBackground(const Call& call);
// task_done and more_tools: the chat's own harness (MainWindow handles them), never offered to other apps (McpServer)
bool HarnessOnly(const std::wstring& name);

// A step whose result is only whether it worked (opening, clicking, typing, a timer), not information the model needs to
// read before it can sum up: after such steps a closing sentence sent with them (task_done) can be the answer.
bool OnlyActs(const std::wstring& name);
// Whether step i of an answer is the last one acting inside the app with nothing after it that looks there (or says the
// task is done), or the one the answer stops at (`stopsHere`: it didn't work, so the rest won't run): its result then
// carries the app's controls as text (ScreenAfterSteps). Pure, unit tested.
bool ShowsScreenAfter(const std::vector<Call>& calls, size_t i, bool stopsHere = false);
// The work window's controls as they are now, numbered as look_at_screen numbers them (they become ctx.controls), so the
// model can take its next step without asking for a look first (speed plan, item 1). Empty without a window or controls.
// Blocks (UI Automation): the step thread only.
std::wstring ScreenAfterSteps(Context& ctx);

// Run, ask first, or never. Hard limits come first and apply in every mode. The leak rule (Permissions::LeakAskReason)
// is checked last, in every mode: a step that would run asks when it could carry the user's private data out.
Decision Classify(const Call& call, const Context& ctx, Mode mode);

// ---- Remembered approvals (engine/Permissions) ----
// The facts about a question this step raised, for Permissions::Decide: `reason` is Classify's, or the one Execute came
// back with (`late`: the app is in front now, so the window and the focused box can be read). Only two kinds can be
// remembered: opening a named app, and a message in a chat app (Enter after typing, or its Send button) to the person whose
// chat the app shows; anything else gets a key without a kind. Code rules only. Blocks briefly (UI Automation when late).
Permissions::Ask GrantAskFor(const Call& call, const Context& ctx, const std::wstring& reason, bool late);
// The person a message goes to, from what the app shows and what the AI searched for: their name words, lower case and
// sorted ("asha rao"); "" when nothing names anyone. Pure, unit tested.
std::wstring RecipientKey(const std::wstring& hints);

// The one installed app a request clearly names to work in ("open Spotify and play lofi", "send Harshith hi on
// WhatsApp"): a name after open / launch / start / switch, or after on / in / using / with / via / to / from / and. Nothing
// for questions ("how do I open WhatsApp"), for requests naming two apps, or for words that aren't exactly an installed
// app: `appNamed` says (the app's title, or "" for none). Speed plan, item 11. Pure, unit tested.
std::wstring AppNamedIn(const std::wstring& request, const std::function<std::wstring(const std::wstring&)>& appNamed);

// Speed plan, item 13: an in-app step as it goes into a note on what worked: "click_control “Button: Send”", "type_text
// into “Text box: Search or start a new chat” + Enter", "press_keys ctrl+n", its control as the list the step was sent
// against (`controls`) shows it. Never the typed text, and not list items, links or other content (a chat's or a
// person's name isn't a way to use the app). "" for anything else. Pure, unit tested.
std::wstring LearnedStep(const Call& call, const std::map<int, std::wstring>& controls);
// A task's learned steps -> one note per app, apps in the order they were used: (exe, "step → step → …"). Pure, unit tested.
std::vector<std::pair<std::wstring, std::wstring>> NotesFromSteps(const std::vector<Context::Learned>& steps);

// Speed plan, item 15: a request Wincast does exactly by itself, with no model round. An answer: a sum, a unit or currency
// conversion, a date, the time somewhere (the launcher's own engines). Or one step: a timer, the volume, playback, opening
// an app named alone, with the sentence shown once the step worked. Whole requests only ("set a timer for 5 minutes", not
// "...for the pasta"); everything else goes to the model. `appNamed` as for AppNamedIn. The steps are pure (unit tested);
// answers use the engines (the clock, the cached currency rates).
struct QuickRequest {
    std::wstring answer;                      // the reply, when no step is needed
    Call step;                                // else the step (name empty when none)...
    std::string stepJson;                     // ...as a tool call ({"function":{"name":..,"arguments":{..}}}), numbers as numbers
    std::wstring done;                        // ...and the reply once it worked
};
std::optional<QuickRequest> Quick(const std::wstring& request, const std::function<std::wstring(const std::wstring&)>& appNamed);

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
    // Skipped: an earlier acting step of the same answer failed or changed nothing, so the ones after it (which counted
    // on it) weren't run. Nothing was done; not a step of the task's ledger.
    bool notRun = false;
    int ms = 0;                               // how long it took (the step log)
};

// type_text's arguments as typed: a literal "\n" that some models write (a backslash and an n) is a line break, and line
// breaks at the end, or press_enter, mean Enter after the text. Pure, unit tested.
struct Typing {
    std::wstring text;
    bool enter = false;
};
Typing TypingFor(const Call& call);

// Before Enter goes to an app in Auto mode (after typing, or on its own): why it needs the user's OK, or empty when it
// doesn't. No OK for a search, address or filter box (Enter there searches or opens a chat), nor for a message the user
// dictated ("send Gourav hi", "send him this summary") going to the person their request names. `recipientHints`: the
// window title, the box's name and what was last searched for in the app. Pure, unit tested.
// `appShown`: only what the app itself shows (the window title and the box's name, never what the AI searched for): a
// message the user dictated for themselves ("text myself ...") goes to their own chat without asking when it says so
// (WhatsApp's "(You)", Telegram's "Saved Messages"), never to a contact.
std::wstring EnterAskReason(const std::wstring& focusType, const std::wstring& focusName, const std::wstring& typed,
                            const std::wstring& recipientHints, const std::wstring& request, const std::wstring& shownText,
                            const std::wstring& appShown = {});
// A text box where Enter searches or goes somewhere rather than sending ("Search", "Address and search bar", a dropdown)
bool IsSearchBox(const std::wstring& focusType, const std::wstring& focusName);

// The app's shortcuts worth giving the AI with open_app's result: those whose names share a word with the request first,
// then the rest in their order (best source first); never one that closes, quits, deletes, sends, buys or the like.
// Pure, unit tested.
std::vector<AppShortcuts::Shortcut> ShortcutsForRequest(const std::vector<AppShortcuts::Shortcut>& all, const std::wstring& request, size_t max);
// Keys that, by the app's own shortcut list, send, delete, buy or the like ("ctrl+enter" = "Send"): why they ask first,
// like that button would; empty when they don't. Plain Enter is left to the Enter rules. Pure, unit tested.
std::wstring SeriousShortcut(const std::vector<AppShortcuts::Shortcut>& shortcuts, const std::wstring& keys);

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
