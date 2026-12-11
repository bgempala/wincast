#pragma once

#include "engine/OllamaClient.h"
#include "utils/HttpUtil.h"
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::ClaudeCodeBridge {

// "Claude Code" as the AI provider: Wincast runs the user's own Claude Code app hidden (`claude -p`, signed in with
// their Claude account) with ALL of Claude Code's own tools switched off (no shell, no file editing, no web) and
// Wincast's MCP server (`Wincast.exe --mcp`) as its only tools. So it plans with a frontier model but can only act
// through Wincast's guarded tools: the same hard limits and approval dialogs as every other model.

// claude.exe: claude_code_path from the config, %USERPROFILE%\.local\bin\claude.exe, then PATH. Empty if not found.
std::wstring ExecutablePath();

// How one run is started (unit tested through BuildCommandLine)
struct Launch {
    std::wstring mcpConfig;          // the chat with tools: the JSON file naming Wincast's MCP server ("" = no tools at all)
    std::wstring appendPromptFile;   // the chat: Wincast's guidance, Personal settings and memory, after Claude Code's own prompt
    std::wstring systemPromptFile;   // a helper job: its prompt replaces Claude Code's entirely
    std::wstring model;              // "" = the account's default; "haiku", "sonnet" (Settings > AI > Helper AI)
    bool keepSession = true;         // helper jobs leave no session on disk
};
std::wstring BuildCommandLine(const std::wstring& exe, const Launch& launch);

// What the chat adds to Claude Code's prompt: Wincast's guidance, then the user's Personal settings and memory, then
// this request's notes (the same parts the other AIs get)
std::wstring ChatPrompt(const ChatOptions& options);

// The prompt for one request: the newest message plus a transcript of the earlier turns, the chat's notes (a summary
// of an earlier part, a plan) included. Each request starts a fresh Claude Code session, so saved chats and model
// switches keep working.
std::string BuildPrompt(const std::vector<ChatMessage>& history);

using Emit = std::function<void(AiEvent::Kind, std::wstring)>;

// Runs one chat request to the end (Claude Code does all its tool rounds itself). Text streams as Token events, each
// tool it uses as a Step event, then Stats and Done (or Error).
void RunChat(const std::vector<ChatMessage>& history, const ChatOptions& options, HWND origin,
             Util::CancelToken& token, const Emit& emit);
// A helper job (options.systemPrompt: the planner, a check, a controller layout): no tools at all, the helper model
// when one is set (options.model), nothing kept on disk.
void RunHelper(const std::vector<ChatMessage>& history, const ChatOptions& options, Util::CancelToken& token, const Emit& emit);

// One line of Claude Code's stream-json output -> events. Returns true when it was the final "result" line.
bool HandleStreamLine(const std::string& line, const Emit& emit, bool& sawText);

} // namespace Wincast::Engine::ClaudeCodeBridge
