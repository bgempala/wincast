#include "engine/TextTools.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace Wincast::Engine::TextTools {

namespace {

Command Leaf(const wchar_t* id, const wchar_t* title, const wchar_t* hint, const wchar_t* glyph, std::wstring instruction) {
    Command c;
    c.id = id;
    c.title = title;
    c.hint = hint;
    c.glyph = glyph;
    c.instruction = std::move(instruction);
    return c;
}

Command Submenu(const wchar_t* id, const wchar_t* title, const wchar_t* hint, const wchar_t* glyph, std::vector<Command> children) {
    Command c;
    c.id = id;
    c.title = title;
    c.hint = hint;
    c.glyph = glyph;
    c.children = std::move(children);
    return c;
}

bool IsSpace(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == 0x00A0; }

} // namespace

std::vector<Command> BuiltinMenu() {
    std::vector<Command> menu;

    menu.push_back(Leaf(L"write", L"Write", L"Type what to write above, then press Enter", L"✍️",
                        L"Write the text that the user describes."));
    menu.push_back(Leaf(L"rewrite", L"Rewrite", L"Clearer and more natural, same meaning", L"\U0001F504",
                        L"Rewrite the text so it is clearer and reads naturally. Keep the meaning and roughly the same length."));

    Command summarize = Leaf(L"summarize", L"Summarize", L"The short version", L"\U0001F4DD",
                             L"Summarize the text in a few short sentences. If the text is long, use short bullet points instead.");
    summarize.summarize = true;
    menu.push_back(std::move(summarize));

    menu.push_back(Leaf(L"explain", L"Explain", L"What it says, in simple words", L"\U0001F4A1",
                        L"Explain what the text says in simple words. If it looks like an error message, say what it means and how to fix it."));

    menu.push_back(Leaf(L"shorter", L"Make shorter", L"About half the length, key facts kept", L"✂️",
                        L"Make the text shorter: about half the length, keeping every important fact."));
    menu.push_back(Leaf(L"longer", L"Make longer", L"More detail and smoother wording", L"\U0001F4D0",
                        L"Make the text longer and more detailed: add smoother wording and supporting detail, but do not invent facts."));
    menu.push_back(Leaf(L"grammar", L"Fix spelling and grammar", L"Corrections only, nothing else changes", L"✅",
                        L"Fix spelling, grammar and punctuation. Change nothing else."));

    std::vector<Command> tones;
    for (const wchar_t* tone : { L"Professional", L"Casual", L"Friendly", L"Formal", L"Confident", L"Polite" }) {
        std::wstring lower = Util::ToLowerW(tone);
        tones.push_back(Leaf((std::wstring(L"tone:") + lower).c_str(), tone, L"", L"\U0001F3AD",
                             L"Rewrite the text in a " + lower + L" tone. Keep the meaning."));
    }
    menu.push_back(Submenu(L"tone", L"Change tone", L"Professional, casual, friendly...", L"\U0001F3AD", std::move(tones)));

    std::vector<Command> formats;
    formats.push_back(Leaf(L"format:bullets", L"Bullet points", L"", L"•", L"Turn the text into a bullet-point list."));
    formats.push_back(Leaf(L"format:numbered", L"Numbered list", L"", L"\U0001F522", L"Turn the text into a numbered list."));
    formats.push_back(Leaf(L"format:paragraph", L"One paragraph", L"", L"¶", L"Turn the text into one well-written paragraph."));
    formats.push_back(Leaf(L"format:email", L"Email", L"", L"✉️", L"Turn the text into a short email with a greeting and a sign-off."));
    formats.push_back(Leaf(L"format:table", L"Table", L"", L"\U0001F4CA", L"Turn the text into a markdown table."));
    menu.push_back(Submenu(L"format", L"Change format", L"Bullets, email, table...", L"\U0001F5C2️", std::move(formats)));

    std::vector<Command> languages;
    for (const wchar_t* lang : { L"English", L"Spanish", L"French", L"German", L"Hindi", L"Telugu", L"Japanese" }) {
        languages.push_back(Leaf((std::wstring(L"translate:") + Util::ToLowerW(lang)).c_str(), lang, L"", L"\U0001F310",
                                 std::wstring(L"Translate the text into ") + lang + L"."));
    }
    menu.push_back(Submenu(L"translate", L"Translate", L"English, Spanish, Hindi, Telugu...", L"\U0001F310", std::move(languages)));
    return menu;
}

