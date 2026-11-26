#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Wincast::Engine::McpClient {

// Connectors: Wincast's AI uses other programs' tools through the Model Context Protocol (stdio servers such as
// Playwright for the browser, DaVinci Resolve, Blender, Figma...). Each server is a separate process, started on first
// use and stopped after 10 idle minutes, so nothing of it lives in the launcher. Tool lists are cached on disk
// (%LOCALAPPDATA%\Wincast\connectors.json) so a request doesn't have to start every server just to describe it.
// What each tool may do without asking is decided by Assess() below, never by the server or the model.

struct ServerConfig {
    std::wstring name;                                    // the key in mcp_servers ("playwright")
    std::wstring command;                                 // program ("npx", a full path to an .exe...)
    std::vector<std::wstring> args;
    std::vector<std::pair<std::wstring, std::wstring>> env;
    std::wstring cwd;
    bool enabled = true;
    std::wstring trust = L"ask";                          // "ask" | "trusted" (code inside the app runs without asking)
    std::vector<std::wstring> allow;                      // tools unblocked by the user (they still ask)
    std::vector<std::wstring> only;                       // offer only these tools to the AI (empty = all)
    int timeoutSeconds = 120;
};

std::vector<ServerConfig> ParseServers(const std::string& mcpServersJson);
std::string SerializeServers(const std::vector<ServerConfig>& servers);
std::vector<ServerConfig> Servers();                      // from the config (mcp_servers)

struct ToolInfo {
    std::wstring server;                                  // config name
    std::wstring tool;                                    // the server's own name
    std::wstring qualified;                               // what the model sees: "<server>__<tool>", lower case
    std::string title;
    std::string description;
    std::string inputSchema;                              // JSON object
    bool readOnlyHint = false;
    bool destructiveHint = false;
    bool destructiveKnown = false;                        // the server said destructiveHint either way
};

// "DaVinci Resolve" + "run_script" -> "davinci_resolve__run_script" ([a-z0-9_-], at most 64 characters).
std::wstring QualifiedName(const std::wstring& server, const std::wstring& tool);

// Tools of the enabled servers whose lists are cached. Cheap (memory snapshot).
std::vector<ToolInfo> Tools();
std::optional<ToolInfo> Find(const std::wstring& qualified);
int Version();                                            // changes whenever Tools() would change
std::wstring ServerTitle(const std::wstring& server);    // "playwright" -> "Playwright"

// The "tools" entries for the model (OpenAI / Ollama function format), one per connector tool. Descriptions are
// shortened and start with the connector's name.
std::string DefinitionsJson();

// How risky a connector tool call is. Decided from the tool's name, its annotations and the call's arguments:
// - FullAccess: runs shell commands or code with full access to the PC ("unsafe", "shell", "terminal", "run_command"...)
// - Irreversible: deletes, sends, posts, pays, uploads, submits, or clicks something whose label says so
// - Code: runs a script or JavaScript inside the app (a browser page, an editor)
// - Read: only looks; Change: anything else (navigate, click, type, create, edit)
enum class Risk { Read, Change, Code, Irreversible, FullAccess };
struct Assessment {
    Risk risk = Risk::Change;
    std::wstring why;                                     // for the user: "it would delete", "it runs code inside Resolve"
    bool hintOnly = false;                                // decided only by the connector's destructiveHint
};
Assessment Assess(const ToolInfo& tool, const std::string& argumentsJson);

// Reads the element references in a connector's output (Playwright page snapshots: `- button "Send" [ref=e12]`) so
// Assess() can judge a click on "e12" by the element's real label. Call() does this for every result.
void RememberPageText(const std::wstring& server, const std::wstring& text);

// Starts the server(s) and reads their tool lists into the cache. Empty name = every enabled server. Blocks.
struct RefreshResult {
    bool ok = false;
    int tools = 0;
    std::wstring message;                                 // "Playwright: 21 tools" / why it failed
};
RefreshResult Refresh(const std::wstring& server, int timeoutMs = 60000);

// Lists the enabled servers that have no cached list yet (each at most timeoutMs). Blocks.
void EnsureListed(int timeoutMs);
// The same in the background, at most once per server and settings per session (the request that triggers it goes
// without those tools).
void EnsureListedAsync();

struct CallResult {
    bool ok = false;
    std::wstring text;                                    // the tool's text output (cut at ~12,000 characters)
    std::string imageBase64;                              // first picture it returned, if any
    std::string imageMime;
};
// Runs one tool. Starts its server if needed. Blocks up to the server's timeout or until `cancel` turns true.
CallResult Call(const std::wstring& qualified, const std::string& argumentsJson, const std::atomic<bool>* cancel = nullptr);

// How many tools a server's cached list has for its current settings; -1 when it hasn't been listed.
int ListedToolCount(const std::wstring& server);

// "npx @playwright/mcp@latest" -> a server named "playwright" (a name not already in `taken`). False when empty.
bool ServerFromCommandLine(const std::wstring& commandLine, const std::vector<ServerConfig>& taken, ServerConfig& out);

void StopIdle(int idleSeconds);
void StopAll();
int RunningCount();

// Servers set up in Claude Code (~/.claude.json) and Claude Desktop, minus Wincast itself and non-stdio ones.
std::vector<ServerConfig> FindInOtherApps();

// Tests
void SetToolsForTests(std::vector<ToolInfo> tools);       // replaces Tools() until called with an empty list
void SetCacheFileForTests(const std::wstring& path);
std::string CommandLineForTests(const ServerConfig& server);

} // namespace Wincast::Engine::McpClient
