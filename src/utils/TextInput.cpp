#include "utils/TextInput.h"
#include <algorithm>
#include <cwctype>

namespace Wincast::Util {

namespace {
    bool IsHigh(wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; }
    bool IsLow(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }
}

std::pair<size_t, size_t> TextInput::Selection() const {
    return { std::min(m_cursor, m_anchor), std::max(m_cursor, m_anchor) };
}

std::wstring TextInput::SelectedText() const {
    auto [s, e] = Selection();
    return m_text.substr(s, e - s);
}

void TextInput::Clear() {
    m_text.clear();
    m_cursor = m_anchor = 0;
    m_pendingHigh = 0;
}

void TextInput::SetText(std::wstring text) {
    m_text = std::move(text);
    m_cursor = m_anchor = m_text.size();
    m_pendingHigh = 0;
}

size_t TextInput::PrevBoundary(size_t pos) const {
    if (pos == 0) return 0;
    --pos;
    if (pos > 0 && IsLow(m_text[pos]) && IsHigh(m_text[pos - 1])) --pos;
    return pos;
}

size_t TextInput::NextBoundary(size_t pos) const {
    if (pos >= m_text.size()) return m_text.size();
    if (IsHigh(m_text[pos]) && pos + 1 < m_text.size() && IsLow(m_text[pos + 1])) return pos + 2;
    return pos + 1;
}

size_t TextInput::PrevWord(size_t pos) const {
    while (pos > 0 && iswspace(m_text[pos - 1])) --pos;
    while (pos > 0 && !iswspace(m_text[pos - 1])) --pos;
    return pos;
}

size_t TextInput::NextWord(size_t pos) const {
    while (pos < m_text.size() && !iswspace(m_text[pos])) ++pos;
    while (pos < m_text.size() && iswspace(m_text[pos])) ++pos;
    return pos;
}

void TextInput::MoveTo(size_t pos, bool extendSelection) {
    m_cursor = std::min(pos, m_text.size());
    if (!extendSelection) m_anchor = m_cursor;
}

bool TextInput::DeleteSelection() {
    if (!HasSelection()) return false;
    auto [s, e] = Selection();
    m_text.erase(s, e - s);
    m_cursor = m_anchor = s;
    return true;
}

bool TextInput::Insert(std::wstring_view text) {
    if (text.empty() && !HasSelection()) return false;
    DeleteSelection();
    m_text.insert(m_cursor, text);
    m_cursor += text.size();
    m_anchor = m_cursor;
    return true;
}

bool TextInput::InsertChar(wchar_t ch) {
    if (IsHigh(ch)) {
        m_pendingHigh = ch;
        return false;
    }
    if (IsLow(ch)) {
        if (m_pendingHigh == 0) return false; // orphaned low surrogate
        wchar_t pair[2] = { m_pendingHigh, ch };
        m_pendingHigh = 0;
        return Insert(std::wstring_view(pair, 2));
    }
    m_pendingHigh = 0;
    return Insert(std::wstring_view(&ch, 1));
}

bool TextInput::Backspace(bool byWord) {
    if (DeleteSelection()) return true;
    if (m_cursor == 0) return false;
    size_t start = byWord ? PrevWord(m_cursor) : PrevBoundary(m_cursor);
    m_text.erase(start, m_cursor - start);
    m_cursor = m_anchor = start;
    return true;
}

bool TextInput::Delete(bool byWord) {
    if (DeleteSelection()) return true;
    if (m_cursor >= m_text.size()) return false;
    size_t end = byWord ? NextWord(m_cursor) : NextBoundary(m_cursor);
    m_text.erase(m_cursor, end - m_cursor);
    m_anchor = m_cursor;
    return true;
}

void TextInput::MoveLeft(bool byWord, bool extendSelection) {
    if (!extendSelection && HasSelection()) {
        MoveTo(Selection().first, false);
        return;
    }
    MoveTo(byWord ? PrevWord(m_cursor) : PrevBoundary(m_cursor), extendSelection);
}

void TextInput::MoveRight(bool byWord, bool extendSelection) {
    if (!extendSelection && HasSelection()) {
        MoveTo(Selection().second, false);
        return;
    }
    MoveTo(byWord ? NextWord(m_cursor) : NextBoundary(m_cursor), extendSelection);
}

void TextInput::Home(bool extendSelection) { MoveTo(0, extendSelection); }
void TextInput::End(bool extendSelection) { MoveTo(m_text.size(), extendSelection); }

void TextInput::SelectAll() {
    m_anchor = 0;
    m_cursor = m_text.size();
}

} // namespace Wincast::Util
