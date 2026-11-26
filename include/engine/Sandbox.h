#pragma once

#include <atomic>
#include <string>
#include <windows.h>

namespace Wincast::Engine::Sandbox {

// The AI's fenced command line. Commands run in PowerShell as a LOW-INTEGRITY process (the Windows mechanism that
// sandboxes browser tabs) with no privileges, inside a job that blocks the clipboard, shutdown and other programs'
// windows. Windows itself then refuses every write, rename or delete outside the work folder, typing or clicking into
// the user's apps (UIPI) and closing or changing the user's programs, whatever command the model writes. It can still
// read files and use the network, so it can run ffmpeg on a video or download something; its results stay in its own
// folder until save_work_files moves them into a personal folder (guarded and undoable like every file change).

// %USERPROFILE%\AppData\LocalLow\Wincast\work (made on first use).
std::wstring WorkRoot();

// A fresh folder for one chat inside WorkRoot, labelled low integrity. Empty on failure.
std::wstring NewWorkFolder();

// True when `path` (after resolving ".." and the like) is inside WorkRoot and no folder on the way is a link.
bool IsInsideWorkRoot(const std::wstring& path);

struct RunResult {
    bool started = false;
    bool timedOut = false;
    bool cancelled = false;
    DWORD exitCode = 0;
    std::wstring output;     // what the command printed (stdout and stderr); the middle is cut when it is long
    std::wstring error;      // why it didn't start
};

constexpr int kDefaultTimeoutSeconds = 120;
constexpr int kMaxTimeoutSeconds = 1800;
constexpr size_t kMaxCommandChars = 8000;

// Runs a PowerShell command with `workFolder` as the current folder. Fails closed: the process is created suspended
// and killed before it runs a single instruction unless its token really is low integrity. Blocks until it ends, the
// timeout passes (5-1800 s) or `cancel` turns true.
RunResult Run(const std::wstring& command, const std::wstring& workFolder, int timeoutSeconds = kDefaultTimeoutSeconds,
              const std::atomic<bool>* cancel = nullptr);

// Deletes a tree inside WorkRoot without ever following a junction or symbolic link (a link found inside is removed,
// never what it points to). Refuses anything outside WorkRoot.
bool RemoveTree(const std::wstring& folder);

// Removes work folders not touched for maxAgeDays. Returns how many went.
int CleanOld(int maxAgeDays);

// The integrity level of a process (SECURITY_MANDATORY_LOW_RID = 0x1000 ...); 0 when unknown. For tests.
DWORD IntegrityOf(HANDLE process);

void SetRootForTests(const std::wstring& root);   // empty = back to WorkRoot

} // namespace Wincast::Engine::Sandbox
