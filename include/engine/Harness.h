#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "utils/HttpUtil.h"

namespace Wincast::Engine::Harness {

// The parts of the AI harness that don't care which model answers: what each model can take (profiles), how many
// tokens a prompt really costs, which tools a request is offered (packs), the guard rails of the tool loop, and who
// may use the GPU, a cloud model's per-minute allowance and the mouse and keyboard at a given moment.

// ---- Model profiles ------------------------------------------------------------------------------------------------
enum class Limit { Vram, Requests };   // a local model is limited by GPU memory, a cloud model by requests

struct Profile {
    std::wstring provider;             // "ollama", "gemini", "openai", "anthropic", "openrouter", "claude_code", "custom"
    std::wstring model;
    int contextTokens = 8192;          // the window Wincast fills
    int historyTokens = 0;             // cloud: history kept per request (cost and speed); 0 = whatever fits contextTokens
    int toolRoundTokens = 0;           // cloud: the same for a round of a task in progress (the newest message is a step's
                                       // result): the task matters there, not the whole chat; 0 = historyTokens
    int replyTokens = 4096;            // the longest reply it gives with Wincast's settings (a writing version must fit)
    Limit limit = Limit::Vram;
    int perMinute = 0;                 // free-tier request limits (0 = none known)
    int perDay = 0;
    bool parallelTools = true;         // may ask for several steps in one answer
    bool nativeWeb = false;            // can search the web itself (Gemini with Google Search grounding)
    bool vision = false;
    bool fullToolList = false;         // every tool on every request (no packs): Claude Code, whose tools Wincast doesn't pick
    int trust = 1;                     // 0: small or backup model (low-risk tools only); 1: normal; 2: may drive apps by mouse
};

// Pure: the profile of a provider and model. `numCtx` is the local context size, `vision` what the model reports.
Profile ProfileFor(const std::wstring& provider, const std::wstring& model, bool vision, int numCtx);
// The profile of the model the chat uses right now (config + the model list Ollama gave)
Profile CurrentProfile();
// "12b" in "gemma-4-12b-it" -> 12 (billions of parameters); "e2b"/"e4b" (effective) -> 2/4; 0 when the name doesn't say
double ParamBillions(const std::wstring& model);

// ---- Counting tokens -----------------------------------------------------------------------------------------------
// Wincast's estimate (OllamaClient::EstimateTokens) errs high on purpose. Ollama reports what a prompt really cost the
// first time it reads it; the ratio between the two, per model, makes later budgets tighter but still safe.
void NoteMeasured(const std::wstring& model, size_t estimated, long long measured);
double TokenRatio(const std::wstring& model);   // real / estimated, 0.55 - 1.1 (1.0 until measured)
double TokenRatioFrom(double current, size_t estimated, long long measured);   // pure: the next ratio (unit tested)

// ---- Context budget ------------------------------------------------------------------------------------------------
// A tool result too long for the budget, shortened to about `capChars`: its start and end, plus the lines from the cut
// part that stand out (the largest sizes in a listing, rare words of the request). The full text can be saved first
// (`savedPath`), and the note says where. Pure, unit tested.
std::wstring DigestResult(const std::wstring& text, size_t capChars, const std::wstring& request, const std::wstring& savedPath);
// Bytes in a "4.2 GB" / "12 MB" / "800 KB" written in a line (the largest one), 0 if none
double SizeInLine(const std::wstring& line);

// ---- Tool packs ----------------------------------------------------------------------------------------------------
// A local 8K model can't take 50 tool definitions (about 5K tokens) and still read long results, so each request gets
// the always-on core plus the packs its words point to. A pack set always gives the same bytes in the same order, and
// packs only grow within a task, so Ollama's prompt cache keeps working.
enum Pack : unsigned {
    kCore = 1u, kFiles = 2u, kApps = 4u, kEveryday = 8u, kMouse = 16u, kCommand = 32u, kController = 64u, kCode = 128u,
    kConnectors = 256u, kWeb = 512u,
    kAllPacks = 1023u,
};
unsigned PackOf(const std::wstring& tool);   // a built-in tool's pack (kCode for project tools, kConnectors for "x__y")
// Pure: the packs a request needs. `already` = the packs of this chat's last task (follow-ups keep them), `trust` from
// the profile, `connectorTitles` the names of the user's connectors (asking for one by name brings its tools).
unsigned PacksFor(const std::wstring& request, unsigned already, int trust, bool workspace, bool commandLine,
                  const std::vector<std::wstring>& connectorTitles);
unsigned AllowedPacks(int trust);            // what a model of this trust may be offered at all
// Keeps the definitions whose tools are in `packs`, in their original order
std::string FilterDefinitions(const std::string& definitionsJson, unsigned packs);
// One line for the system prompt naming the tools left out. `listedOnly`: the model can only call tools it was given (cloud
// APIs), so it asks for a group with more_tools; a local model may call one by its name straight away.
std::wstring LeftOutLine(unsigned packs, unsigned allowed, bool listedOnly = false);
// more_tools' group names: "files" -> kFiles ... (0 when unknown), and the tools a pack holds, for its result
unsigned PackNamed(const std::wstring& group);
std::wstring PackTools(unsigned pack);

// ---- Guard rails ---------------------------------------------------------------------------------------------------
// A call checked against its definition: "" when fine, otherwise the error the model reads (and fixes) instead of a
// result. Missing required arguments, a value outside the allowed list, a tool that doesn't exist (with the closest names).
std::wstring ValidateCall(const std::wstring& name, const std::map<std::wstring, std::wstring>& args, const std::string& definitionsJson,
                          const std::function<bool(const std::wstring&)>& exists);
// A model that wrote its tool call as text instead of using the tool-call format: {"name":..,"arguments":{..}},
// <tool_call>{..}</tool_call>, ```tool_code / json fences, or a [{..}] list. Returns the calls in Wincast's format
// (a JSON array) or "" when the reply is a normal answer. Only names `known` accepts count.
std::string ParseTextToolCalls(const std::wstring& reply, const std::function<bool(const std::wstring&)>& known);

// One task's limits and counters. Pure; MainWindow keeps one per task.
struct TaskGuard {
    int maxRounds = 25;
    int maxSeconds = 15 * 60;
    int maxCloudRequests = 0;          // 0 = no cap
    int rounds = 0;
    int cloudRequests = 0;
    int malformedInARow = 0;
    unsigned long long startMs = 0;
    std::map<std::string, int> repeats;   // tool name + arguments -> times asked

