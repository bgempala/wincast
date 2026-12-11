#include "engine/Emoji.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <map>
#include <mutex>
#include <set>

namespace Wincast::Engine::Emoji {

namespace {

// From Windows' icu.dll (unversioned exports). Property ids from the SDK's icu.h.
using CharNameFn = int32_t(__cdecl*)(int32_t code, int choice, char* buffer, int32_t length, int* error);
using HasPropFn = int8_t(__cdecl*)(int32_t code, int property);
constexpr int kEmoji = 57, kEmojiPresentation = 58, kEmojiModifier = 59, kEmojiComponent = 61, kRegionalIndicator = 62;

struct Entry {
    std::wstring text, name, lower;
    std::wstring bare;                 // text without the colour selector (U+FE0F), to compare
    std::vector<std::wstring> words;   // the name's words, lower case
    bool symbol = false;
};

std::vector<std::wstring> WordsOf(const std::wstring& lower);

struct Data {
    bool icu = false;
    std::vector<Entry> entries;
};

std::wstring FromCodePoint(int32_t cp) {
    if (cp < 0x10000) return std::wstring(1, static_cast<wchar_t>(cp));
    cp -= 0x10000;
    return { static_cast<wchar_t>(0xD800 + (cp >> 10)), static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)) };
}

std::wstring StripVariation(std::wstring s) {
    s.erase(std::remove(s.begin(), s.end(), L'️'), s.end());
    return s;
}

std::wstring Flag(const char* iso) {
    return FromCodePoint(0x1F1E6 + (iso[0] - 'A')) + FromCodePoint(0x1F1E6 + (iso[1] - 'A'));
}

// Everyday words that aren't in the Unicode names
const std::vector<std::pair<const wchar_t*, std::vector<const wchar_t*>>>& Keywords() {
    static const std::vector<std::pair<const wchar_t*, std::vector<const wchar_t*>>> words = {
        { L"love", { L"❤️", L"😍", L"🥰", L"😘", L"💕" } }, { L"lol", { L"😂", L"🤣", L"😆" } }, { L"haha", { L"😂", L"🤣", L"😆" } },
        { L"laugh", { L"😂", L"🤣", L"😆" } }, { L"happy", { L"😊", L"😀", L"😄" } }, { L"smile", { L"😊", L"🙂", L"😀" } },
        { L"sad", { L"😢", L"😭", L"😞" } }, { L"cry", { L"😭", L"😢" } }, { L"angry", { L"😠", L"😡", L"🤬" } }, { L"mad", { L"😠", L"😡" } },
        { L"ok", { L"👌", L"👍" } }, { L"yes", { L"👍", L"✅" } }, { L"no", { L"👎", L"❌" } }, { L"thanks", { L"🙏" } },
        { L"thank you", { L"🙏" } }, { L"please", { L"🙏" } }, { L"pray", { L"🙏" } }, { L"party", { L"🎉", L"🥳", L"🎊" } },
        { L"celebrate", { L"🎉", L"🥳", L"🎊" } }, { L"congrats", { L"🎉", L"👏", L"🥳" } }, { L"lit", { L"🔥" } }, { L"hot", { L"🔥", L"🥵" } },
        { L"cool", { L"😎", L"🆒" } }, { L"think", { L"🤔" } }, { L"hmm", { L"🤔" } }, { L"wow", { L"😮", L"🤯", L"😲" } },
        { L"omg", { L"😱", L"😮", L"🤯" } }, { L"shock", { L"😱", L"😲" } }, { L"wink", { L"😉" } }, { L"clap", { L"👏" } },
        { L"money", { L"💰", L"💵", L"🤑" } }, { L"cash", { L"💵", L"💰" } }, { L"done", { L"✅", L"✔️" } }, { L"tick", { L"✅", L"✔️" } },
        { L"check", { L"✅", L"✔️" } }, { L"eyes", { L"👀" } }, { L"look", { L"👀" } }, { L"dead", { L"💀", L"😵" } },
        { L"launch", { L"🚀" } }, { L"ship", { L"🚀", L"🚢" } }, { L"100", { L"💯" } }, { L"perfect", { L"💯", L"👌" } },
        { L"magic", { L"✨", L"🪄" } }, { L"strong", { L"💪" } }, { L"flex", { L"💪" } }, { L"hi", { L"👋" } }, { L"hello", { L"👋" } },
        { L"bye", { L"👋" } }, { L"shrug", { L"🤷" } }, { L"facepalm", { L"🤦" } }, { L"tired", { L"😴", L"😩" } }, { L"sick", { L"🤒", L"🤢" } },
        { L"birthday", { L"🎂", L"🎉", L"🎁" } }, { L"gift", { L"🎁" } }, { L"present", { L"🎁" } }, { L"cheers", { L"🍻", L"🥂" } },
        { L"weather", { L"☀️", L"⛅", L"🌧️" } }, { L"idea", { L"💡" } }, { L"music", { L"🎵", L"🎶" } }, { L"phone", { L"📱", L"☎️" } },
        { L"computer", { L"💻", L"🖥️" } }, { L"laptop", { L"💻" } }, { L"mail", { L"📧", L"✉️" } }, { L"email", { L"📧", L"✉️" } },
        { L"car", { L"🚗" } }, { L"plane", { L"✈️" } }, { L"flight", { L"✈️" } }, { L"travel", { L"✈️", L"🧳" } }, { L"home", { L"🏠" } },
        { L"game", { L"🎮" } }, { L"controller", { L"🎮" } }, { L"gaming", { L"🎮", L"🕹️" } }, { L"warning", { L"⚠️" } },
        { L"heart", { L"❤️" } }, { L"kiss", { L"😘", L"💋" } }, { L"poop", { L"💩" } }, { L"sleep", { L"😴", L"💤" } },
    };
    return words;
}

