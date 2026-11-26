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

// The command line Wincast runs (unit tested). `mcpConfig` is the JSON file naming Wincast's MCP server.
std::wstring BuildCommandLine(const std::wstring& exe, const std::wstring& mcpConfig, bool withTools);

// The prompt for one request: the newest message plus a short transcript of the earlier turns (each request starts a
// fresh Claude Code session, so saved chats and model switches keep working).
std::string BuildPrompt(const std::vector<ChatMessage>& history);

using Emit = std::function<void(AiEvent::Kind, std::wstring)>;

// Runs one request to the end (Claude Code does all its tool rounds itself). Text streams as Token events, each tool
// it uses as a Step event, then Stats and Done (or Error).
void RunChat(const std::vector<ChatMessage>& history, const ChatOptions& options, HWND origin,
             Util::CancelToken& token, const Emit& emit);

// One line of Claude Code's stream-json output -> events. Returns true when it was the final "result" line.
bool HandleStreamLine(const std::string& line, const Emit& emit, bool& sawText);

} // namespace Wincast::Engine::ClaudeCodeBridge
