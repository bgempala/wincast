#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>

namespace Wincast::Engine {

// Remembers what you launch so frequently / recently used items rank higher, and which
// item you picked for which query ("what" -> WhatsApp) so the same search finds it first next time.
class UsageStore {
public:
    static UsageStore& Instance();

    void Load();
    void Record(const std::wstring& id);

    // Remember that `query` ended with the user launching `id`.
    void RecordQuery(const std::wstring& query, const std::wstring& id);

    // Extra ranking points (0..120) for an item id.
    int Boost(const std::wstring& id) const;

    // Ranking points learned from earlier searches, per item id, for what is typed right now.
    // An exact repeat of an earlier query is worth the most, then a shorter start of it
    // ("what" after having picked WhatsApp for "whatsapp"), then a longer continuation.
    std::unordered_map<std::wstring, int> QueryBoosts(const std::wstring& query) const;

    // Ids picked for exactly this query before (lets a query act as a learned alias).
    std::vector<std::wstring> AliasIds(const std::wstring& query) const;

    // Ids ordered by usage, strongest first.
    std::vector<std::wstring> TopIds(size_t count) const;

    // Forget everything that was learned (and save the empty state).
    void Clear();

    // Test hook: forget everything and don't touch the file on disk.
    void ResetForTests();

private:
    UsageStore() = default;
    void SaveLocked();

    struct Entry {
        int count = 0;
        long long lastUsed = 0; // seconds since epoch
    };

    mutable std::mutex m_mutex;
    std::unordered_map<std::wstring, Entry> m_entries;
    // query -> (item id -> usage)
    std::unordered_map<std::wstring, std::unordered_map<std::wstring, Entry>> m_queries;
    bool m_loaded = false;
    bool m_persist = true;
};

} // namespace Wincast::Engine
