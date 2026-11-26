#pragma once

// Typing with the controller: a two-stick radial keyboard (an original layout). The left stick points at one of
// eight groups of four characters; flicking the right stick up / right / down / left types that character of the
// group. Two thumbs at once was the fastest controller method in published studies (8.6 words a minute for
// newcomers, 15.9 after practice). Word suggestions come from a list of common English words plus the words typed
// in this session (kept in memory only). Pure logic, tested.

#include <string>
#include <vector>

namespace Wincast::Engine::Pad::Keyboard {

constexpr int kGroups = 8;

// The four characters of a group (0 = up, then clockwise), letters or the symbols page
std::wstring Group(int group, bool symbols);
// The character a flick types: dir 0 up, 1 right, 2 down, 3 left; upper case with shift. 0 when none.
wchar_t Letter(int group, int dir, bool shift, bool symbols);

// The word being typed: letters since the last space or punctuation
class Typing {
public:
    void Typed(wchar_t c);       // a character went into the app
    void Backspace();
    void Clear() { m_word.clear(); }
    const std::wstring& Word() const { return m_word; }
    // Remembers a finished word for suggestions (this session only)
    void Learn(const std::wstring& word);
    // Up to `max` completions of the current word, best first (common words, then words used in this session)
    std::vector<std::wstring> Suggest(size_t max = 3) const;
private:
    std::wstring m_word;
    std::vector<std::wstring> m_learned;
};

// The characters still to type to complete `word` into `suggestion`, keeping the case of what was typed
std::wstring Completion(const std::wstring& word, const std::wstring& suggestion);

} // namespace Wincast::Engine::Pad::Keyboard
