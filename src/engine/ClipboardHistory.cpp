#include "engine/ClipboardHistory.h"
#include "engine/SecretStore.h"
#include "utils/ClipboardUtil.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include "Config.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace Wincast::Engine::ClipboardHistory {

using Json = Util::JsonValue;

namespace {

std::mutex g_mutex;
std::vector<Entry> g_entries;       // newest first
bool g_loaded = false;
bool g_dirty = false;
bool g_listening = false;
HWND g_hwnd = nullptr;
std::wstring g_fileOverride;

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::wstring FilePath() { return g_fileOverride.empty() ? Util::GetDataDir() + L"\\clipboard.dat" : g_fileOverride; }

void LoadLocked() {
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream in(std::filesystem::path(FilePath()), std::ios::binary);
    if (!in) return;
    std::vector<unsigned char> sealed((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = Json::parse(SecretStore::Unprotect(sealed));
    if (!parsed || !parsed->is_array()) return;
    for (size_t i = 0; i < parsed->size() && g_entries.size() < kMaxEntries; ++i) {
        const Json& e = (*parsed)[i];
        Entry entry;
        entry.text = Util::ToWide(e["t"].as_string());
        entry.files = e["f"].as_bool(false);
        entry.pinned = e["p"].as_bool(false);
        entry.timeMs = e["ms"].as_int64(0);
        if (!entry.text.empty()) g_entries.push_back(std::move(entry));
    }
}

// Settings > Clipboard > Keep history for: older unpinned entries go
void PruneLocked() {
    const int days = ConfigManager::Instance().GetConfig().clipboardKeepDays;
    if (days <= 0) return;
    const long long now = NowMs();
    const size_t before = g_entries.size();
    g_entries.erase(std::remove_if(g_entries.begin(), g_entries.end(), [&](const Entry& e) { return Expired(e, now, days); }), g_entries.end());
    if (g_entries.size() != before) g_dirty = true;
}

void AddLocked(std::wstring text, bool files) {
    if (Util::TrimW(text).empty()) return;
    if (text.size() > kMaxEntryChars) text.resize(kMaxEntryChars);
    LoadLocked();
    bool pinned = false;
    auto same = std::find_if(g_entries.begin(), g_entries.end(), [&](const Entry& e) { return e.text == text && e.files == files; });
    if (same != g_entries.end()) { pinned = same->pinned; g_entries.erase(same); }   // copied again: back to the top
    g_entries.insert(g_entries.begin(), Entry{ std::move(text), files, pinned, NowMs() });
    // Over the limit (entries or about 2 million characters in all): drop the oldest unpinned entries
    size_t total = 0;
    for (const auto& e : g_entries) total += e.text.size();
    PruneLocked();
    while (g_entries.size() > Limit() || total > 2000000) {
        auto it = std::find_if(g_entries.rbegin(), g_entries.rend(), [](const Entry& e) { return !e.pinned; });
        if (it == g_entries.rend()) break;
        total -= it->text.size();
        g_entries.erase(std::next(it).base());
    }
    g_dirty = true;
}

// Password managers and some apps mark private copies with these formats
bool IsPrivateCopy() {
    static const UINT exclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    static const UINT canInclude = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    static const UINT viewerIgnore = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    if (IsClipboardFormatAvailable(exclude) || IsClipboardFormatAvailable(viewerIgnore)) return true;
    if (IsClipboardFormatAvailable(canInclude)) {
        bool privateCopy = false;
        if (OpenClipboard(nullptr)) {
            if (HANDLE h = GetClipboardData(canInclude)) {
                if (const DWORD* v = static_cast<const DWORD*>(GlobalLock(h))) { privateCopy = *v == 0; GlobalUnlock(h); }
            }
            CloseClipboard();
        }
        return privateCopy;
    }
    return false;
}

std::wstring FileList() {
    std::wstring out;
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(nullptr)) return out;
    if (HANDLE h = GetClipboardData(CF_HDROP)) {
        HDROP drop = static_cast<HDROP>(h);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count && i < 200; ++i) {
            wchar_t path[MAX_PATH * 2] = {};
            if (DragQueryFileW(drop, i, path, static_cast<UINT>(std::size(path)))) out += (out.empty() ? L"" : L"\n") + std::wstring(path);
        }
    }
    CloseClipboard();
    return out;
}

std::wstring Ago(long long ms) {
    const long long s = std::max(0LL, (NowMs() - ms) / 1000);
    if (s < 60) return L"just now";
    if (s < 3600) return std::to_wstring(s / 60) + L" min ago";
    if (s < 86400) return std::to_wstring(s / 3600) + L" h ago";
    return std::to_wstring(s / 86400) + L" d ago";
}

} // namespace

