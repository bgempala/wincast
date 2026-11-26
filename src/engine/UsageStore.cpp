#include "engine/UsageStore.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace Wincast::Engine {

namespace {
    constexpr size_t kMaxItems = 500;
    constexpr size_t kMaxQueries = 800;

    long long NowSeconds() {
        return std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::filesystem::path UsagePath() {
        return std::filesystem::path(Util::GetDataDir()) / L"usage.json";
    }

    int ScoreFor(int count, long long lastUsed, long long now) {
        int score = std::min(count, 30) * 3; // up to 90
        double days = static_cast<double>(now - lastUsed) / 86400.0;
        if (days <= 1.0) score += 30;
        else if (days <= 7.0) score += 20;
        else if (days <= 30.0) score += 8;
        return std::min(score, 120);
    }

    std::wstring NormalizeQuery(const std::wstring& q) {
        return Util::ToLowerW(Util::TrimW(q));
    }
}

UsageStore& UsageStore::Instance() {
    static UsageStore s_instance;
    return s_instance;
}

void UsageStore::ResetForTests() {
    std::lock_guard lock(m_mutex);
    m_entries.clear();
    m_queries.clear();
    m_loaded = true;
    m_persist = false;
}

void UsageStore::Clear() {
    std::lock_guard lock(m_mutex);
    m_entries.clear();
    m_queries.clear();
    SaveLocked();
}

void UsageStore::Load() {
    std::lock_guard lock(m_mutex);
    if (m_loaded) return;
    m_loaded = true;

    std::ifstream file(UsagePath(), std::ios::binary);
    if (!file.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto parsed = Util::JsonValue::parse(content);
    if (!parsed || !parsed->is_object()) return;

    auto readEntry = [](const Util::JsonValue& val, Entry& e) {
        if (!val.is_array() || val.size() < 2) return false;
        e.count = val[0].as_int(0);
        e.lastUsed = val[1].as_int64(0);
        return e.count > 0;
    };

    // Current layout: {"items": {id: [count, last]}, "queries": {query: {id: [count, last]}}}.
    // The first version stored the items map at the top level; keep reading that.
    const bool newLayout = parsed->contains("items") || parsed->contains("queries");
    const Util::JsonValue& items = newLayout ? (*parsed)["items"] : *parsed;
    if (items.is_object()) {
        for (const auto& [key, val] : items.as_object()) {
            Entry e;
            if (readEntry(val, e)) m_entries[Util::ToWide(key)] = e;
        }
    }
    if (newLayout && (*parsed)["queries"].is_object()) {
        for (const auto& [query, ids] : (*parsed)["queries"].as_object()) {
            if (!ids.is_object()) continue;
            for (const auto& [id, val] : ids.as_object()) {
                Entry e;
                if (readEntry(val, e)) m_queries[Util::ToWide(query)][Util::ToWide(id)] = e;
            }
        }
    }
}

void UsageStore::SaveLocked() {
    if (!m_persist) return;
    const long long now = NowSeconds();

    // Keep the file small: drop the weakest entries beyond the caps.
    if (m_entries.size() > kMaxItems) {
        std::vector<std::pair<std::wstring, int>> ranked;
        for (const auto& [id, e] : m_entries) ranked.emplace_back(id, ScoreFor(e.count, e.lastUsed, now));
        std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.second > b.second; });
        for (size_t i = kMaxItems; i < ranked.size(); ++i) m_entries.erase(ranked[i].first);
    }
    if (m_queries.size() > kMaxQueries) {
        std::vector<std::pair<std::wstring, long long>> ranked;
        for (const auto& [q, ids] : m_queries) {
            long long newest = 0;
            for (const auto& [id, e] : ids) newest = std::max(newest, e.lastUsed);
            ranked.emplace_back(q, newest);
        }
        std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.second > b.second; });
        for (size_t i = kMaxQueries; i < ranked.size(); ++i) m_queries.erase(ranked[i].first);
    }

    auto toJson = [](const Entry& e) {
        Util::JsonValue::ArrayType pair;
        pair.emplace_back(e.count);
        pair.emplace_back(e.lastUsed);
        return Util::JsonValue(pair);
    };

    Util::JsonValue items(Util::JsonValue::ObjectType{});
    for (const auto& [id, e] : m_entries) items[Util::ToUtf8(id)] = toJson(e);

    Util::JsonValue queries(Util::JsonValue::ObjectType{});
    for (const auto& [q, ids] : m_queries) {
        Util::JsonValue byId(Util::JsonValue::ObjectType{});
        for (const auto& [id, e] : ids) byId[Util::ToUtf8(id)] = toJson(e);
        queries[Util::ToUtf8(q)] = byId;
    }

    Util::JsonValue root(Util::JsonValue::ObjectType{});
    root["items"] = items;
    root["queries"] = queries;

    std::ofstream file(UsagePath(), std::ios::binary | std::ios::trunc);
    if (file.is_open()) {
        std::string json = root.serialize(false);
        file.write(json.data(), static_cast<std::streamsize>(json.size()));
    }
}

