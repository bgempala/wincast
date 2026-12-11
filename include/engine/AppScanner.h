#pragma once

#include "Types.h"
#include <string>
#include <string_view>
#include <vector>
#include <unordered_set>
#include <shared_mutex>
#include <atomic>
#include <chrono>

namespace Wincast::Engine {

class AppScanner {
public:
    struct FileEntry {
        std::wstring path;
        uint16_t nameStart = 0; // offset of the file name inside path
        bool isFolder = false;
    };

    // Working set built by one scan pass; swapped in atomically when complete.
    struct ScanResult {
        std::vector<SearchResultItem> apps;
        std::vector<FileEntry> files;
        std::unordered_set<std::wstring> titles; // lower-cased app titles (dedupe)

        bool AddApp(SearchResultItem item);
        void AddFile(const std::wstring& path, bool isFolder);
    };

    static AppScanner& Instance();

    // Settings > Search > Leave out: folder names, wildcards (*.tmp) or full paths that are never indexed or listed
    static bool IsExcluded(const std::wstring& path);
    static bool IsExcludedBy(const std::wstring& path, const std::vector<std::wstring>& rules);   // pure, unit tested

    void StartScanAsync();
    void RescanIfStale(std::chrono::minutes maxAge = std::chrono::minutes(5));
    void WaitForInitialScan();
    bool HasScanned() const { return m_initialScanComplete; }

    // Applications, folders and indexed files ranked by match quality and usage.
    std::vector<SearchResultItem> Search(std::wstring_view query, size_t maxCount = 20);

    // Applications only (used for AI "open app" tasks).
    std::vector<SearchResultItem> SearchApps(std::wstring_view query, size_t maxCount = 5);

    // Every installed application, A to Z by title (the action picker's "Open an app" list).
    std::vector<SearchResultItem> AllApps() const;

    // Most used applications first, padded with a sensible default set.
    std::vector<SearchResultItem> Suggestions(size_t maxCount = 8);

    bool ExecuteItem(const SearchResultItem& item, ActionType action = ActionType::Open);

    struct Stats { size_t apps = 0; size_t files = 0; };
    Stats GetStats() const;

private:
    AppScanner();
    ~AppScanner() = default;

    void ScanWorker();

    std::vector<SearchResultItem> m_apps;
    std::vector<FileEntry> m_files;
    mutable std::shared_mutex m_mutex;
    std::atomic<bool> m_isScanning = false;
    std::atomic<bool> m_initialScanComplete = false;
    std::chrono::steady_clock::time_point m_lastScan{};
};

} // namespace Wincast::Engine
