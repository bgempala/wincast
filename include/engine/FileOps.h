#pragma once

#include "engine/MediaProbe.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::FileOps {

// File work the AI may do, with limits that hold whatever model or program asks (Wincast's own chat, Claude Code
// or any other MCP client): files are listed, sorted, moved, renamed, copied and new folders / text files created,
// but never deleted or overwritten, never outside the user's personal folders (plus folders they add), never inside
// code repositories or system folders, never through links that point elsewhere. Every change is written to an
// undo journal first, so the last change can be put back.

enum class Kind { Any, Video, Image, Audio, Document, Archive, Program, Folder, Other };

Kind KindOf(const std::wstring& path, bool isFolder);
Kind KindFromWord(const std::wstring& word);      // "videos", "photo", "pdf"... -> Kind (Any when unknown)
const wchar_t* KindLabel(Kind kind);              // "Videos", "Images"... (also the folder names sort_files makes)

struct Filter {
    Kind kind = Kind::Any;
    std::wstring orientation;                     // "vertical", "horizontal", "square" (videos and pictures) or empty
    std::vector<std::wstring> extensions;         // ".mp4" (lower case)
    std::wstring nameContains;                    // lower case
    double minMb = -1, maxMb = -1;
    double olderThanDays = -1, newerThanDays = -1;
    double minSeconds = -1, maxSeconds = -1;      // video length
    bool recursive = false;                       // look in subfolders too (at most 4 levels)
    // The order of a listing, over everything that matched before it is cut to size: "largest", "smallest", "newest",
    // "oldest", or empty (folders first, then by name). A 2,000-file Downloads cut to its first names hid the biggest file.
    std::wstring sortBy;
};

struct Entry {
    std::wstring path;
    bool folder = false;
    uint64_t bytes = 0;
    long long modified = 0;                       // Unix seconds
    Kind kind = Kind::Other;
    MediaProbe::Info media;                       // read only when needed (orientation / length / list_folder)
};

// ---- Guardrails -------------------------------------------------------------------------------------------------

struct Check {
    bool ok = true;
    std::wstring reason;                          // why not, for the user and the model
};

// Absolute path with backslashes and no trailing slash; %VARS% and ~ expanded; "Downloads", "Videos\Clips" and the
// other personal folder names resolve to the user's folders. Empty when it can't be made a local path.
std::wstring Normalize(const std::wstring& path);

// Reading file contents: refused for key and password stores (.ssh, browser profiles, credential files, *.pem...).
Check CanRead(const std::wstring& path);
// Changing (moving, renaming, the source or destination of a copy, creating): only inside the personal folders and
// the extra allowed folders; never system folders, program folders, AppData, repositories, links or drive roots.
// `asDestination` allows the personal folder itself as a destination (you can move into Downloads, not move Downloads).
Check CanChange(const std::wstring& path, bool asDestination = false);
std::vector<std::wstring> PersonalRoots();        // Desktop, Documents, Downloads, Pictures, Videos, Music, OneDrive + extra
// The extra folders the AI may change (config ai_folders). Called at startup and when settings change.
void SetExtraRoots(std::vector<std::wstring> folders);
bool IsInsideRepository(const std::wstring& path, std::wstring* repoRoot = nullptr);

// ---- Looking ----------------------------------------------------------------------------------------------------

struct Listing {
    std::vector<Entry> entries;                   // up to maxEntries, folders first, then by name
    size_t matched = 0;                           // how many matched in all
    size_t scanned = 0;
    std::map<Kind, size_t> kindCounts;            // of everything that matched (not just `entries`)
    uint64_t totalBytes = 0;                      // size of the matching files (folders' contents count when recursive)
    bool scanLimitHit = false;                    // stopped at 20,000 items: the counts are a lower bound
    std::wstring error;
};
Listing List(const std::wstring& folder, const Filter& filter, size_t maxEntries, bool readMedia);

// ---- Changing -----------------------------------------------------------------------------------------------------

struct Op {
    enum class Type { CreateFolder, Move, Copy, CreateFile, Import } type = Type::Move;   // Import: out of the sandbox's work folder
    std::wstring from, to;                        // CreateFolder / CreateFile: `to` only
    bool folder = false;
    uint64_t bytes = 0;
};

struct Plan {
    std::vector<Op> ops;
    std::wstring error;                           // nothing will be done, and why
    std::wstring summary;                         // "Move 34 files: 20 → Vertical, 14 → Horizontal"
    std::vector<std::wstring> notes;              // "2 videos skipped: their size couldn't be read"
    std::wstring textContent;                     // CreateFile: what to write
    size_t Items() const;                         // moves + copies + new files (new folders don't count)
    bool MovesFolders() const;
};

// Limits (also used by the permission rules)
constexpr size_t kMaxItemsPerPlan = 1000;
constexpr size_t kAutoRunMaxItems = 5;            // Auto mode runs smaller changes without asking
constexpr uint64_t kMaxCopyBytes = 10ull * 1024 * 1024 * 1024;
constexpr size_t kMaxTextFileBytes = 1024 * 1024;

// by: "orientation" (Vertical / Horizontal / Square), "type" (Videos / Images / Documents...), "extension" (MP4, PDF),
// "month" (2026-11), "year" (2026). Subfolders are made inside `folder`.
Plan PlanSort(const std::wstring& folder, const std::wstring& by, const Filter& filter);
// Everything in `folder` matching `filter` -> `toFolder` (a name inside `folder`, or a full path).
Plan PlanOrganize(const std::wstring& folder, const Filter& filter, const std::wstring& toFolder);
Plan PlanMove(const std::vector<std::wstring>& paths, const std::wstring& toFolder);
Plan PlanCopy(const std::vector<std::wstring>& paths, const std::wstring& toFolder);
Plan PlanRename(const std::wstring& path, const std::wstring& newName);
Plan PlanCreateFolder(const std::wstring& path);
Plan PlanCreateTextFile(const std::wstring& path, const std::wstring& text);
// Results of the sandboxed command line -> a personal folder. `paths` are file names inside `workFolder` (or full
// paths in it); empty or "*" means every file directly in it. Only plain files (no links, no programs or scripts);
// they keep nothing of the sandbox's low-integrity label once moved. Undo puts them back in the work folder.
Plan PlanImport(const std::vector<std::wstring>& paths, const std::wstring& workFolder, const std::wstring& toFolder);

struct Applied {
    bool ok = false;
    size_t done = 0, failed = 0;
    std::wstring message;                         // "Moved 34 files (Ctrl+Z in the chat undoes it)"
    std::wstring firstError;
};
// Checks every step again just before doing it; never replaces an existing file (picks "name (2).ext").
Applied Apply(const Plan& plan, const std::wstring& label);

// Puts the last journalled change back (moves and renames reversed, folders it made removed if still empty;
// copies and new files are left, since nothing is ever deleted).
Applied UndoLast();
std::wstring LastChangeLabel();                   // empty when there is nothing to undo
void SetJournalFolderForTests(const std::wstring& folder);

// Pure helpers (unit tested)
std::wstring UniqueName(const std::wstring& wantedPath);   // "a.mp4" -> "a (2).mp4" while taken
std::wstring SafeFolderName(const std::wstring& name);     // strips \ / : * ? " < > | and dots at the ends
std::vector<std::wstring> ParsePathList(const std::wstring& text);  // JSON array, or one path per line / ';'

} // namespace Wincast::Engine::FileOps
