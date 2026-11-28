#pragma once

// Commands the AI runs in a project folder (builds, tests, scripts, git). Unlike the sandbox they run with the user's
// normal rights, because a build has to write into the project, so every command is rated by the Guardian first. They
// still run inside a job object (killed with Wincast, no clipboard, no shutdown, no system settings), with the user's
// environment minus anything that looks like a secret, and the project as the current folder.

#include <atomic>
#include <optional>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::ProjectRun {

enum class Shell { PowerShell, Cmd, Bash };
// "powershell" / "pwsh" / "" -> PowerShell, "cmd", "bash" / "sh" (Git Bash, when installed)
std::optional<Shell> ShellFromName(const std::wstring& name);
std::wstring BashPath();          // Git Bash's bash.exe, or "" when it isn't installed

constexpr int kDefaultTimeoutSeconds = 120;
constexpr int kMaxTimeoutSeconds = 1800;
constexpr size_t kModelChars = 16000;   // what the model reads of the output (head and tail)

struct Result {
    bool started = false;
    bool timedOut = false;
    bool cancelled = false;
    DWORD exitCode = 0;
    std::wstring output;      // stdout + stderr, head and tail when long
    std::wstring error;       // why it didn't start
    int backgroundId = 0;     // set when started in the background
};

// Runs `command` with `cwd` as the current folder. In the background it returns at once with an id for Output / Stop
// (dev servers, watchers); otherwise it waits up to the timeout (5-1800 s) or until `cancel` turns true.
Result Run(const std::wstring& command, const std::wstring& cwd, Shell shell, int timeoutSeconds,
           const std::atomic<bool>* cancel, bool background);

struct Status {
    bool found = false;
    bool running = false;
    DWORD exitCode = 0;
    std::wstring output;      // what it printed since the last call (tail when long)
    std::wstring command;
};
Status Output(int id);
bool Stop(int id);
void StopAll();
std::vector<int> Running();

// A program run directly (no shell), for git and the like; false when it couldn't start or timed out
bool Capture(const std::wstring& commandLine, const std::wstring& cwd, int timeoutMs, std::wstring& output, DWORD* exitCode = nullptr);

// Head and tail of long text, so the start and the final error lines both survive
std::wstring HeadTail(const std::wstring& text, size_t maxChars);

// One argument quoted for a Windows command line (CommandLineToArgvW rules)
std::wstring QuoteArg(const std::wstring& arg);

} // namespace Wincast::Engine::ProjectRun
