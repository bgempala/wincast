#pragma once

#include <string>
#include <vector>

namespace Wincast::Engine::SearchHistory {

// What you searched for, newest first: the Up arrow in an empty search box brings it back (Settings > Search >
// Search history). Kept on this PC in search_history.txt; nothing is recorded while the setting is off.

constexpr size_t kMax = 50;

// A search that ended with something being opened. Ignored when history is off, for short or command-like text,
// and for text that looks like a password or key.
void Add(const std::wstring& query);
std::vector<std::wstring> Recent(size_t max = kMax);   // newest first
int Clear();                                           // returns how many were forgotten

// Pure helper (unit tested): whether a query is worth remembering
bool Worth(const std::wstring& query);
// Tests: another file (and forget what was loaded)
void SetFileForTests(const std::wstring& path);

} // namespace Wincast::Engine::SearchHistory