// "flag india", "india": the country flags people reach for most
const std::vector<std::pair<const wchar_t*, const char*>>& Countries() {
    static const std::vector<std::pair<const wchar_t*, const char*>> c = {
        { L"India", "IN" }, { L"United States", "US" }, { L"USA", "US" }, { L"United Kingdom", "GB" }, { L"UK", "GB" },
        { L"Canada", "CA" }, { L"Australia", "AU" }, { L"New Zealand", "NZ" }, { L"Ireland", "IE" }, { L"Germany", "DE" },
        { L"France", "FR" }, { L"Spain", "ES" }, { L"Italy", "IT" }, { L"Portugal", "PT" }, { L"Netherlands", "NL" },
        { L"Belgium", "BE" }, { L"Switzerland", "CH" }, { L"Austria", "AT" }, { L"Sweden", "SE" }, { L"Norway", "NO" },
        { L"Denmark", "DK" }, { L"Finland", "FI" }, { L"Poland", "PL" }, { L"Ukraine", "UA" }, { L"Russia", "RU" },
        { L"Turkey", "TR" }, { L"Greece", "GR" }, { L"Israel", "IL" }, { L"Egypt", "EG" }, { L"South Africa", "ZA" },
        { L"Nigeria", "NG" }, { L"Kenya", "KE" }, { L"UAE", "AE" }, { L"United Arab Emirates", "AE" }, { L"Saudi Arabia", "SA" },
        { L"Pakistan", "PK" }, { L"Bangladesh", "BD" }, { L"Sri Lanka", "LK" }, { L"Nepal", "NP" }, { L"China", "CN" },
        { L"Japan", "JP" }, { L"South Korea", "KR" }, { L"Korea", "KR" }, { L"Singapore", "SG" }, { L"Malaysia", "MY" },
        { L"Indonesia", "ID" }, { L"Thailand", "TH" }, { L"Vietnam", "VN" }, { L"Philippines", "PH" }, { L"Brazil", "BR" },
        { L"Argentina", "AR" }, { L"Mexico", "MX" }, { L"Chile", "CL" }, { L"Colombia", "CO" }, { L"European Union", "EU" },
    };
    return c;
}

