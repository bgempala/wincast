#include "engine/SearchHistory.h"
#include "Config.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace Wincast::Engine::SearchHistory {

namespace {
std::mutex g_mutex;
std::vector<std::wstring> g_items;   // newest first
bool g_loaded = false;
std::wstring g_file;

std::wstring File() { return g_file.empty() ? Util::GetDataDir() + L"\\search_history.txt" : g_file; }

void LoadLocked() {
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream in(std::filesystem::path(File()), std::ios::binary);
    std::string line;
    while (std::getline(in, line) && g_items.size() < kMax) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::wstring w = Util::ToWide(line);
        if (!w.empty()) g_items.push_back(w);
    }
}

void SaveLocked() {
    std::ofstream out(std::filesystem::path(File()), std::ios::binary | std::ios::trunc);
    for (const auto& q : g_items) out << Util::ToUtf8(q) << "\n";
}
} // namespace

bool Worth(const std::wstring& queryIn) {
    const std::wstring q = Util::TrimW(queryIn);
    if (q.size() < 2 || q.size() > 120) return false;
    if (q.find(L'\n') != std::wstring::npos) return false;
    // one long word mixing letters, digits and symbols looks like a password or a key: never written down
    if (q.find(L' ') == std::wstring::npos && q.size() >= 16) {
        bool lower = false, upper = false, digit = false;
        for (wchar_t c : q) { lower |= iswlower(c) != 0; upper |= iswupper(c) != 0; digit |= iswdigit(c) != 0; }
        if (lower && upper && digit) return false;
    }
    return true;
}

void Add(const std::wstring& queryIn) {
    if (!ConfigManager::Instance().GetConfig().searchHistory) return;
    const std::wstring q = Util::TrimW(queryIn);
    if (!Worth(q)) return;
    std::lock_guard lock(g_mutex);
    LoadLocked();
    g_items.erase(std::remove(g_items.begin(), g_items.end(), q), g_items.end());
    g_items.insert(g_items.begin(), q);
    if (g_items.size() > kMax) g_items.resize(kMax);
    SaveLocked();
}

std::vector<std::wstring> Recent(size_t max) {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    return std::vector<std::wstring>(g_items.begin(), g_items.begin() + static_cast<std::ptrdiff_t>(std::min(max, g_items.size())));
}

int Clear() {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    const int n = static_cast<int>(g_items.size());
    g_items.clear();
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(File()), ec);
    return n;
}

void SetFileForTests(const std::wstring& path) {
    std::lock_guard lock(g_mutex);
    g_file = path;
    g_items.clear();
    g_loaded = false;
}

} // namespace Wincast::Engine::SearchHistory
