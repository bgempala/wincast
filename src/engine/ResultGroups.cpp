#include "engine/ResultGroups.h"
#include <algorithm>

namespace Wincast::Engine {

namespace {

constexpr const wchar_t* kBestMatch = L"Best match";

// Display order of the groups after the top hit; "Ask & search" is last so the web fallback stays at the bottom.
const wchar_t* const kOrder[] = {
    L"Results", L"Apps & files", L"Settings", L"System", L"Window", L"Wincast", L"Ask & search",
};

int Rank(const std::wstring& section) {
    for (int i = 0; i < static_cast<int>(std::size(kOrder)); ++i) {
        if (section == kOrder[i]) return i;
    }
    return static_cast<int>(std::size(kOrder));
}

} // namespace

std::wstring SectionFor(const SearchResultItem& item) {
    switch (item.type) {
        case ItemType::MathResult:
        case ItemType::CurrencyResult:
            return L"Results";
        case ItemType::Application:
            return item.accessory == L"System" ? L"Settings" : L"Apps & files";
        case ItemType::File:
            return L"Apps & files";
        case ItemType::WindowAction:
            return L"Window";
        case ItemType::OllamaPrompt:
        case ItemType::WebSearchResult:
            return L"Ask & search";
        case ItemType::SystemCommand:
            if (item.accessory == L"Find" || item.accessory == L"Skill") return L"Ask & search";
            if (item.accessory == L"Wincast") return L"Wincast";
            if (item.accessory == L"Settings") return L"Settings";
            if (item.accessory == L"Tool") return L"Apps & files";   // Task Manager, Registry Editor...
            return L"System";
        case ItemType::AiChat:   // saved conversations, by kind
            if (item.accessory == L"Writing") return L"Writing tools";
            if (item.accessory == L"Screen") return L"Screen text";
            return L"Chats & projects";
    }
    return L"System";
}

void ClearSections(std::vector<SearchResultItem>& results) {
    for (auto& r : results) r.section.clear();
}

void GroupResults(std::vector<SearchResultItem>& results) {
    // "/ai": the ask row on its own, then the saved chats under one heading, newest first
    if (!results.empty() && results[0].type == ItemType::OllamaPrompt) {
        results[0].section.clear();
        for (size_t i = 1; i < results.size(); ++i) results[i].section = SectionFor(results[i]);
        return;
    }
    if (results.size() < 3) {
        ClearSections(results);
        return;
    }
    for (size_t i = 1; i < results.size(); ++i) results[i].section = SectionFor(results[i]);
    std::stable_sort(results.begin() + 1, results.end(), [](const SearchResultItem& a, const SearchResultItem& b) {
        return Rank(a.section) < Rank(b.section);
    });
    results[0].section = kBestMatch;
}

} // namespace Wincast::Engine
