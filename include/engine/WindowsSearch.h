#pragma once

#include "Types.h"
#include <functional>
#include <string>
#include <vector>

namespace Wincast::Engine::WindowsSearch {

enum class Mode {
    Name,      // file and folder names
    Content    // text inside documents ("find invoice march")
};

// Asks the index Windows already keeps (the same one File Explorer search uses), so Wincast holds no
// file list of its own. Only indexed locations are covered. Returns nothing when the Windows Search
// service is off. Blocks for the length of the query.
//
// NOTE: talking to the index loads OLE DB, which costs ~25 MB that the process never gives back.
// The launcher itself therefore never calls this: it uses SearchInHelper.
std::vector<SearchResultItem> Search(const std::wstring& query, Mode mode, size_t maxResults);

// Same answer, produced by a short-lived copy of Wincast.exe (`--search-index`), so the memory of the
// OLE DB machinery goes away with that process. `shouldAbort` is polled while waiting: a newer
// keystroke cancels the old query. Needs Wincast.exe next to the running executable.
std::vector<SearchResultItem> SearchInHelper(const std::wstring& query, Mode mode, size_t maxResults,
                                             const std::function<bool()>& shouldAbort = {});

// Entry point of the helper process: runs the query and writes the hits to stdout. Returns the exit code.
int HelperMain(const std::wstring& modeName, size_t maxResults, const std::wstring& query);

// "find invoice march" -> true, text = "invoice march".
bool IsContentQuery(const std::wstring& trimmedQuery, std::wstring* text = nullptr);

// The SQL for a query, exposed for tests. Quotes are doubled and anything that isn't a word is dropped.
std::wstring BuildSql(const std::wstring& query, Mode mode, size_t maxResults);

// One hit as it travels from the helper to the launcher (tab separated: path, name, type).
std::wstring EncodeHit(const std::wstring& path, const std::wstring& name, const std::wstring& type);
bool DecodeHit(const std::wstring& line, std::wstring& path, std::wstring& name, std::wstring& type);

} // namespace Wincast::Engine::WindowsSearch
