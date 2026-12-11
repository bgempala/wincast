#include "engine/WebRead.h"
#include "engine/HeadlessBrowser.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <set>

namespace Wincast::Engine::WebRead {

namespace {

std::string LowerA(std::string s) {
    for (auto& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

bool EndsWith(const std::wstring& s, const std::wstring& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

std::string UrlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit(static_cast<unsigned char>(s[i + 1])) && isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else if (s[i] == '+') {
            out += ' ';
        } else {
            out += s[i];
        }
    }
    return out;
}

std::wstring CollapseSpaces(const std::wstring& in) {
    std::wstring out;
    int newlines = 0;
    bool space = false;
    for (wchar_t c : in) {
        if (c == L'\n') {
            while (!out.empty() && out.back() == L' ') out.pop_back();
            if (++newlines <= 2) out += L'\n';
            space = false;
            continue;
        }
        if (iswspace(c) || c == 0xA0) { space = true; continue; }
        if (space && !out.empty() && out.back() != L'\n') out += L' ';
        space = false;
        newlines = 0;
        out += c;
    }
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ')) out.pop_back();
    size_t start = 0;
    while (start < out.size() && (out[start] == L'\n' || out[start] == L' ')) ++start;
    return out.substr(start);
}

// The text between <tag ...> and </tag> starting at `from` (case-insensitive), "" if missing
std::string Inner(const std::string& s, const std::string& lower, const std::string& tag, size_t from, size_t* end = nullptr) {
    const size_t open = lower.find("<" + tag, from);
    if (open == std::string::npos) return {};
    const size_t gt = s.find('>', open);
    if (gt == std::string::npos) return {};
    const size_t close = lower.find("</" + tag, gt);
    if (close == std::string::npos) return {};
    if (end) *end = close;
    return s.substr(gt + 1, close - gt - 1);
}

std::string StripCdata(std::string s) {
    const size_t a = s.find("<![CDATA[");
    if (a != std::string::npos) {
        const size_t b = s.find("]]>", a);
        s = s.substr(a + 9, b == std::string::npos ? std::string::npos : b - a - 9);
    }
    return s;
}

std::wstring TextOf(const std::string& fragment) {
    // tags out, entities decoded, one line
    std::string t;
    bool inTag = false;
    for (char c : fragment) {
        if (c == '<') inTag = true;
        else if (c == '>') inTag = false;
        else if (!inTag) t += c;
    }
    std::wstring w = DecodeEntities(Util::ToWide(t));
    for (auto& c : w) if (c == L'\n' || c == L'\r' || c == L'\t') c = L' ';
    return CollapseSpaces(w);
}

} // namespace

bool IsPublicHttpUrl(const std::wstring& urlIn, std::wstring* why) {
    auto no = [&](const wchar_t* reason) { if (why) *why = reason; return false; };
    const std::wstring url = Util::ToLowerW(Util::TrimW(urlIn));
    size_t start;
    if (url.rfind(L"https://", 0) == 0) start = 8;
    else if (url.rfind(L"http://", 0) == 0) start = 7;
    else return no(L"only http and https web pages can be read");
    const size_t end = url.find_first_of(L"/?#", start);
    std::wstring host = url.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
    if (host.find(L'@') != std::wstring::npos) return no(L"addresses with a user name in them aren't read");
    if (!host.empty() && host[0] == L'[') {
        const std::wstring ip = host.substr(1, host.find(L']') - 1);
        if (ip == L"::1" || ip == L"::" || ip.rfind(L"fc", 0) == 0 || ip.rfind(L"fd", 0) == 0 || ip.rfind(L"fe80", 0) == 0 ||
            ip.rfind(L"::ffff:", 0) == 0)
            return no(L"that is an address on this PC or the local network");
        return true;
    }
    if (const size_t colon = host.find(L':'); colon != std::wstring::npos) host.resize(colon);
    while (!host.empty() && host.back() == L'.') host.pop_back();
    if (host.empty()) return no(L"that address has no host");
    if (host == L"localhost" || EndsWith(host, L".localhost") || EndsWith(host, L".local") || EndsWith(host, L".internal") ||
        EndsWith(host, L".lan") || EndsWith(host, L".home") || EndsWith(host, L".corp") || EndsWith(host, L".arpa"))
        return no(L"that is an address on this PC or the local network");
    if (host.find(L'.') == std::wstring::npos) return no(L"single-word names are local network addresses");
    // A numeric host: only a plain public IPv4 address
    const std::wstring last = host.substr(host.rfind(L'.') + 1);
    if (!last.empty() && std::all_of(last.begin(), last.end(), iswdigit)) {
        const auto parts = Util::SplitW(host, L'.');
        if (parts.size() != 4) return no(L"that isn't a normal web address");
        int o[4];
        for (int i = 0; i < 4; ++i) {
            if (parts[i].empty() || parts[i].size() > 3 || !std::all_of(parts[i].begin(), parts[i].end(), iswdigit)) return no(L"that isn't a normal web address");
            o[i] = _wtoi(parts[i].c_str());
            if (o[i] > 255) return no(L"that isn't a normal web address");
        }
        if (o[0] == 0 || o[0] == 10 || o[0] == 127 || (o[0] == 169 && o[1] == 254) || (o[0] == 172 && o[1] >= 16 && o[1] <= 31) ||
            (o[0] == 192 && o[1] == 168) || (o[0] == 100 && o[1] >= 64 && o[1] <= 127) || o[0] >= 224)
            return no(L"that is an address on this PC or the local network");
    }
    return true;
}

std::wstring DecodeEntities(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'&') { out += s[i]; continue; }
        const size_t semi = s.find(L';', i);
        if (semi == std::wstring::npos || semi - i > 10) { out += s[i]; continue; }
        const std::wstring name = s.substr(i + 1, semi - i - 1);
        unsigned long code = 0;
        if (!name.empty() && name[0] == L'#') {
            code = (name.size() > 1 && (name[1] == L'x' || name[1] == L'X')) ? wcstoul(name.c_str() + 2, nullptr, 16) : wcstoul(name.c_str() + 1, nullptr, 10);
        } else {
            static const std::pair<const wchar_t*, unsigned long> named[] = {
                { L"amp", '&' }, { L"lt", '<' }, { L"gt", '>' }, { L"quot", '"' }, { L"apos", '\'' }, { L"nbsp", ' ' },
                { L"mdash", 0x2014 }, { L"ndash", 0x2013 }, { L"hellip", 0x2026 }, { L"rsquo", 0x2019 }, { L"lsquo", 0x2018 },
                { L"ldquo", 0x201C }, { L"rdquo", 0x201D }, { L"copy", 0xA9 }, { L"reg", 0xAE }, { L"trade", 0x2122 }, { L"deg", 0xB0 },
                { L"euro", 0x20AC }, { L"pound", 0xA3 }, { L"times", 0xD7 }, { L"middot", 0xB7 }, { L"bull", 0x2022 },
            };
            for (const auto& [n, c] : named) if (name == n) { code = c; break; }
        }
        if (code == 0 || code > 0x10FFFF) { out += s[i]; continue; }
        if (code > 0xFFFF) {
            code -= 0x10000;
            out += static_cast<wchar_t>(0xD800 + (code >> 10));
            out += static_cast<wchar_t>(0xDC00 + (code & 0x3FF));
        } else {
            out += static_cast<wchar_t>(code);
        }
        i = semi;
    }
    return out;
}

