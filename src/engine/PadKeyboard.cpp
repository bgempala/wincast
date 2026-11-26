#include "engine/PadKeyboard.h"
#include <algorithm>
#include <cwctype>

namespace Wincast::Engine::Pad::Keyboard {

namespace {

// Eight groups around the left stick, clockwise from up; in each, the right stick's up / right / down / left.
// Frequent letters sit in the first groups and on the easiest flicks.
const wchar_t* const kLetters[kGroups] = { L"etao", L"insr", L"hldc", L"umfp", L"gwyb", L"vkxj", L"qz.,", L"?!'-" };
const wchar_t* const kSymbols[kGroups] = { L"1234", L"5678", L"90@#", L"$%&*", L"()/:", L"+=_\"", L";<>\\", L"[]{}" };

// About three hundred of the most common English words, most common first
const wchar_t* const kCommon[] = {
    L"the", L"be", L"to", L"of", L"and", L"a", L"in", L"that", L"have", L"it", L"for", L"not", L"on", L"with", L"he", L"as",
    L"you", L"do", L"at", L"this", L"but", L"his", L"by", L"from", L"they", L"we", L"say", L"her", L"she", L"or", L"an", L"will",
    L"my", L"one", L"all", L"would", L"there", L"their", L"what", L"so", L"up", L"out", L"if", L"about", L"who", L"get", L"which",
    L"go", L"me", L"when", L"make", L"can", L"like", L"time", L"no", L"just", L"him", L"know", L"take", L"people", L"into", L"year",
    L"your", L"good", L"some", L"could", L"them", L"see", L"other", L"than", L"then", L"now", L"look", L"only", L"come", L"its",
    L"over", L"think", L"also", L"back", L"after", L"use", L"two", L"how", L"our", L"work", L"first", L"well", L"way", L"even",
    L"new", L"want", L"because", L"any", L"these", L"give", L"day", L"most", L"us", L"is", L"are", L"was", L"were", L"been",
    L"has", L"had", L"did", L"does", L"said", L"made", L"thing", L"many", L"here", L"where", L"why", L"very", L"through", L"down",
    L"should", L"still", L"find", L"thank", L"thanks", L"please", L"hello", L"yes", L"okay", L"sure", L"sorry", L"great", L"love",
    L"need", L"help", L"right", L"long", L"little", L"own", L"old", L"big", L"high", L"different", L"small", L"large", L"next",
    L"early", L"young", L"important", L"few", L"public", L"same", L"able", L"last", L"never", L"before", L"while", L"again",
    L"something", L"nothing", L"everything", L"someone", L"tomorrow", L"today", L"tonight", L"morning", L"evening", L"week",
    L"month", L"later", L"soon", L"always", L"maybe", L"really", L"actually", L"probably", L"already", L"around", L"another",
    L"between", L"under", L"against", L"during", L"without", L"within", L"along", L"following", L"across", L"behind", L"beyond",
    L"meeting", L"email", L"message", L"call", L"phone", L"video", L"music", L"movie", L"song", L"play", L"open", L"close",
    L"search", L"send", L"reply", L"read", L"write", L"watch", L"listen", L"start", L"stop", L"show", L"tell", L"ask", L"try",
    L"leave", L"put", L"mean", L"keep", L"let", L"begin", L"seem", L"turn", L"move", L"live", L"believe", L"bring", L"happen",
    L"home", L"house", L"world", L"life", L"hand", L"part", L"place", L"case", L"point", L"number", L"group", L"problem", L"fact",
    L"school", L"country", L"family", L"friend", L"friends", L"night", L"name", L"question", L"answer", L"idea", L"information",
    L"computer", L"file", L"files", L"folder", L"window", L"screen", L"picture", L"photo", L"document", L"project", L"team",
    L"weather", L"news", L"food", L"lunch", L"dinner", L"coffee", L"water", L"money", L"price", L"order", L"shop", L"store",
    L"game", L"games", L"youtube", L"google", L"windows", L"settings", L"download", L"update", L"install", L"wincast",
    L"what's", L"i'm", L"don't", L"can't", L"it's", L"that's", L"you're", L"i'll", L"won't", L"didn't", L"doesn't", L"isn't",
};

bool IsWordChar(wchar_t c) { return iswalpha(c) || c == L'\''; }

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

} // namespace

std::wstring Group(int group, bool symbols) {
    if (group < 0 || group >= kGroups) return {};
    return symbols ? kSymbols[group] : kLetters[group];
}

wchar_t Letter(int group, int dir, bool shift, bool symbols) {
    const std::wstring g = Group(group, symbols);
    if (dir < 0 || dir > 3 || g.size() < 4) return 0;
    wchar_t c = g[static_cast<size_t>(dir)];
    if (shift) c = static_cast<wchar_t>(towupper(c));
    return c;
}

void Typing::Typed(wchar_t c) {
    if (IsWordChar(c)) {
        if (m_word.size() < 40) m_word += c;
        return;
    }
    Learn(m_word);
    m_word.clear();
}

void Typing::Backspace() {
    if (!m_word.empty()) m_word.pop_back();
}

void Typing::Learn(const std::wstring& word) {
    const std::wstring w = Lower(word);
    if (w.size() < 3) return;
    m_learned.erase(std::remove(m_learned.begin(), m_learned.end(), w), m_learned.end());
    m_learned.insert(m_learned.begin(), w);   // the newest first
    if (m_learned.size() > 200) m_learned.pop_back();
}

std::vector<std::wstring> Typing::Suggest(size_t max) const {
    std::vector<std::wstring> out;
    const std::wstring prefix = Lower(m_word);
    if (prefix.empty()) return out;
    auto add = [&](const std::wstring& w) {
        if (out.size() >= max || w.size() <= prefix.size() || w.compare(0, prefix.size(), prefix) != 0) return;
        if (std::find(out.begin(), out.end(), w) == out.end()) out.push_back(w);
    };
    for (const auto& w : m_learned) add(w);   // your own words first: names, jargon
    for (const wchar_t* w : kCommon) add(w);
    return out;
}

std::wstring Completion(const std::wstring& word, const std::wstring& suggestion) {
    if (suggestion.size() <= word.size()) return {};
    std::wstring rest = suggestion.substr(word.size());
    // "Tod" + "ay": a capitalised start stays as typed; all caps continues in caps
    bool allCaps = word.size() > 1;
    for (wchar_t c : word) if (!iswupper(c)) allCaps = false;
    if (allCaps) for (auto& c : rest) c = static_cast<wchar_t>(towupper(c));
    return rest;
}

} // namespace Wincast::Engine::Pad::Keyboard
