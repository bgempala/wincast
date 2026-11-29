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
};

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

// Where rounds go; empty disables the file (the default until the app's log folder is known).
void SetFile(const std::wstring& path);
std::wstring File();

} // namespace Wincast::Engine::RoundLog
