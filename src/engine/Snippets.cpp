#include "engine/Snippets.h"
#include "Config.h"
#include "utils/ClipboardUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>

namespace Wincast::Engine::Snippets {

namespace {

constexpr size_t kMaxTyped = 32;

std::wstring Pad2(int v) {
    wchar_t buf[8];
    swprintf_s(buf, L"%02d", v);
    return buf;
}

bool EndsWithNoCase(const std::wstring& text, const std::wstring& tail) {
    if (tail.empty() || text.size() < tail.size()) return false;
    for (size_t i = 0; i < tail.size(); ++i) {
        if (towlower(text[text.size() - tail.size() + i]) != towlower(tail[i])) return false;
    }
    return true;
}

} // namespace

std::vector<Snippet> All() {
    std::vector<Snippet> out;
    for (const auto& s : ConfigManager::Instance().GetConfig().snippets) {
        if (s.trigger.size() >= 3 && !s.text.empty()) out.push_back({ s.trigger, s.text });
    }
    auto addBuiltIn = [&](const wchar_t* trigger, const wchar_t* text) {
        const std::wstring lower = Util::ToLowerW(trigger);
        for (const auto& s : out) {
            if (Util::ToLowerW(s.trigger) == lower) return; // yours wins
        }
        out.push_back({ trigger, text });
    };
    addBuiltIn(L":date", L"{date}");
    addBuiltIn(L":time", L"{time}");
    addBuiltIn(L":now", L"{datetime}");
    addBuiltIn(L":shrug", L"¯\\_(ツ)_/¯");
    return out;
}

std::wstring ExpandAt(const std::wstring& text, const SYSTEMTIME& now, const std::wstring& clipboard) {
    const std::wstring date = std::to_wstring(now.wYear) + L"-" + Pad2(now.wMonth) + L"-" + Pad2(now.wDay);
    const std::wstring time = Pad2(now.wHour) + L":" + Pad2(now.wMinute);

    std::wstring out;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == L'{') {
            size_t close = text.find(L'}', i);
            if (close != std::wstring::npos) {
                const std::wstring key = Util::ToLowerW(text.substr(i + 1, close - i - 1));
                const std::wstring* value = nullptr;
                std::wstring datetime;
                if (key == L"date") value = &date;
                else if (key == L"time") value = &time;
                else if (key == L"datetime") { datetime = date + L" " + time; value = &datetime; }
                else if (key == L"clipboard") value = &clipboard;
                if (value) {
                    out += *value;
                    i = close + 1;
                    continue;
                }
            }
        }
        out += text[i++];
    }
    return out;
}

std::wstring Expand(const std::wstring& text) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    const bool needsClipboard = Util::ToLowerW(text).find(L"{clipboard}") != std::wstring::npos;
    return ExpandAt(text, now, needsClipboard ? Util::GetClipboardText() : std::wstring());
}

void Matcher::Feed(wchar_t c) {
    m_typed += c;
    if (m_typed.size() > kMaxTyped) m_typed.erase(0, m_typed.size() - kMaxTyped);
}

void Matcher::Backspace() {
    if (!m_typed.empty()) m_typed.pop_back();
}

std::optional<Snippet> Matcher::Take(const std::vector<Snippet>& snippets, bool afterSpace) {
    if (afterSpace && (m_typed.empty() || m_typed.back() != L' ')) return std::nullopt;
    const std::wstring typed = afterSpace ? m_typed.substr(0, m_typed.size() - 1) : m_typed;
    const Snippet* best = nullptr;
    for (const auto& s : snippets) {
        if (s.trigger.empty() || !EndsWithNoCase(typed, s.trigger)) continue;
        // A trigger glued onto a word ("foo:date") is not a trigger
        const size_t before = typed.size() - s.trigger.size();
        if (before > 0 && iswalnum(typed[before - 1])) continue;
        if (!best || s.trigger.size() > best->trigger.size()) best = &s;
    }
    if (!best) return std::nullopt;
    Snippet found = *best;
    found.afterSpace = afterSpace;
    m_typed.clear();
    return found;
}

} // namespace Wincast::Engine::Snippets
