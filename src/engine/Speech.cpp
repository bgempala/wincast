#include "engine/Speech.h"
#include <windows.h>
#include <sapi.h>
#include <cwctype>
#include <regex>
#include <sstream>
#include <vector>

namespace Wincast::Engine::Speech {

namespace {

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::iswspace(s[a])) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// The voice, made the first time it's needed and kept (released never: it would outlive COM at exit)
ISpVoice* g_voice = nullptr;

ISpVoice* Voice() {
    if (!g_voice) {
        if (FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&g_voice)))) g_voice = nullptr;
    }
    return g_voice;
}

} // namespace

std::wstring Speakable(const std::wstring& markdown) {
    std::wistringstream in(markdown);
    std::wstring line, out;
    bool inCode = false, saidCode = false;
    static const std::wregex link(LR"(\[([^\]]+)\]\([^)]*\))");
    static const std::wregex url(LR"(https?://\S+)");
    static const std::wregex marks(LR"(\*\*|__|`|~~)");
    static const std::wregex emphasis(LR"((^|[\s(])[*_]([^*_\s][^*_]*)[*_](?=[\s.,;:!?)]|$))");
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const std::wstring t = Trim(line);
        if (t.rfind(L"```", 0) == 0) {
            // a code block: said once, not read out symbol by symbol
            if (!inCode && !saidCode) { out += L"The code is shown on screen. "; saidCode = true; }
            inCode = !inCode;
            if (!inCode) saidCode = false;
            continue;
        }
        if (inCode || t.empty()) continue;
        if (t.find_first_not_of(L"-=*_|: ") == std::wstring::npos) continue;   // rules and table separators
        std::wstring s = t;
        // leading marks: headings, quotes, bullets
        size_t k = 0;
        while (k < s.size() && (s[k] == L'#' || s[k] == L'>')) ++k;
        s = Trim(s.substr(k));
        if (s.size() > 1 && (s[0] == L'-' || s[0] == L'*' || s[0] == L'+') && s[1] == L' ') s = Trim(s.substr(2));
        s = std::regex_replace(s, link, L"$1");
        s = std::regex_replace(s, url, L"a link");
        s = std::regex_replace(s, marks, L"");
        s = std::regex_replace(s, emphasis, L"$1$2");
        if (s.find(L'|') != std::wstring::npos) {   // a table row: its cells, one after another
            std::wstring cells;
            std::wistringstream row(s);
            std::wstring cell;
            while (std::getline(row, cell, L'|')) {
                cell = Trim(cell);
                if (!cell.empty()) cells += (cells.empty() ? L"" : L", ") + cell;
            }
            s = cells;
        }
        s = Trim(s);
        if (s.empty()) continue;
        const wchar_t last = s.back();
        if (last != L'.' && last != L'!' && last != L'?' && last != L':' && last != L';' && last != L',') s += L'.';
        out += s + L' ';
    }
    return Trim(out);
}

bool Speak(const std::wstring& text) {
    ISpVoice* v = Voice();
    if (!v) return false;
    const std::wstring words = Speakable(text);
    if (words.empty()) return false;
    return SUCCEEDED(v->Speak(words.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML, nullptr));
}

void Stop() {
    if (g_voice) g_voice->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
}

bool Speaking() {
    return g_voice && g_voice->WaitUntilDone(0) == S_FALSE;   // S_FALSE: still has words to say
}

} // namespace Wincast::Engine::Speech
