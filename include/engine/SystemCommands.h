#pragma once

#include "Types.h"
#include <string>
#include <vector>

namespace Wincast::Engine::SystemCommands {

// Windows Settings pages ("bluetooth", "display"), admin tools ("task manager", "services") and
// system actions ("lock", "restart", "empty recycle bin", "dark mode"): one table, no running cost.
struct Entry {
    std::wstring id;                    // "lock", "settings:display"
    std::wstring title;
    std::wstring subtitle;
    std::wstring glyph;
    std::wstring group;                 // "Settings", "Tool", "System"
    std::vector<std::wstring> aliases;  // other things people type
    bool confirm = false;               // asks for a second Enter first (restart, shut down...)
};

const std::vector<Entry>& All();
const Entry* Find(const std::wstring& id);

// Entries whose title or aliases match what was typed, best first, as ready-made results ("sys:<id>").
std::vector<SearchResultItem> Match(const std::wstring& query, size_t maxResults);

// Runs the entry. False (with a reason) when Windows refused or the id is unknown.
bool Run(const std::wstring& id, std::wstring& error);

} // namespace Wincast::Engine::SystemCommands
