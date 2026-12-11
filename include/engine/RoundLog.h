#pragma once

#include <functional>
#include <string>
#include <string_view>

// One line per model request ("round") of the AI: which provider and model answered, how big the prompt was, what the
// harness had to cut to fit, how the round ended and how long it took. It is the measuring stick for the 0.9.3 harness
// work (context budget, tool packs, sessions that outlive the window): every change is checked against these numbers.
//
// Written as JSON lines to <log folder>\ai_rounds.jsonl (beside wincast.log, rotated at 512 KB, one old copy kept).
// Privacy: numbers and names of models, tools and stop reasons only, never what the user asked or the model said.
namespace Wincast::Engine::RoundLog {

struct Round {
    std::wstring provider;          // "ollama", "gemini", "openrouter", "claude_code", ...
    std::wstring model;
    std::string kind;               // "tools" (native tool calling), "chat" (plain answer), "text" (writing tools)
    int numCtx = 0;                 // Ollama's context window for this request; 0 for cloud providers
    int toolsOffered = 0;           // tool definitions sent with the request
    size_t toolsBytes = 0;          // size of those definitions (JSON)
    size_t systemTokens = 0;        // estimated tokens of the system prompt
    size_t estPromptTokens = 0;     // estimated tokens of everything sent (system + tools + messages)
    int messagesIn = 0;             // messages the chat held before trimming
    int messagesSent = 0;           // messages actually sent
    int toolResultsCut = 0;         // tool results shortened to fit
    long long promptTokens = -1;    // tokens the provider says it read (-1 = not reported)
    long long promptEvalTokens = -1;// of those, tokens it had to process (the rest came from its cache); Ollama only
    long long outputTokens = -1;    // tokens it wrote
    double loadSeconds = -1;        // Ollama's model load time for this request (a reload shows as seconds, not ms)
    int toolCalls = 0;              // tool calls in the answer
    std::string stop;               // "answer", "tools", "error", "cancelled", "empty"
    double seconds = 0;             // wall time of the request
    // Where a round's time goes (speed plan, item 0)
    size_t bytesSent = 0;           // the request body as sent (pictures included); 0 = not known
    int pictures = 0;               // screenshots in the request, and their size (base64)
    size_t pictureBytes = 0;
    long long cachedTokens = -1;    // prompt tokens the provider took from its cache (-1 = not reported)
    long long thinkingTokens = -1;  // tokens it spent thinking (-1 = not reported)
    double firstOutputSeconds = -1; // sending -> the first thing streamed back (thinking, text or tool calls)
    double toolCallSeconds = -1;    // sending -> the tool calls complete (-1 = none)
    int reused = -1;                // the HTTPS connection was reused (1) or opened for it (0); -1 = not known
};

// One line per task (a message the user sent, with all its rounds and steps) to ai_tasks.jsonl beside the rounds:
// where its time went. Numbers only, like the rounds.
struct Task {
    std::wstring provider;
    std::wstring model;
    int rounds = 0;                 // requests to the chat's AI
    int steps = 0;                  // tool steps run
    double seconds = 0;             // sending -> the final answer
    double modelSeconds = 0;        // waiting for the chat's AI
    double stepSeconds = 0;         // running steps
    double helperSeconds = 0;       // the helper AI writing a plan or a summary
    double waitSeconds = 0;         // waiting for the user's OK
    double overheadSeconds = 0;     // the rest: Wincast's own work between them
    std::string end;                // "answer", "error", "stopped", "limit", "replaced"
};

// A task's clock: the phase it is in, switched as the task moves on. Pure (the caller gives the time), unit tested.
class TaskMeter {
public:
    enum class Phase { Idle, Model, Steps, Helper, Wait };   // Idle: Wincast's own work
    void Begin(unsigned long long nowMs);
    void To(Phase p, unsigned long long nowMs);   // ends the running phase; nothing while no task runs
    bool Running() const { return m_running; }
    Task End(const std::string& how, unsigned long long nowMs);   // the times filled in; provider and model are the caller's
    int rounds = 0;
    int steps = 0;
private:
    bool m_running = false;
    unsigned long long m_start = 0, m_since = 0;
    Phase m_phase = Phase::Idle;
    double m_ms[5] = {};
};
std::string TaskJsonLine(const Task& t, std::string_view timestampUtc);
void AppendTask(const Task& t);

// The JSON line for one round (no trailing newline). Pure, unit tested.
std::string ToJsonLine(const Round& r, std::string_view timestampUtc);

// The stop reason from what the request saw. Pure, unit tested.
std::string StopReason(bool cancelled, bool error, int toolCalls, bool gotText);

// Counts the tool results in `sent` that TrimHistory shortened (they carry its "cut to fit" marker).
int CountCutResults(const std::wstring& joinedToolText);

// Records a finished round: to the file (when logging to disk) and to the sink (tests, wincast_eval).
void Append(const Round& r);

// wincast_eval collects rounds in memory to report prompt sizes, cuts and reloads per case. Empty = no sink.
void SetSink(std::function<void(const Round&)> sink);

// One line per tool step to ai_steps.jsonl beside the rounds file: the tool, its arguments (cut to 400 characters), whether
// it ran, its outcome (StepCheck::Outcome as a number, -1 = not run), its chat line and how long it took. Unlike the rounds
// it holds what the AI typed and opened, so it stays on the PC: no report or feedback includes it. Rotated at 1 MB.
std::string StepJsonLine(const std::wstring& tool, const std::string& args, bool ok, int outcome, const std::wstring& display, int ms,
                         std::string_view timestampUtc);
void AppendStep(const std::wstring& tool, const std::string& args, bool ok, int outcome, const std::wstring& display, int ms);

// Where rounds go; empty disables the file (the default until the app's log folder is known).
void SetFile(const std::wstring& path);
std::wstring File();

} // namespace Wincast::Engine::RoundLog
