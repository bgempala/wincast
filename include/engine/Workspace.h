#pragma once

// Project folders the user picked in Settings > AI (config ai_projects). Inside them the AI works like a developer:
// reads and searches everything, writes and edits files, and (when allowed) runs commands. Paths are checked after
// resolving "..", junctions and symbolic links, so nothing reaches outside a project through a link.

#include <optional>
#include <string>
#include <vector>

namespace Wincast::Engine::Workspace {

struct Project {
    std::wstring path;        // normalized, no trailing slash ("C:\Users\me\code\site")
    std::wstring name;        // the folder name ("site")
    bool commands = true;     // the AI may run commands here
};

// The configured projects (folders that exist), in Settings order
std::vector<Project> All();
bool Any();
void SetForTest(std::vector<Project> projects);   // tests; an empty list goes back to the config

// The real location of a path: full path, ".." resolved, links in the existing part followed. Empty when it isn't a
// local path (UNC, device paths, garbage).
std::wstring RealPath(const std::wstring& path);

// The project `path` is inside (or is), judged on its real location
std::optional<Project> Find(const std::wstring& path);
// A project by folder name or path ("site", "C:\code\site")
std::optional<Project> ByName(const std::wstring& nameOrPath);

// A tool's path argument made absolute: an absolute path as it is, a relative one inside `root` (the active project)
std::wstring Resolve(const std::wstring& arg, const std::wstring& root);

// Places inside a project the AI never touches: .git internals, files holding secrets, Wincast's own data. Returns why,
// or "" when the path is fine. `write` adds the places it may read but never change (lock files of package managers
// are fine to change; .git is not).
std::wstring Forbidden(const std::wstring& realPath, bool write);

// Folders a search skips: .git, node_modules, build output, virtual environments...
bool IsSkippedDir(const std::wstring& name);

// The project's instructions for the AI: WINCAST.md, else AGENTS.md, else CLAUDE.md at its root (up to 16 KB)
std::wstring Instructions(const std::wstring& root, std::wstring* fileName = nullptr);

} // namespace Wincast::Engine::Workspace
