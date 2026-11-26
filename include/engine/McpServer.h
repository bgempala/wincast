#pragma once

#include "utils/JsonUtil.h"
#include <functional>
#include <optional>
#include <string>

namespace Wincast::Engine::McpServer {

// `Wincast.exe --mcp`: Wincast's tools as a Model Context Protocol server over stdin/stdout, so other AI apps
// (Claude Code, Claude Desktop, Codex, Gemini CLI, Goose, OpenCode, Cursor...) can use them. Every call goes through
// the same rules as Wincast's own chat: hard limits are refused, serious steps wait for the user's OK in a Windows
// dialog, nothing is ever deleted. Runs until stdin closes.
int Main();

// Handles one JSON-RPC message; returns the reply to write (none for notifications). `approve` asks the user about
// a step ("Claude Code wants Wincast to: …"). Exposed for unit tests.
using Approver = std::function<bool(const std::wstring& client, const std::wstring& step, const std::wstring& reason)>;
std::optional<Util::JsonValue> Handle(const Util::JsonValue& message, const Approver& approve);
void ResetForTests();

// The tool list in MCP form (inputSchema + annotations).
Util::JsonValue ToolList();

} // namespace Wincast::Engine::McpServer
