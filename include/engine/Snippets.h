#pragma once

#include <optional>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::Snippets {

// Type a trigger such as ":date" in any app and Wincast replaces it with the snippet's text.
// OFF by default. While it is on, Wincast keeps only the last few typed characters in memory (never written
// anywhere), forgets them on shortcuts, Enter, Tab, arrow keys and when you switch windows, and never expands
// inside terminals or password fields.
struct Snippet {
    std::wstring trigger;   // ":date"
    std::wstring text;      // may contain {date} {time} {datetime} {clipboard}
    bool afterSpace = false; // set by Matcher: the trigger was ended by a space, which is removed and typed again
};

// Built-in snippets (:date :time :now :shrug) plus the ones from config.json, the user's winning a clash.
std::vector<Snippet> All();

// {date} 2026-10-19, {time} 14:05, {datetime}, {clipboard}. Unknown braces stay as typed.
std::wstring ExpandAt(const std::wstring& text, const SYSTEMTIME& now, const std::wstring& clipboard);
std::wstring Expand(const std::wstring& text);   // now, and the real clipboard

// Remembers the last typed characters and says when one of them ends in a trigger.
class Matcher {
public:
    void Reset() { m_typed.clear(); }
    void Feed(wchar_t c);
    void Backspace();
    size_t Length() const { return m_typed.size(); }

    // When the typed text ends with a trigger (not glued to a longer word before it) returns that snippet and
    // forgets what was typed. Longer triggers are tried first. Case does not matter.
    // afterSpace (Settings > Snippets > Expand: After a space): only a trigger followed by a space counts, so
    // words that start with a trigger can still be typed.
    std::optional<Snippet> Take(const std::vector<Snippet>& snippets, bool afterSpace = false);

private:
    std::wstring m_typed;
};

} // namespace Wincast::Engine::Snippets
