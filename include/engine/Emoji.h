#pragma once

#include <string>
#include <vector>

namespace Wincast::Engine::Emoji {

// Emoji & symbols picker: "emoji heart", "emoji" (the popular ones), ":fire", "symbol arrow", "symbols degree".
// Names come from Windows' own Unicode data (icu.dll, in every Windows 11), plus a few everyday words ("lol", "love",
// "thanks") and country flags. Nothing is stored and the exe carries no emoji table.

enum class Kind { Emoji, Symbol, Both };
// True for an emoji query; `words` gets what follows the prefix, `kind` what to look in
bool IsQuery(const std::wstring& query, std::wstring* words, Kind* kind);

struct Match {
    std::wstring text;   // what is pasted: "❤️", "→", "🇮🇳"
    std::wstring name;   // "Red heart", "Rightwards arrow", "Flag: India"
    bool symbol = false;
};
// The best matches for `words` (empty = the popular emoji), at most `max`
std::vector<Match> Search(const std::wstring& words, Kind kind, size_t max);

// False when Windows' Unicode data can't be loaded (only the built-in words and flags then)
bool Available();

} // namespace Wincast::Engine::Emoji