void Enable(HWND hwnd, bool on) {
    std::lock_guard lock(g_mutex);
    if (on && !g_listening && hwnd) {
        g_listening = AddClipboardFormatListener(hwnd) != FALSE;
        g_hwnd = hwnd;
    } else if (!on && g_listening) {
        RemoveClipboardFormatListener(g_hwnd);
        g_listening = false;
    }
}

// The app that put this on the clipboard (the owner window's process, else the app in front)
std::wstring CopyingApp() {
    HWND owner = GetClipboardOwner();
    if (!owner) owner = GetForegroundWindow();
    DWORD pid = 0;
    if (!owner || !GetWindowThreadProcessId(owner, &pid) || !pid) return {};
    std::wstring path;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD n = static_cast<DWORD>(std::size(buf));
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) path.assign(buf, n);
        CloseHandle(h);
    }
    return path;
}

void OnClipboardChanged() {
    if (IsPrivateCopy()) return;
    // Settings > Clipboard > Ignore copies from: those apps' copies are never recorded
    const auto& ignore = ConfigManager::Instance().GetConfig().clipboardIgnoreApps;
    if (!ignore.empty() && IgnoredApp(CopyingApp(), ignore)) return;
    bool files = false;
    std::wstring text = FileList();
    if (!text.empty()) files = true;
    else if (IsClipboardFormatAvailable(CF_UNICODETEXT)) text = Util::GetClipboardText();
    if (text.empty()) return;   // pictures and other formats aren't kept
    static long long lastSave = 0;
    {
        std::lock_guard lock(g_mutex);
        AddLocked(std::move(text), files);
    }
    if (NowMs() - lastSave > 15000) { lastSave = NowMs(); Save(); }   // at most every 15 s; also on hide and exit
}

void Add(const std::wstring& text, bool files) {
    std::lock_guard lock(g_mutex);
    AddLocked(text, files);
}

std::vector<Entry> All() {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    PruneLocked();
    return g_entries;
}

size_t Limit() {
    const int n = ConfigManager::Instance().GetConfig().clipboardMaxItems;
    return static_cast<size_t>(std::clamp(n <= 0 ? 300 : n, 10, static_cast<int>(kMaxEntries)));
}

bool Expired(const Entry& e, long long nowMs, int keepDays) {
    return keepDays > 0 && !e.pinned && nowMs - e.timeMs > static_cast<long long>(keepDays) * 86400000LL;
}

bool IgnoredApp(const std::wstring& exePath, const std::vector<std::wstring>& ignore) {
    if (exePath.empty()) return false;
    std::wstring name = Util::ToLowerW(exePath.substr(exePath.find_last_of(L"\\/") + 1));
    if (name.size() > 4 && name.compare(name.size() - 4, 4, L".exe") == 0) name.resize(name.size() - 4);
    for (const auto& raw : ignore) {
        std::wstring rule = Util::ToLowerW(Util::TrimW(raw));
        if (rule.size() > 4 && rule.compare(rule.size() - 4, 4, L".exe") == 0) rule.resize(rule.size() - 4);
        if (!rule.empty() && rule == name) return true;
    }
    return false;
}

std::wstring Preview(const std::wstring& text, size_t max) {
    std::wstring out;
    bool space = false;
    for (wchar_t c : text) {
        if (iswspace(c)) { space = !out.empty(); continue; }
        if (space) { out += L' '; space = false; }
        out += c;
        if (out.size() > max) break;
    }
    if (out.size() > max) out = out.substr(0, max) + L"…";
    return out;
}