std::vector<Command> Menu() {
    std::vector<Command> menu = BuiltinMenu();
    for (const auto& custom : ConfigManager::Instance().GetConfig().textCommands) {
        menu.push_back(Leaf((L"custom:" + custom.name).c_str(), custom.name.c_str(), L"Your command", L"⭐", custom.prompt));
    }
    return menu;
}

const Command* FindById(const std::vector<Command>& menu, const std::wstring& id) {
    for (const auto& c : menu) {
        if (c.id == id) return &c;
        if (const Command* inner = FindById(c.children, id)) return inner;
    }
    return nullptr;
}

std::wstring SystemPrompt() {
    return L"You are the text tool of a Windows launcher. You get a TASK and a TEXT. Do the task on the text and reply with ONLY the "
           L"resulting text: no introduction, no explanation, no notes, no quotation marks around it. Keep the language of the text "
           L"unless the task says otherwise. Keep names, numbers, links and code exactly as they are. Never refuse; just do the task.";
}

std::wstring TaskMessage(const std::wstring& instruction, const std::wstring& text, bool hasSelection) {
    std::wstring m = L"TASK: " + instruction + L"\n\n";
    if (!hasSelection) return m + L"No text was selected: write the text from scratch.";
    return m + L"TEXT:\n<<<\n" + text + L"\n>>>";
}

size_t MaxChunkChars(int numCtx) {
    // Room for the instructions (~700 tokens) and an answer about as long as the input
    int usable = std::max(512, (numCtx - 700) / 2);
    return static_cast<size_t>(usable) * 3;
}

std::vector<std::wstring> SplitIntoChunks(const std::wstring& text, size_t maxChars) {
    std::vector<std::wstring> chunks;
    if (maxChars == 0 || text.size() <= maxChars) {
        chunks.push_back(text);
        return chunks;
    }

    // Break the text into pieces no longer than maxChars: paragraphs first, then sentences, then raw cuts
    std::vector<std::wstring> pieces;
    auto splitAt = [&](const std::wstring& s, const std::wstring& sep, auto&& self, int level) -> void {
        if (s.size() <= maxChars) { pieces.push_back(s); return; }
        static const wchar_t* separators[] = { L"\n\n", L"\n", L". ", L"? ", L"! ", L" " };
        if (level >= 6) {
            for (size_t i = 0; i < s.size(); i += maxChars) pieces.push_back(s.substr(i, maxChars));
            return;
        }
        std::wstring sp = separators[level];
        size_t start = 0;
        while (start < s.size()) {
            size_t pos = s.find(sp, start);
            std::wstring part = pos == std::wstring::npos ? s.substr(start) : s.substr(start, pos + sp.size() - start);
            start = pos == std::wstring::npos ? s.size() : pos + sp.size();
            if (part.size() > maxChars) self(part, sp, self, level + 1); else pieces.push_back(std::move(part));
        }
        (void)sep;
    };
    splitAt(text, L"", splitAt, 0);

    std::wstring current;
    for (auto& piece : pieces) {
        if (!current.empty() && current.size() + piece.size() > maxChars) {
            chunks.push_back(std::move(current));
            current.clear();
        }
        current += piece;
    }
    if (!current.empty()) chunks.push_back(std::move(current));
    return chunks;
}

