#pragma once

#include <string>
#include <string_view>
#include <utility>

namespace Wincast::Util {

// Single-line text editing model: caret, selection, word movement and
// surrogate-pair aware editing. UI-free so it can be unit tested.
class TextInput {
public:
    const std::wstring& Text() const { return m_text; }
    bool Empty() const { return m_text.empty(); }
    size_t Cursor() const { return m_cursor; }

    bool HasSelection() const { return m_cursor != m_anchor; }
    std::pair<size_t, size_t> Selection() const; // [start, end)
    std::wstring SelectedText() const;

    void Clear();
    void SetText(std::wstring text); // caret moves to the end

    // Returns true when the text changed.
    bool Insert(std::wstring_view text);
    bool InsertChar(wchar_t ch); // pairs up UTF-16 surrogates delivered by WM_CHAR
    bool Backspace(bool byWord = false);
    bool Delete(bool byWord = false);
    bool DeleteSelection();

    void MoveLeft(bool byWord = false, bool extendSelection = false);
    void MoveRight(bool byWord = false, bool extendSelection = false);
    void Home(bool extendSelection = false);
    void End(bool extendSelection = false);
    void SelectAll();

private:
    size_t PrevBoundary(size_t pos) const;
    size_t NextBoundary(size_t pos) const;
    size_t PrevWord(size_t pos) const;
    size_t NextWord(size_t pos) const;
    void MoveTo(size_t pos, bool extendSelection);

    std::wstring m_text;
    size_t m_cursor = 0;
    size_t m_anchor = 0;
    wchar_t m_pendingHigh = 0;
};

} // namespace Wincast::Util