    // Called once per round of tool calls; returns why the task must stop now, or "" to go on
    std::wstring BeforeRound(unsigned long long nowMs);
    // A call about to run: "" or why the task stops (the same call 5 times)
    std::wstring NoteCall(const std::wstring& name, const std::string& rawArgs);
    // A round where every call was malformed (or none could be read): 3 in a row stops the task
    std::wstring NoteMalformed(bool allMalformed);
    bool LastRound() const { return rounds >= maxRounds - 1; }
};
// The cloud requests one task may use, from the model's free daily allowance (0 = no cap)
int CloudBudgetFor(const Profile& p);

// ---- Lanes: who may use the GPU and a cloud model's per-minute allowance -------------------------------------------
// One local request at a time (Ollama would otherwise run them side by side on an 8 GB card, or swap models), in the
// order they asked. Cloud requests to the same model wait so no more than `perMinute` start in any 60 seconds.
class LocalTurn {
public:
    LocalTurn() = default;
    LocalTurn(const LocalTurn&) = delete;
    LocalTurn& operator=(const LocalTurn&) = delete;
    ~LocalTurn();
    bool held = false;
};
// Blocks until this request's turn (true) or the token is cancelled (false). `waiting` is told once when it has to wait.
bool TakeLocalTurn(LocalTurn& turn, Util::CancelToken& token, const std::function<void()>& waiting);
int LocalWaiting();   // requests waiting for the GPU (tests, status)
// Waits until a request to `model` may start under `perMinute` (0 = no limit). `status` gets "Waiting N s for ..."
bool WaitCloudSlot(const std::wstring& model, int perMinute, Util::CancelToken& token, const std::function<void(int seconds)>& status);
// Pure: how long until another request may start, given the start times (ms) of earlier ones
int CloudWaitMs(const std::vector<unsigned long long>& starts, int perMinute, unsigned long long nowMs);

// ---- The input lock ------------------------------------------------------------------------------------------------
// One AI task at a time may use the mouse, keyboard, foreground window and clipboard (the chat, Wincast's MCP server for
// another AI app, a planner's executor). It never blocks the user's own input.
bool UsesInput(const std::wstring& tool);
class InputLock {
public:
    explicit InputLock(int waitMs = 30000);
    ~InputLock();
    InputLock(const InputLock&) = delete;
    InputLock& operator=(const InputLock&) = delete;
    bool Held() const { return m_held; }
private:
    bool m_held = false;
};

// ---- One approval at a time --------------------------------------------------------------------------------------------
// The chat's approval chips and the dialogs of Wincast's tool server (one process per AI app using it) take turns, so the
// user never answers two questions at once without knowing who asks. A named mutex shared by every Wincast process of the
// user's session; the thread that took the turn must give it back. `waitMs` 0 = only if free now.
void* TakeApprovalTurn(int waitMs);          // the turn (pass it to GiveBackApprovalTurn), or nullptr
void GiveBackApprovalTurn(void* turn);
// The question a tool-server dialog asks, naming the app that wants the step. Pure, unit tested.
std::wstring ApprovalText(const std::wstring& client, const std::wstring& step, const std::wstring& reason, bool chatWaiting);

// ---- Tool lists ----
// Whether a definitions array (DefinitionsJson) has a tool of this name.
bool HasTool(const std::string& definitionsJson, const std::wstring& name);
// The tools of a definitions array for the planner: one line each, "- name: first sentence of what it does".
std::wstring ToolCatalog(const std::string& definitionsJson);

} // namespace Wincast::Engine::Harness
