#pragma once

#include "Types.h"
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Wincast::Engine {

class SearchEngine {
public:
    using FileCallback = std::function<void(uint64_t generation, std::vector<SearchResultItem> files)>;

    static SearchEngine& Instance();

    void Initialize();

    // Fast, synchronous results (apps, math, currency, web, window commands, indexed files).
    // An empty query returns nothing: the launcher shows just the search bar.
    std::vector<SearchResultItem> Query(std::wstring_view searchText);

    // What to show when the user asks for suggestions with an empty query.
    std::vector<SearchResultItem> Suggestions();

    // Full-drive results from "Everything" (if installed), delivered later on a worker thread.
    // Newer requests supersede older ones; `generation` lets the caller drop stale answers.
    void QueryFilesAsync(std::wstring query, uint64_t generation, FileCallback callback);

    // True for "/ai" and "/ai <prompt>" (but not "/airplane").
    static bool IsAiQuery(std::wstring_view trimmedQuery, std::wstring* prompt = nullptr);

    // The rows offered at the end (Settings > Search > When nothing matches): "web" always while it's on, "ai" and
    // "files" only when nothing else matched. IsFallback tells those rows apart (new results go above them).
    static std::vector<SearchResultItem> Fallbacks(const std::wstring& query, bool nothingElse);
    static bool IsFallback(const std::wstring& id);

private:
    SearchEngine() = default;
    void FileWorker();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_workerStarted = false;
    bool m_hasPending = false;
    std::wstring m_pendingQuery;
    uint64_t m_pendingGeneration = 0;
    FileCallback m_pendingCallback;
};

} // namespace Wincast::Engine