std::wstring HtmlToText(const std::string& htmlIn, std::wstring* title) {
    std::string html = htmlIn.size() > 3000000 ? htmlIn.substr(0, 3000000) : htmlIn;
    std::string lower = LowerA(html);
    if (title) *title = TextOf(Inner(html, lower, "title", 0));
    // The article itself when the page marks it, else the body
    for (const char* tag : { "article", "main" }) {
        const size_t a = lower.find(std::string("<") + tag);
        const size_t b = lower.rfind(std::string("</") + tag);
        if (a != std::string::npos && b != std::string::npos && b > a && b - a > 400) {
            html = html.substr(a, b - a);
            lower = lower.substr(a, b - a);
            break;
        }
    }
    static const std::set<std::string> skip = { "script", "style", "noscript", "svg", "head", "nav", "footer", "form", "iframe", "template",
                                                "button", "select", "aside" };
    static const std::set<std::string> block = { "p", "div", "br", "li", "h1", "h2", "h3", "h4", "h5", "h6", "tr", "section", "article",
                                                 "blockquote", "pre", "table", "ul", "ol", "header", "dd", "dt", "figcaption", "hr" };
    std::string out;
    for (size_t i = 0; i < html.size();) {
        if (html[i] != '<') {   // line breaks in the source are only spaces; the tags decide where lines end
            const char c = html[i++];
            out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
            continue;
        }
        if (lower.compare(i, 4, "<!--") == 0) {
            const size_t e = lower.find("-->", i + 4);
            i = e == std::string::npos ? html.size() : e + 3;
            continue;
        }
        size_t j = i + 1;
        const bool closing = j < html.size() && html[j] == '/';
        if (closing) ++j;
        size_t k = j;
        while (k < html.size() && (isalnum(static_cast<unsigned char>(html[k])))) ++k;
        const std::string name = lower.substr(j, k - j);
        const size_t gt = html.find('>', k);
        if (gt == std::string::npos) break;
        if (!closing && skip.count(name)) {
            const size_t close = lower.find("</" + name, gt);
            const size_t closeGt = close == std::string::npos ? std::string::npos : html.find('>', close);
            i = closeGt == std::string::npos ? html.size() : closeGt + 1;
            continue;
        }
        if (block.count(name)) out += (name == "li" && !closing) ? "\n- " : "\n";
        else if (name == "td" || name == "th") out += " | ";
        i = gt + 1;
    }
    return CollapseSpaces(DecodeEntities(Util::ToWide(out)));
}