const Data& Load() {
    static Data data;
    static std::once_flag once;
    std::call_once(once, [] {
        std::vector<Entry>& all = data.entries;
        HMODULE icu = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto charName = icu ? reinterpret_cast<CharNameFn>(GetProcAddress(icu, "u_charName")) : nullptr;
        auto hasProp = icu ? reinterpret_cast<HasPropFn>(GetProcAddress(icu, "u_hasBinaryProperty")) : nullptr;
        data.icu = charName && hasProp;
        auto nameOf = [&](int32_t cp) -> std::wstring {
            char buf[160];
            int error = 0;
            const int32_t n = charName(cp, 0, buf, static_cast<int32_t>(sizeof(buf)), &error);
            if (error > 0 || n <= 0) return {};
            std::wstring name;
            for (int32_t i = 0; i < n && i < static_cast<int32_t>(sizeof(buf)); ++i) name += static_cast<wchar_t>(towlower(static_cast<unsigned char>(buf[i])));
            if (!name.empty()) name[0] = static_cast<wchar_t>(towupper(name[0]));
            return name;
        };
        auto add = [&](std::wstring text, std::wstring name, bool symbol) {
            Entry e;
            e.lower = Util::ToLowerW(name);
            e.words = WordsOf(e.lower);
            e.bare = StripVariation(text);
            e.text = std::move(text);
            e.name = std::move(name);
            e.symbol = symbol;
            all.push_back(std::move(e));
        };
        if (data.icu) {
            // Emoji: single code points with the Emoji property (sequences such as families come from their parts)
            for (int32_t cp = 0xA9; cp <= 0x1FAFF; ++cp) {
                if (!hasProp(cp, kEmoji)) continue;
                if (hasProp(cp, kEmojiModifier) || hasProp(cp, kRegionalIndicator) || hasProp(cp, kEmojiComponent)) continue;
                std::wstring name = nameOf(cp);
                if (name.empty()) continue;
                const bool colour = hasProp(cp, kEmojiPresentation) != 0;
                add(FromCodePoint(cp) + (colour ? L"" : L"️"), std::move(name), false);   // FE0F asks for the colour form
            }
            // Symbols: arrows, maths, currency, punctuation, Greek letters, shapes, technical keys (⌘ ⏎)
            static const std::pair<int32_t, int32_t> ranges[] = {
                { 0x00A1, 0x00BF }, { 0x00D7, 0x00D7 }, { 0x00F7, 0x00F7 }, { 0x0391, 0x03C9 }, { 0x2010, 0x2027 }, { 0x2030, 0x205E },
                { 0x2070, 0x209C }, { 0x20A0, 0x20C0 }, { 0x2100, 0x214F }, { 0x2150, 0x218B }, { 0x2190, 0x21FF }, { 0x2200, 0x22FF },
                { 0x2300, 0x23FF }, { 0x2460, 0x24FF }, { 0x25A0, 0x25FF }, { 0x2600, 0x26FF }, { 0x2700, 0x27BF }, { 0x27F0, 0x27FF },
            };
            for (const auto& [lo, hi] : ranges) {
                for (int32_t cp = lo; cp <= hi; ++cp) {
                    if (cp == 0x00AD || hasProp(cp, kEmojiPresentation)) continue;   // soft hyphen; colour emoji are listed above
                    std::wstring name = nameOf(cp);
                    if (name.empty()) continue;
                    add(FromCodePoint(cp), std::move(name), true);
                }
            }
        }
        for (const auto& [country, iso] : Countries()) add(Flag(iso), std::wstring(L"Flag: ") + country, false);
    });
    return data;
}

// The words of a name, split at spaces, hyphens and colons
std::vector<std::wstring> WordsOf(const std::wstring& lower) {
    std::vector<std::wstring> words;
    std::wstring w;
    for (wchar_t c : lower + L" ") {
        if (c == L' ' || c == L'-' || c == L':') { if (!w.empty()) words.push_back(w); w.clear(); }
        else w += c;
    }
    return words;
}

} // namespace

bool IsQuery(const std::wstring& query, std::wstring* words, Kind* kind) {
    const std::wstring q = Util::TrimW(query);
    const std::wstring lower = Util::ToLowerW(q);
    struct Prefix { const wchar_t* text; Kind kind; };
    for (const Prefix& p : { Prefix{ L"emojis", Kind::Emoji }, Prefix{ L"emoji", Kind::Emoji }, Prefix{ L"symbols", Kind::Symbol },
                             Prefix{ L"symbol", Kind::Symbol } }) {
        const std::wstring k = p.text;
        if (lower == k || lower.rfind(k + L" ", 0) == 0) {
            if (words) *words = Util::TrimW(q.substr(k.size()));
            if (kind) *kind = p.kind;
            return true;
        }
    }
    // ":fire" (at least two letters, and not a time like ":30")
    if (q.size() >= 3 && q[0] == L':' && iswalpha(q[1]) && iswalpha(q[2])) {
        if (words) *words = Util::TrimW(q.substr(1));
        if (kind) *kind = Kind::Both;
        return true;
    }
    return false;
}

