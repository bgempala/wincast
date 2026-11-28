#pragma once

// The AI's developer tools for project folders: open_project, read, glob, grep, write, edit, multi_edit, delete_file,
// run, run_output, run_stop, todo and undo_task. Offered when the user has added at least one project in Settings > AI.
// Every step is decided by the Guardian (rules, risk rating, taint, intent check, mode); every file change is
// checkpointed first so a whole task can be undone.

#include "engine/AiTools.h"
#include "engine/Guardian.h"
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace Wincast::Engine::Code {

struct Todo {
    std::wstring text;
    std::wstring status;   // "pending", "in_progress", "done"
};

// What the AI's project work keeps for the whole chat (shared between the UI and the worker thread)
struct Session {
    std::mutex m;
    std::wstring chatId;
    int turn = 0;
    std::wstring task;                       // the checkpoint id of the current request
    std::vector<std::wstring> tasks;         // tasks that changed something, oldest first
    std::wstring project;                    // the active project's folder
    std::set<std::wstring> announced;        // projects whose instructions the model has been given
    std::vector<Todo> todos;
    std::set<std::wstring> readFiles;        // real paths (lower case) read in this chat: edit and overwrite need one
    std::wstring request;                    // the user's latest request (for the intent check)
    std::vector<std::wstring> steps;         // this request's steps so far
    std::map<std::wstring, Guardian::IntentAnswer> intentCache;

    // A new request from the user
    void BeginTask(const std::wstring& userRequest);
    std::vector<Todo> Todos();
    std::wstring Project();
};

bool IsCodeTool(const std::wstring& name);
bool IsReadOnlyCodeTool(const std::wstring& name);
// The tools' definitions (a JSON array without brackets' surroundings: "{...},{...}"), empty when no project is set
std::string DefinitionsFragment();
// The project part of the system prompt, empty when no project is set
std::wstring PromptSection();

Ai::Tools::Decision Classify(const Ai::Tools::Call& call, const Ai::Tools::Context& ctx, Ai::Tools::Mode mode);
Ai::Tools::Result Execute(const Ai::Tools::Call& call, Ai::Tools::Context& ctx);
std::wstring Describe(const Ai::Tools::Call& call);

// ---- Pieces, unit-tested ----
// Glob matching on a relative path with "/" or "\": *, ?, ** (any folders), {a,b}
bool GlobMatch(const std::wstring& pattern, const std::wstring& relPath);
// Exact-text replacement: how many times `oldText` occurs; replaced only when it's once (or replaceAll)
struct EditOutcome {
    bool ok = false;
    int count = 0;
    std::wstring text;
    std::wstring error;
};
EditOutcome ApplyEdit(const std::wstring& content, const std::wstring& oldText, const std::wstring& newText, bool replaceAll);
// A short line diff for the chat ("- old" / "+ new" lines, at most maxLines)
std::wstring LineDiff(const std::wstring& before, const std::wstring& after, size_t maxLines = 40);

} // namespace Wincast::Engine::Code