std::vector<Hit> ParseRss(const std::string& xml) {
    std::vector<Hit> hits;
    const std::string lower = LowerA(xml);
    size_t pos = 0;
    while ((pos = lower.find("<item", pos)) != std::string::npos) {
        const size_t end = lower.find("</item>", pos);
        if (end == std::string::npos) break;
        const std::string item = xml.substr(pos, end - pos);
        const std::string itemLower = lower.substr(pos, end - pos);
        Hit h;
        h.title = TextOf(StripCdata(Inner(item, itemLower, "title", 0)));
        h.url = Util::TrimW(Util::ToWide(StripCdata(Inner(item, itemLower, "link", 0))));
        h.snippet = TextOf(StripCdata(Inner(item, itemLower, "description", 0)));
        if (!h.url.empty() && !h.title.empty()) hits.push_back(std::move(h));
        pos = end + 7;
    }
    return hits;
}

std::vector<Hit> ParseDuckDuckGo(const std::string& html) {
    std::vector<Hit> hits;
    const std::string lower = LowerA(html);
    size_t pos = 0;
    while ((pos = lower.find("class=\"result__a\"", pos)) != std::string::npos) {
        const size_t aStart = lower.rfind("<a", pos);
        const size_t gt = html.find('>', pos);
        const size_t aEnd = lower.find("</a>", gt == std::string::npos ? pos : gt);
        if (aStart == std::string::npos || gt == std::string::npos || aEnd == std::string::npos) break;
        const std::string tag = html.substr(aStart, gt - aStart);
        std::string href;
        if (size_t h = tag.find("href=\""); h != std::string::npos) href = tag.substr(h + 6, tag.find('"', h + 6) - h - 6);
        if (size_t u = href.find("uddg="); u != std::string::npos) {
            href = href.substr(u + 5);
            href = UrlDecode(href.substr(0, href.find('&')));
        } else if (href.rfind("//", 0) == 0) {
            href = "https:" + href;
        }
        Hit h;
        h.url = Util::ToWide(href);
        h.title = TextOf(html.substr(gt + 1, aEnd - gt - 1));
        const size_t next = lower.find("class=\"result__a\"", aEnd);
        const size_t snip = lower.find("result__snippet", aEnd);
        if (snip != std::string::npos && (next == std::string::npos || snip < next)) {
            const size_t sGt = html.find('>', snip);
            const size_t sEnd = sGt == std::string::npos ? std::string::npos : lower.find("</a>", sGt);
            if (sEnd != std::string::npos) h.snippet = TextOf(html.substr(sGt + 1, sEnd - sGt - 1));
        }
        if (!h.url.empty() && !h.title.empty() && h.url.find(L"duckduckgo.com/y.js") == std::wstring::npos) hits.push_back(std::move(h));
        pos = aEnd;
    }
    return hits;
}

std::wstring FormatHits(const std::vector<Hit>& hits, size_t max) {
    std::wstring out;
    for (size_t i = 0; i < hits.size() && i < max; ++i) {
        out += std::to_wstring(i + 1) + L". " + hits[i].title + L"\n   " + hits[i].url + L"\n";
        if (!hits[i].snippet.empty()) out += L"   " + (hits[i].snippet.size() > 300 ? hits[i].snippet.substr(0, 300) + L"…" : hits[i].snippet) + L"\n";
    }
    return out;
}