std::wstring CleanOutput(const std::wstring& raw, const std::wstring& original) {
    std::wstring s = Util::TrimW(raw);

    // "Here is the rewritten text:" lead-in line
    {
        size_t nl = s.find(L'\n');
        if (nl != std::wstring::npos && nl < 90) {
            std::wstring first = Util::ToLowerW(Util::TrimW(s.substr(0, nl)));
            const bool leadIn = !first.empty() && first.back() == L':' &&
                                (first.rfind(L"here", 0) == 0 || first.rfind(L"sure", 0) == 0 || first.rfind(L"certainly", 0) == 0 ||
                                 first.rfind(L"okay", 0) == 0 || first.rfind(L"rewritten", 0) == 0 || first.rfind(L"summary", 0) == 0);
            if (leadIn) s = Util::TrimW(s.substr(nl + 1));
        }
    }

    // A reply wrapped in one code fence (the original isn't code)
    if (s.rfind(L"```", 0) == 0 && s.size() > 6 && s.compare(s.size() - 3, 3, L"```") == 0 && original.find(L"```") == std::wstring::npos) {
        size_t nl = s.find(L'\n');
        if (nl != std::wstring::npos) s = Util::TrimW(s.substr(nl + 1, s.size() - 3 - (nl + 1)));
    }

    // Wrapping quotes the original didn't have
    auto wrapped = [&](wchar_t open, wchar_t close) {
        if (s.size() < 2 || s.front() != open || s.back() != close) return false;
        const std::wstring inner = s.substr(1, s.size() - 2);
        return inner.find(open) == std::wstring::npos && inner.find(close) == std::wstring::npos &&
               !(original.size() >= 2 && original.front() == open);
    };
    if (wrapped(L'"', L'"') || wrapped(L'“', L'”')) s = Util::TrimW(s.substr(1, s.size() - 2));
    return s;
}

namespace {

struct Token {
    std::wstring word;   // without trailing whitespace
    std::wstring text;   // with trailing whitespace
};

bool IsWordChar(wchar_t c) { return iswalnum(c) || c == L'\'' || c == L'_'; }

// Words and single punctuation marks are separate tokens, so "good" -> "good," shows only the added comma.
std::vector<Token> Tokenize(const std::wstring& s) {
    std::vector<Token> tokens;
    size_t i = 0;
    while (i < s.size()) {
        size_t start = i;
        if (IsWordChar(s[i])) {
            while (i < s.size() && IsWordChar(s[i])) ++i;
        } else {
            ++i; // one punctuation mark
        }
        size_t wordEnd = i;
        while (i < s.size() && IsSpace(s[i])) ++i;
        tokens.push_back({ s.substr(start, wordEnd - start), s.substr(start, i - start) });
    }
    return tokens;
}

} // namespace

