#pragma once

#include "Types.h"
#include <string>
#include <string_view>
#include <optional>
#include <vector>

namespace Wincast::Engine {

class WebSearch {
public:
    static std::optional<SearchResultItem> MatchPrefix(std::wstring_view input);
    static SearchResultItem CreateFallbackSearch(std::wstring_view query);
    static void LaunchBrowser(std::wstring_view url);

    static std::wstring BuildUrl(std::wstring_view urlTemplate, std::wstring_view query);

    // Resolves "youtube", "yt", "google"... (name or prefix, any case) to a search URL.
    // Falls back to the default search engine when the engine is unknown or empty.
    static std::wstring UrlForEngine(std::wstring_view engineNameOrPrefix, std::wstring_view query);
};

} // namespace Wincast::Engine