std::vector<std::wstring> KeyTerms(const std::wstring& query) {
    // Words every search has that say nothing about what it is for
    static const std::set<std::wstring> kGeneric = {
        L"the", L"and", L"for", L"with", L"what", L"whats", L"what's", L"when", L"where", L"which", L"who", L"how", L"why", L"is", L"are", L"was",
        L"today", L"tomorrow", L"now", L"current", L"currently", L"latest", L"right", L"this", L"that", L"week", L"weekend", L"tonight",
        L"weather", L"forecast", L"temperature", L"news", L"price", L"prices", L"score", L"scores", L"near", L"best", L"top", L"from",
        L"about", L"does", L"will", L"can", L"there", L"any", L"some", L"much", L"many", L"time", L"live", L"update", L"updates", L"new",
    };
    std::vector<std::wstring> out;
    std::wstring word;
    auto flush = [&] {
        if (word.size() >= 3 && !kGeneric.count(word) && std::find(out.begin(), out.end(), word) == out.end()) out.push_back(word);
        word.clear();
    };
    for (wchar_t c : query) {
        if (iswalnum(c) || c > 0x7F) word += static_cast<wchar_t>(towlower(c));
        else flush();
    }
    flush();
    return out;
}

size_t Coverage(const std::vector<Hit>& hits, const std::vector<std::wstring>& terms, size_t top) {
    std::wstring text;
    for (size_t i = 0; i < hits.size() && i < top; ++i) text += hits[i].title + L" " + hits[i].snippet + L" " + hits[i].url + L" ";
    for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
    size_t found = 0;
    for (const auto& t : terms) if (text.find(t) != std::wstring::npos) ++found;
    return found;
}

std::vector<Hit> Search(const std::wstring& query, Util::CancelToken* token, std::wstring& error) {
    error.clear();
    const std::wstring q = Util::UrlEncodeW(query);
    const std::vector<std::wstring> terms = KeyTerms(query);
    std::vector<Hit> bing;
    if (auto r = Util::HttpGet(L"https://www.bing.com/search?format=rss&q=" + q, 12000, token); r && r->statusCode == 200) {
        bing = ParseRss(r->body);
        // Results about what was asked: done. Results that leave out a word of the question (often the place: Bing
        // answers for the IP's city) get a second opinion, and the list that mentions more of the question wins.
        if (!bing.empty() && Coverage(bing, terms) == terms.size()) return bing;
    }
    if (token && token->IsCancelled()) return {};
    if (auto r = Util::HttpGet(L"https://html.duckduckgo.com/html/?q=" + q, 12000, token); r && r->statusCode == 200) {
        auto ddg = ParseDuckDuckGo(r->body);
        if (!ddg.empty() && (bing.empty() || Coverage(ddg, terms) > Coverage(bing, terms))) return ddg;
    }
    if (!bing.empty()) return bing;
    error = L"The web search didn't answer (no internet, or the search engines refused the request).";
    return {};
}

Page Read(const std::wstring& url, size_t maxChars, Util::CancelToken* token) {
    Page p;
    std::wstring why;
    if (!IsPublicHttpUrl(url, &why)) { p.error = L"Not read: " + why + L"."; return p; }
    auto r = Util::HttpGet(url, 15000, token);
    if (!r) { p.error = L"Couldn't reach " + url + L"."; return p; }
    if (r->statusCode != 200) { p.error = L"The page answered HTTP " + std::to_wstring(r->statusCode) + L"."; return p; }
    const std::string head = LowerA(r->body.substr(0, 2000));
    if (r->body.find('\0') != std::string::npos && head.find("<html") == std::string::npos) { p.error = L"That isn't a text page (a file or a picture)."; return p; }
    const bool html = head.find("<html") != std::string::npos || head.find("<!doctype") != std::string::npos || head.find("<body") != std::string::npos ||
                      head.find("<head") != std::string::npos || head.find("<p") != std::string::npos;
    p.text = html ? HtmlToText(r->body, &p.title) : CollapseSpaces(Util::ToWide(r->body.substr(0, 500000)));
    // A page that only shows its text once its scripts run (most web apps): read again in the headless browser, with
    // Wincast's own empty profile. Kept only when it gives more to read.
    if (html && HeadlessBrowser::NeedsRendering(r->body, p.text) && !(token && token->IsCancelled())) {
        const HeadlessBrowser::Rendered rendered = HeadlessBrowser::Render(url, 15000, token);
        if (rendered.ok) {
            std::wstring title;
            std::wstring text = HtmlToText(rendered.html, &title);
            if (text.size() > p.text.size()) {
                p.text = std::move(text);
                if (!title.empty()) p.title = title;
                else if (!rendered.title.empty()) p.title = rendered.title;
            }
        }
    }
    if (p.text.size() > maxChars) p.text = p.text.substr(0, maxChars) + L"\n[… the rest of the page was left out …]";
    p.ok = !p.text.empty();
    if (!p.ok) p.error = L"The page had no readable text.";
    return p;
}

} // namespace Wincast::Engine::WebRead
