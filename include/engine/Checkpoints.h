#pragma once

// The safety net under the AI's project work: before a file is written, edited or deleted its original is copied
// aside, and before a command that may change files in a git repository the working tree is snapshotted
// (git stash create, which changes nothing). "Undo this task" puts everything back in reverse order. Kept in
// %LOCALAPPDATA%\Wincast\checkpoints\<task>\ for 14 days (2 GB at most).

#include <string>
#include <vector>

namespace Wincast::Engine::Checkpoints {

std::wstring Root();
void SetRootForTest(const std::wstring& root);   // empty = back to the real folder

// A new task id ("20261127-153012-ab12-3"): sortable by time
std::wstring NewTaskId(const std::wstring& chat, int turn);

// Before changing `file` (it may not exist yet: undo then removes it). Once per file per task.
bool SaveFile(const std::wstring& task, const std::wstring& file, std::wstring& error);
// Before a command that may change files under `repoRoot` (a git repository). False (and nothing saved) when git
// isn't available or it isn't a repository.
bool SaveRepo(const std::wstring& task, const std::wstring& repoRoot, std::wstring& error);
bool HasCheckpoints(const std::wstring& task);
bool WasUndone(const std::wstring& task);

struct UndoReport {
    int restored = 0;          // files put back as they were
    int removed = 0;           // files the AI made, moved to the Recycle Bin
    std::vector<std::wstring> problems;
    std::wstring Summary() const;
};
UndoReport Undo(const std::wstring& task);

// Old tasks out: older than maxDays, then the oldest until the rest fit maxBytes
void Prune(int maxDays = 14, unsigned long long maxBytes = 2ull * 1024 * 1024 * 1024);

// Moves a file or folder to the Recycle Bin (never deletes permanently). False when Windows refused.
bool Recycle(const std::wstring& path, std::wstring& error);

} // namespace Wincast::Engine::Checkpoints