void UsageStore::Record(const std::wstring& id) {
    if (id.empty()) return;
    std::lock_guard lock(m_mutex);
    auto& e = m_entries[id];
    e.count++;
    e.lastUsed = NowSeconds();
    SaveLocked();
}

void UsageStore::RecordQuery(const std::wstring& query, const std::wstring& id) {
    const std::wstring q = NormalizeQuery(query);
    if (q.empty() || id.empty()) return;
    std::lock_guard lock(m_mutex);
    auto& e = m_queries[q][id];
    e.count++;
    e.lastUsed = NowSeconds();
    SaveLocked();
}

int UsageStore::Boost(const std::wstring& id) const {
    std::lock_guard lock(m_mutex);
    auto it = m_entries.find(id);
    if (it == m_entries.end()) return 0;
    return ScoreFor(it->second.count, it->second.lastUsed, NowSeconds());
}

std::unordered_map<std::wstring, int> UsageStore::QueryBoosts(const std::wstring& query) const {
    std::unordered_map<std::wstring, int> boosts;
    const std::wstring c = NormalizeQuery(query);
    if (c.empty()) return boosts;

    std::lock_guard lock(m_mutex);
    const long long now = NowSeconds();
    for (const auto& [s, ids] : m_queries) {
        int base;
        if (s == c) base = 300;                                                       // same search as before
        else if (s.size() > c.size() && s.compare(0, c.size(), c) == 0) base = 220;   // typing the start of it
        else if (c.size() > s.size() && s.size() >= 2 && c.compare(0, s.size(), s) == 0) base = 140; // going further
        else continue;

        for (const auto& [id, e] : ids) {
            int recency = (now - e.lastUsed) < 14 * 86400 ? 20 : 0;
            int value = std::min(base + std::min(e.count, 10) * 10 + recency, 450);
            auto& slot = boosts[id];
            slot = std::max(slot, value);
        }
    }
    return boosts;
}

std::vector<std::wstring> UsageStore::AliasIds(const std::wstring& query) const {
    std::vector<std::wstring> out;
    const std::wstring q = NormalizeQuery(query);
    std::lock_guard lock(m_mutex);
    auto it = m_queries.find(q);
    if (it == m_queries.end()) return out;
    for (const auto& [id, e] : it->second) out.push_back(id);
    return out;
}

std::vector<std::wstring> UsageStore::TopIds(size_t count) const {
    std::lock_guard lock(m_mutex);
    const long long now = NowSeconds();
    std::vector<std::pair<std::wstring, int>> ranked;
    ranked.reserve(m_entries.size());
    for (const auto& [id, e] : m_entries) ranked.emplace_back(id, ScoreFor(e.count, e.lastUsed, now));
    std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.second > b.second; });
    std::vector<std::wstring> ids;
    for (size_t i = 0; i < ranked.size() && i < count; ++i) ids.push_back(ranked[i].first);
    return ids;
}

} // namespace Wincast::Engine
