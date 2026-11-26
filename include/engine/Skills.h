#pragma once

#include "Types.h"
#include <string>
#include <vector>

namespace Wincast::Engine::Skills {

// Your own commands, one small JSON file each in %APPDATA%\Wincast\skills (or a "skills" folder next to
// Wincast.exe). Type the trigger word, then what to pass in:   "amz red shoes"   "tr good morning"
//
//   { "name": "Search Amazon", "trigger": "amz", "type": "open_url", "target": "https://www.amazon.in/s?k={query}", "icon": "🛒" }
//
// type: open_url (the query is URL-encoded into {query}), open (a file, folder or program), run (program in
//       "target" with "args", {query} filled in), copy (puts the text in "target" on the clipboard) or
//       ai_prompt (sends "target" to the local AI, {query} filled in).
// A file may hold one skill or an array of them. Nothing is loaded until the first search.
struct Skill {
    std::wstring name;
    std::wstring trigger;      // lower-case, no spaces
    std::wstring type;
    std::wstring target;
    std::wstring args;
    std::wstring subtitle;
    std::wstring icon;
};

// Reads skill JSON: a single object or an array. Entries without a name, trigger or valid type are skipped.
std::vector<Skill> ParseSkills(const std::string& json);

// (Re)reads the skill folders.
void Load();
const std::vector<Skill>& All();

// "amz red shoes" -> the Amazon skill with query "red shoes". At most one result per matching trigger.
std::vector<SearchResultItem> Match(const std::wstring& query);

// Fills {query} into `text`. With urlEncode the query is percent-encoded (for web addresses).
std::wstring Fill(const std::wstring& text, const std::wstring& query, bool urlEncode);

// Runs the skill behind a result from Match() (id "skill:<index>", the query in executionArg).
// For ai_prompt skills nothing runs here: wantsChat is set and aiPrompt holds the text for the caller to send.
// False with a reason on failure.
bool Run(const SearchResultItem& item, bool& wantsChat, std::wstring& aiPrompt, std::wstring& error);

} // namespace Wincast::Engine::Skills
