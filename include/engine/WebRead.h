#pragma once

#include <string>
#include <vector>

#include "utils/HttpUtil.h"

namespace Wincast::Engine::WebRead {

// Reading the web for the AI (look_up, read_page): a search without an API key (Bing's RSS results, DuckDuckGo's
// HTML page as a fallback) and a page's readable text. WinHTTP only, size-capped, public addresses only. Everything it
// returns was written by others, so the tools mark it untrusted.

struct Hit {
    std::wstring title;
    std::wstring url;
    std::wstring snippet;
};

// ---- Pure helpers (unit tested) ------------------------------------------------------------------------------------
// http(s) to a public host: no localhost, private or link-local addresses, no single-word intranet names. `why` says no.
bool IsPublicHttpUrl(const std::wstring& url, std::wstring* why = nullptr);
// The readable text of an HTML page: no scripts, styles, navigation or tags; entities decoded; paragraphs kept.
std::wstring HtmlToText(const std::string& html, std::wstring* title = nullptr);
std::vector<Hit> ParseRss(const std::string& xml);
std::vector<Hit> ParseDuckDuckGo(const std::string& html);
std::wstring DecodeEntities(const std::wstring& s);
// "Results for …" as the model reads them: numbered titles, addresses and snippets
std::wstring FormatHits(const std::vector<Hit>& hits, size_t max);
// The words of a search that its results should mention ("weather in Hyderabad today" -> "hyderabad"): lowercased,
// without small and generic words. And how many of them the first results mention. Bing's RSS feed sometimes answers
// for the IP's city instead of the one asked about, so Search keeps the results that mention more of them.
std::vector<std::wstring> KeyTerms(const std::wstring& query);
size_t Coverage(const std::vector<Hit>& hits, const std::vector<std::wstring>& terms, size_t top = 5);

// ---- Network ---------------------------------------------------------------------------------------------------------
std::vector<Hit> Search(const std::wstring& query, Util::CancelToken* token, std::wstring& error);
struct Page {
    bool ok = false;
    std::wstring title;
    std::wstring text;      // readable text, capped at `maxChars`
    std::wstring error;
};
Page Read(const std::wstring& url, size_t maxChars, Util::CancelToken* token);

} // namespace Wincast::Engine::WebRead