bool Available() { return Load().icu; }

std::vector<Match> Search(const std::wstring& wordsIn, Kind kind, size_t max) {
    const Data& data = Load();
    const auto& all = data.entries;
    auto wanted = [&](const Entry& e) { return kind == Kind::Both || (kind == Kind::Symbol) == e.symbol; };
    auto nameFor = [&](const std::wstring& text) -> const Entry* {
        const std::wstring bare = StripVariation(text);
        for (const auto& e : all) if (e.bare == bare) return &e;
        return nullptr;
    };
    std::vector<Match> out;
    std::set<std::wstring> seen;
    auto push = [&](const std::wstring& text, const std::wstring& name, bool symbol) {
        if (out.size() >= max || !seen.insert(StripVariation(text)).second) return;
        out.push_back({ text, name, symbol });
    };

    const std::wstring words = Util::ToLowerW(Util::TrimW(wordsIn));
    if (words.empty()) {
        static const wchar_t* popularEmoji[] = { L"😂", L"❤️", L"🤣", L"👍", L"😭", L"🙏", L"😘", L"🥰", L"😍", L"😊", L"🎉", L"🔥",
                                                 L"😁", L"💕", L"🥺", L"😅", L"✨", L"👀", L"😎", L"💯", L"🤔", L"👏", L"😢", L"🙌",
                                                 L"✅", L"🚀", L"👋", L"💪", L"😴", L"🤷" };
        static const wchar_t* popularSymbols[] = { L"→", L"←", L"↑", L"↓", L"✓", L"✗", L"•", L"…", L"—", L"©", L"®", L"™", L"°",
                                                   L"±", L"×", L"÷", L"≈", L"≠", L"≤", L"≥", L"∞", L"€", L"£", L"¥", L"₹", L"§",
                                                   L"¶", L"π", L"µ", L"Ω" };
        if (kind != Kind::Symbol)
            for (const wchar_t* t : popularEmoji) { const Entry* e = nameFor(t); push(e ? e->text : t, e ? e->name : L"", false); }
        if (kind != Kind::Emoji)
            for (const wchar_t* t : popularSymbols) { const Entry* e = nameFor(t); push(t, e ? e->name : L"", true); }
        return out;
    }

    std::vector<std::wstring> tokens = WordsOf(words);
    if (tokens.empty()) return out;

    // Everyday words first ("lol", "thanks")
    if (kind != Kind::Symbol) {
        for (const auto& [key, texts] : Keywords()) {
            const std::wstring k = key;
            if (words != k && !(words.size() >= 3 && k.rfind(words, 0) == 0)) continue;
            for (const wchar_t* t : texts) { const Entry* e = nameFor(t); push(e ? e->text : t, e ? e->name : k, false); }
        }
    }

    // Then every name whose words cover all the typed words
    struct Scored { double score; const Entry* entry; };
    std::vector<Scored> scored;
    for (const auto& e : all) {
        if (!wanted(e)) continue;
        const std::vector<std::wstring>& nameWords = e.words;
        double score = 0;
        bool covered = true;
        for (const auto& t : tokens) {
            double best = 0;
            for (const auto& w : nameWords) {
                if (w == t) { best = 3; break; }
                if (w.rfind(t, 0) == 0) best = std::max(best, 2.0);
            }
            if (best == 0 && t.size() >= 3 && e.lower.find(t) != std::wstring::npos) best = 1;
            if (best == 0) { covered = false; break; }
            score += best;
        }
        if (!covered) continue;
        if (!nameWords.empty() && nameWords[0].rfind(tokens[0], 0) == 0) score += 1;   // the name starts with what was typed
        score -=static_cast<double>(nameWords.size()) * 0.15;   // shorter names are the plain ones
        if (!e.symbol) score += 0.3;                              // emoji before look-alike symbols
        scored.push_back({ score, &e });
    }
    std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });
    for (const auto& s : scored) push(s.entry->text, s.entry->name, s.entry->symbol);
    return out;
}

} // namespace Wincast::Engine::Emoji
