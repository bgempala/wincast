#pragma once

#include "Types.h"
#include <string>
#include <vector>

namespace Wincast::Engine {

// Groups search results under headings: the top hit stays first as "Best match", the rest are
// ordered by group (Results, Apps & files, Settings, System, Window, Wincast, Ask & search),
// keeping their ranked order inside each group. Lists of fewer than three rows get no headings.
// Running it again on its own output changes nothing.
void GroupResults(std::vector<SearchResultItem>& results);

// Removes the headings (lists that are not search results: the writing menu, folder jump, suggestions).
void ClearSections(std::vector<SearchResultItem>& results);

// The heading a row would get after the top hit.
std::wstring SectionFor(const SearchResultItem& item);

} // namespace Wincast::Engine
