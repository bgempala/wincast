#include "engine/WebSearch.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include <shellapi.h>

namespace Wincast::Engine {

std::wstring WebSearch::BuildUrl(std::wstring_view urlTemplate, std::wstring_view query) {
    std::wstring encoded = Util::UrlEncodeW(query);
    std::wstring templ(urlTemplate);
    size_t placeholder = templ.find(L"{query}");
    if (placeholder != std::wstring::npos) {
        templ.replace(placeholder, 7, encoded);
        return templ;
    }
    return templ + encoded;
}

std::wstring WebSearch::UrlForEngine(std::wstring_view engineNameOrPrefix, std::wstring_view query) {
    const std::wstring key = Util::ToLowerW(Util::TrimW(engineNameOrPrefix));
    const auto& config = ConfigManager::Instance().GetConfig();
    if (!key.empty()) {
        for (const auto& [prefix, engine] : ConfigManager::Instance().GetWebEngines()) {
            if (prefix == key || Util::ToLowerW(engine.name) == key) {
                return BuildUrl(engine.urlTemplate, query);
            }
        }
    }
    return BuildUrl(config.defaultSearchEngine, query);
}

std::optional<SearchResultItem> WebSearch::MatchPrefix(std::wstring_view input) {
    std::wstring trimmed = Util::TrimW(input);
    if (trimmed.empty()) return std::nullopt;

    size_t spacePos = trimmed.find(L' ');
    if (spacePos == std::wstring::npos) return std::nullopt;

    std::wstring prefix = Util::ToLowerW(trimmed.substr(0, spacePos));
    std::wstring query = Util::TrimW(trimmed.substr(spacePos + 1));

    if (query.empty()) return std::nullopt;

    const auto& engines = ConfigManager::Instance().GetWebEngines();
    auto it = engines.find(prefix);
    if (it != engines.end()) {
        const auto& engine = it->second;
        std::wstring targetUrl = BuildUrl(engine.urlTemplate, query);

        SearchResultItem item;
        item.id = L"web_" + prefix;
        item.type = ItemType::WebSearchResult;
        item.title = L"Search " + engine.name + L" for \"" + query + L"\"";
        item.subtitle = targetUrl;
        item.accessory = L"Web Search";
        item.iconGlyph = L"🌐";
        item.executionArg = targetUrl;
        item.score = 950; // High score when explicitly prefixed
        return item;
    }

    return std::nullopt;
}

SearchResultItem WebSearch::CreateFallbackSearch(std::wstring_view query) {
    std::wstring trimmed = Util::TrimW(query);
    const auto& config = ConfigManager::Instance().GetConfig();
    std::wstring targetUrl = BuildUrl(config.defaultSearchEngine, trimmed);

    SearchResultItem item;
    item.id = L"web_fallback";
    item.type = ItemType::WebSearchResult;
    item.title = L"Search Web for \"" + trimmed + L"\"";
    item.subtitle = targetUrl;
    item.accessory = L"Web Search";
    item.iconGlyph = L"🌐";
    item.executionArg = targetUrl;
    item.score = 50; // Fallback score at the bottom
    return item;
}

void WebSearch::LaunchBrowser(std::wstring_view url) {
    std::wstring urlStr(url);
    // Only ever hand real web URLs to the shell
    std::wstring lower = Util::ToLowerW(urlStr.substr(0, 8));
    if (lower.rfind(L"http://", 0) != 0 && lower.rfind(L"https://", 0) != 0) return;
    ShellExecuteW(nullptr, L"open", urlStr.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace Wincast::Engine