bool IsClipQuery(const std::wstring& query, std::wstring* words) {
    const std::wstring q = Util::ToLowerW(Util::TrimW(query));
    for (const wchar_t* key : { L"clipboard history", L"clipboard", L"clip" }) {
        const std::wstring k = key;
        if (q == k || q.rfind(k + L" ", 0) == 0) {
            if (words) *words = Util::TrimW(Util::TrimW(query).substr(k.size()));
            return true;
        }
    }
    return false;
}

std::vector<SearchResultItem> Search(const std::wstring& words, size_t max) {
    std::vector<SearchResultItem> out;
    const std::wstring w = Util::ToLowerW(Util::TrimW(words));
    std::vector<Entry> entries = All();
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.pinned && !b.pinned; });
    for (const auto& e : entries) {
        if (!w.empty() && Util::ToLowerW(e.text).find(w) == std::wstring::npos) continue;
        SearchResultItem item;
        item.id = L"clip:" + std::to_wstring(e.timeMs);
        item.type = ItemType::ClipboardEntry;
        if (e.files) {
            const size_t lines = std::count(e.text.begin(), e.text.end(), L'\n') + 1;
            const std::wstring first = std::filesystem::path(e.text.substr(0, e.text.find(L'\n'))).filename().wstring();
            item.title = lines == 1 ? first : first + L" and " + std::to_wstring(lines - 1) + L" more";
            item.iconGlyph = L"📄";
        } else {
            item.title = Preview(e.text);
            item.iconGlyph = (e.text.rfind(L"http://", 0) == 0 || e.text.rfind(L"https://", 0) == 0) ? L"🔗" : L"📋";
        }
        item.subtitle = (e.pinned ? L"Pinned · " : L"") + Ago(e.timeMs) + (e.files ? L" · files" : L" · " + std::to_wstring(e.text.size()) + L" characters");
        item.accessory = L"Clipboard";
        item.executionArg = e.text;
        item.section = e.pinned ? L"Pinned" : L"Clipboard history";
        item.score = 1500;
        out.push_back(std::move(item));
        if (out.size() >= max) break;
    }
    return out;
}

std::wstring TextFor(const std::wstring& id, bool* files) {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    for (const auto& e : g_entries) {
        if (L"clip:" + std::to_wstring(e.timeMs) == id) { if (files) *files = e.files; return e.text; }
    }
    return {};
}

void TogglePin(const std::wstring& id) {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    for (auto& e : g_entries) {
        if (L"clip:" + std::to_wstring(e.timeMs) == id) { e.pinned = !e.pinned; g_dirty = true; return; }
    }
}

void Remove(const std::wstring& id) {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    const size_t before = g_entries.size();
    g_entries.erase(std::remove_if(g_entries.begin(), g_entries.end(), [&](const Entry& e) { return L"clip:" + std::to_wstring(e.timeMs) == id; }), g_entries.end());
    g_dirty = g_dirty || g_entries.size() != before;
}

int Clear() {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    const size_t before = g_entries.size();
    g_entries.erase(std::remove_if(g_entries.begin(), g_entries.end(), [](const Entry& e) { return !e.pinned; }), g_entries.end());
    g_dirty = true;
    return static_cast<int>(before - g_entries.size());
}

void Save() {
    std::lock_guard lock(g_mutex);
    if (!g_dirty || !g_loaded) return;
    Json::ArrayType arr;
    for (const auto& e : g_entries) {
        Json::ObjectType o;
        o["t"] = Util::ToUtf8(e.text);
        if (e.files) o["f"] = true;
        if (e.pinned) o["p"] = true;
        o["ms"] = e.timeMs;
        arr.push_back(Json(o));
    }
    const auto sealed = SecretStore::Protect(Json(arr).serialize(false));
    if (sealed.empty()) return;
    const std::wstring file = FilePath(), tmp = file + L".tmp";
    {
        std::ofstream out(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
        if (!out.good()) return;
    }
    if (MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) g_dirty = false;
}

void SetFileForTests(const std::wstring& path) {
    std::lock_guard lock(g_mutex);
    g_fileOverride = path;
    g_entries.clear();
    g_loaded = false;
    g_dirty = false;
}

} // namespace Wincast::Engine::ClipboardHistory