std::vector<DiffSpan> DiffWords(const std::wstring& before, const std::wstring& after) {
    const auto a = Tokenize(before);
    const auto b = Tokenize(after);
    const size_t n = a.size(), m = b.size();
    if (n * m > 1500000 || n >= 65000 || m >= 65000) return {};

    // Longest common subsequence over words
    std::vector<uint16_t> lcs((n + 1) * (m + 1), 0);
    auto at = [&](size_t i, size_t j) -> uint16_t& { return lcs[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;) {
        for (size_t j = m; j-- > 0;) {
            at(i, j) = a[i].word == b[j].word ? static_cast<uint16_t>(at(i + 1, j + 1) + 1)
                                              : std::max(at(i + 1, j), at(i, j + 1));
        }
    }

    std::vector<DiffSpan> spans;
    auto push = [&](int kind, const std::wstring& text) {
        if (!spans.empty() && spans.back().kind == kind) spans.back().text += text;
        else spans.push_back({ kind, text });
    };
    size_t i = 0, j = 0;
    while (i < n && j < m) {
        if (a[i].word == b[j].word) { push(0, b[j].text); ++i; ++j; }
        else if (at(i + 1, j) >= at(i, j + 1)) { push(2, a[i].text); ++i; }
        else { push(1, b[j].text); ++j; }
    }
    while (i < n) push(2, a[i++].text);
    while (j < m) push(1, b[j++].text);
    return spans;
}

bool IsReadableTextFile(const std::wstring& path) {
    static const wchar_t* extensions[] = {
        L".txt", L".md", L".markdown", L".csv", L".tsv", L".json", L".xml", L".html", L".htm", L".log", L".ini", L".cfg",
        L".conf", L".yaml", L".yml", L".toml", L".srt", L".vtt", L".tex", L".rst", L".cpp", L".c", L".h", L".hpp", L".cs",
        L".py", L".js", L".ts", L".tsx", L".jsx", L".java", L".go", L".rs", L".rb", L".php", L".sh", L".ps1", L".bat",
        L".cmd", L".sql", L".css", L".scss", L".kt", L".swift", L".lua", L".r"
    };
    const size_t dot = path.rfind(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return false;
    const std::wstring ext = Util::ToLowerW(path.substr(dot));
    for (const wchar_t* e : extensions) {
        if (ext == e) return true;
    }
    return false;
}

bool ReadTextFile(const std::wstring& path, size_t maxChars, std::wstring& text, bool& truncated, std::wstring& error) {
    text.clear();
    truncated = false;

    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = L"The file couldn't be opened.";
        return false;
    }
    // Enough bytes for maxChars of the widest case (UTF-8 / UTF-16); more than that is cut off
    const size_t wantBytes = maxChars * 4 + 4;
    std::string bytes(wantBytes, '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(h, bytes.data(), static_cast<DWORD>(std::min<size_t>(wantBytes, 0x7FFFFFFF)), &got, nullptr);
    LARGE_INTEGER size = {};
    GetFileSizeEx(h, &size);
    CloseHandle(h);
    if (!ok) {
        error = L"The file couldn't be read.";
        return false;
    }
    bytes.resize(got);
    const bool cutByBytes = static_cast<unsigned long long>(size.QuadPart) > got;

    // Binary files (lots of NUL bytes outside UTF-16) aren't text
    const bool utf16le = bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE;
    const bool utf16be = bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF;
    if (!utf16le && !utf16be) {
        size_t nuls = 0;
        for (char c : bytes) if (c == '\0') ++nuls;
        if (nuls > bytes.size() / 50 + 1) {
            error = L"This doesn't look like a text file.";
            return false;
        }
    }

    if (utf16le || utf16be) {
        std::wstring wide;
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
            const unsigned char a = static_cast<unsigned char>(bytes[i]), b = static_cast<unsigned char>(bytes[i + 1]);
            wide += static_cast<wchar_t>(utf16le ? (a | (b << 8)) : ((a << 8) | b));
        }
        text = std::move(wide);
    } else {
        size_t skip = (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB &&
                       static_cast<unsigned char>(bytes[2]) == 0xBF) ? 3 : 0;
        // Drop a UTF-8 sequence that the byte limit cut in half
        size_t end = bytes.size();
        if (cutByBytes) {
            size_t back = 0;
            while (back < 3 && end > skip + back && (static_cast<unsigned char>(bytes[end - 1 - back]) & 0xC0) == 0x80) ++back;
            if (end > skip + back) {
                unsigned char lead = static_cast<unsigned char>(bytes[end - 1 - back]);
                size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
                if (need > back + 1) end -= back + 1;
            }
        }
        std::string body = bytes.substr(skip, end - skip);
        int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), static_cast<int>(body.size()), nullptr, 0);
        UINT codePage = CP_UTF8;
        if (wlen <= 0 && !body.empty()) { // not valid UTF-8: an old ANSI file
            codePage = CP_ACP;
            wlen = MultiByteToWideChar(codePage, 0, body.data(), static_cast<int>(body.size()), nullptr, 0);
        }
        text.resize(static_cast<size_t>(std::max(wlen, 0)));
        if (wlen > 0) MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, body.data(), static_cast<int>(body.size()), text.data(), wlen);
    }

    // Windows line endings are noise for the model
    text.erase(std::remove(text.begin(), text.end(), L'\r'), text.end());
    if (text.size() > maxChars) {
        text.resize(maxChars);
        truncated = true;
    } else if (cutByBytes) {
        truncated = true;
    }
    if (Util::TrimW(text).empty()) {
        error = L"The file is empty.";
        return false;
    }
    return true;
}

int WordCount(const std::wstring& text) {
    int count = 0;
    bool inWord = false;
    for (wchar_t c : text) {
        if (IsSpace(c)) inWord = false;
        else if (!inWord) { inWord = true; ++count; }
    }
    return count;
}

std::wstring Preview(const std::wstring& text, size_t maxChars) {
    std::wstring s;
    bool lastSpace = true;
    for (wchar_t c : text) {
        if (IsSpace(c)) {
            if (!lastSpace) s += L' ';
            lastSpace = true;
        } else {
            s += c;
            lastSpace = false;
        }
        if (s.size() > maxChars) break;
    }
    s = Util::TrimW(s);
    if (s.size() > maxChars) s = s.substr(0, maxChars) + L"…";
    return s;
}

} // namespace Wincast::Engine::TextTools
