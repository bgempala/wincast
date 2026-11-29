#include "engine/ChatStore.h"
#include "engine/Timers.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace Wincast::Engine::ChatStore {

namespace {

constexpr size_t kTitleChars = 60;
constexpr size_t kPreviewChars = 240;
const wchar_t* const kScreenshotNote = L"(A screenshot was shown here. Saved chats don't keep screenshots.)";

bool IsVisibleUser(const ChatMessage& m) {
    return m.role == L"user" && !m.hidden && !Util::TrimW(m.content).empty();
}

// Whitespace runs (newlines included) become one space
std::wstring OneLine(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    bool space = false;
    for (wchar_t c : text) {
        if (iswspace(c)) {
            space = !out.empty();
            continue;
        }
        if (space) out += L' ';
        space = false;
        out += c;
    }
    return out;
}

// At most `max` characters, ending in "…" when cut; never splits a surrogate pair
std::wstring Shorten(const std::wstring& text, size_t max) {
    if (text.size() <= max) return text;
    size_t cut = max - 1;
    if (cut > 0 && text[cut] >= 0xDC00 && text[cut] <= 0xDFFF) --cut;
    return Util::TrimW(std::wstring_view(text).substr(0, cut)) + L"…";
}

std::vector<std::wstring> Words(const std::wstring& lower) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : lower) {
        if (iswspace(c)) {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

Util::JsonValue MessageJson(const ChatMessage& m) {
    Util::JsonValue::ObjectType o;
    o["role"] = Util::ToUtf8(m.role);
    o["content"] = Util::ToUtf8(m.content);
    if (!m.context.empty()) o["context"] = Util::ToUtf8(m.context);
    if (!m.modelText.empty()) o["model_text"] = Util::ToUtf8(m.modelText);
    if (m.hidden) o["hidden"] = true;
    if (m.outside) o["outside"] = true;
    if (m.side) o["side"] = true;
    if (!m.provider.empty()) o["provider"] = Util::ToUtf8(m.provider);
    if (m.isError) o["error"] = true;
    if (m.answer) o["answer"] = true;
    if (!m.stats.empty()) o["stats"] = Util::ToUtf8(m.stats);
    if (!m.actionLog.empty()) {
        Util::JsonValue::ArrayType log;
        for (const auto& line : m.actionLog) log.emplace_back(Util::ToUtf8(line));
        o["log"] = std::move(log);
    }
    if (!m.toolCallsJson.empty()) o["tool_calls"] = m.toolCallsJson;
    if (!m.toolName.empty()) o["tool_name"] = Util::ToUtf8(m.toolName);
    return Util::JsonValue(std::move(o));
}

Util::JsonValue MessagesJson(const std::vector<ChatMessage>& messages) {
    Util::JsonValue::ArrayType arr;
    arr.reserve(messages.size());
    for (const auto& m : messages) arr.push_back(MessageJson(m));
    return Util::JsonValue(std::move(arr));
}

// Days since 1970-01-01 of a civil date (proleptic Gregorian)
long long DaysFromCivil(int y, int m, int d) {
    y -= m <= 2 ? 1 : 0;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

Clock ToClock(const SYSTEMTIME& st) {
    return { st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute };
}

// ---- Storage state -------------------------------------------------------------------------------------------

std::mutex g_mutex;
std::wstring g_folderOverride;
bool g_loaded = false;
std::vector<Summary> g_list;   // newest first
unsigned g_idCounter = 0;

std::wstring FolderLocked() {
    return g_folderOverride.empty() ? Util::GetDataDir() + L"\\chats" : g_folderOverride;
}

std::wstring PathFor(const std::wstring& id) { return FolderLocked() + L"\\" + id + L".json"; }
std::wstring IndexPath() { return FolderLocked() + L"\\index.json"; }

bool ReadAll(const std::wstring& path, std::string& out) {
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// Write to a temporary file, then swap it in: a crash mid-write never leaves half a chat behind
bool WriteAtomic(const std::wstring& path, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size();
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

void SortLocked() {
    std::stable_sort(g_list.begin(), g_list.end(), [](const Summary& a, const Summary& b) { return a.updatedMs > b.updatedMs; });
}

void WriteIndexLocked() {
    Util::JsonValue::ArrayType arr;
    for (const auto& s : g_list) {
        Util::JsonValue::ObjectType o;
        o["id"] = Util::ToUtf8(s.id);
        o["title"] = Util::ToUtf8(s.title);
        o["preview"] = Util::ToUtf8(s.preview);
        o["created_ms"] = s.createdMs;
        o["updated_ms"] = s.updatedMs;
        o["messages"] = s.messages;
        o["kind"] = Util::ToUtf8(NormalizeKind(s.kind));
        arr.emplace_back(std::move(o));
    }
    Util::JsonValue::ObjectType root;
    root["version"] = 1;
    root["chats"] = std::move(arr);
    WriteAtomic(IndexPath(), Util::JsonValue(std::move(root)).serialize(true));
}

void EnsureLoadedLocked() {
    if (g_loaded) return;
    g_loaded = true;
    g_list.clear();

    std::string data;
    if (ReadAll(IndexPath(), data)) {
        auto parsed = Util::JsonValue::parse(data);
        if (parsed && parsed->is_object() && (*parsed)["chats"].is_array()) {
            const auto& chats = (*parsed)["chats"];
            for (size_t i = 0; i < chats.size(); ++i) {
                const auto& o = chats[i];
                Summary s;
                s.id = Util::ToWide(o["id"].as_string());
                if (!IsValidId(s.id)) continue;
                s.title = Util::ToWide(o["title"].as_string());
                s.preview = Util::ToWide(o["preview"].as_string());
                s.createdMs = o["created_ms"].as_int64(0);
                s.updatedMs = o["updated_ms"].as_int64(0);
                s.messages = o["messages"].as_int(0);
                s.kind = NormalizeKind(Util::ToWide(o["kind"].as_string()));
                g_list.push_back(std::move(s));
            }
            SortLocked();
            return;
        }
    }

    // No index (first run, or it was damaged): rebuild it from the chat files
    std::error_code ec;
    for (std::filesystem::directory_iterator it(FolderLocked(), ec), end; !ec && it != end; it.increment(ec)) {
        const auto& p = it->path();
        if (p.extension() != L".json" || p.filename() == L"index.json") continue;
        const std::wstring id = p.stem().wstring();
        if (!IsValidId(id) || !ReadAll(p.wstring(), data)) continue;
        if (auto chat = Parse(data, id)) g_list.push_back(std::move(chat->info));
    }
    SortLocked();
    if (!g_list.empty()) WriteIndexLocked();
}

std::wstring NewIdLocked(long long utcMs) {
    ULARGE_INTEGER u;
    u.QuadPart = static_cast<unsigned long long>(utcMs) * 10000ull + 116444736000000000ull;
    FILETIME ft = { u.LowPart, u.HighPart };
    SYSTEMTIME utc, local;
    FileTimeToSystemTime(&ft, &utc);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) local = utc;
    for (;;) {
        const unsigned salt = (static_cast<unsigned>(GetTickCount64()) ^ (++g_idCounter * 2654435761u)) & 0xFFFFu;
        wchar_t buf[40];
        swprintf_s(buf, L"%04d%02d%02d-%02d%02d%02d-%04x", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond, salt);
        const std::wstring id = buf;
        const bool known = std::any_of(g_list.begin(), g_list.end(), [&](const Summary& s) { return s.id == id; });
        if (!known && GetFileAttributesW(PathFor(id).c_str()) == INVALID_FILE_ATTRIBUTES) return id;
    }
}

} // namespace

// ---- Pure helpers ----------------------------------------------------------------------------------------------

bool WorthSaving(const std::vector<ChatMessage>& messages) {
    return std::any_of(messages.begin(), messages.end(), IsVisibleUser);
}

std::wstring MakeTitle(const std::vector<ChatMessage>& messages) {
    for (const auto& m : messages) {
        if (IsVisibleUser(m)) return Shorten(OneLine(m.content), kTitleChars);
    }
    return L"Chat";
}

std::wstring MakePreview(const std::vector<ChatMessage>& messages) {
    std::wstring out;
    for (const auto& m : messages) {
        if (!IsVisibleUser(m)) continue;
        if (!out.empty()) out += L" · ";
        out += OneLine(m.content);
        if (out.size() > kPreviewChars) break;
    }
    return Shorten(out, kPreviewChars);
}

int VisibleCount(const std::vector<ChatMessage>& messages) {
    int n = 0;
    for (const auto& m : messages) {
        if (m.hidden || (m.role != L"user" && m.role != L"assistant")) continue;
        if (!m.content.empty() || !m.actionLog.empty()) ++n;
    }
    return n;
}

std::vector<ChatMessage> ForDisk(const std::vector<ChatMessage>& messages) {
    std::vector<ChatMessage> out;
    out.reserve(messages.size());
    for (size_t i = 0; i < messages.size(); ++i) {
        const ChatMessage& m = messages[i];
        // The empty reply an answer streams into (still waiting, or never started)
        if (i + 1 == messages.size() && m.role == L"assistant" && Util::TrimW(m.content).empty() && m.actionLog.empty() &&
            m.toolCallsJson.empty() && !m.isError) {
            continue;
        }
        ChatMessage c;
        c.role = m.role;
        c.content = m.images.empty() ? m.content : std::wstring(kScreenshotNote);
        c.context = m.context;
        c.modelText = m.modelText;
        c.hidden = m.hidden;
        c.outside = m.outside;
        c.side = m.side;
        c.provider = m.provider;
        c.isError = m.isError;
        c.answer = m.answer;
        c.stats = m.stats;
        c.toolCallsJson = m.toolCallsJson;
        c.toolName = m.toolName;
        for (const auto& line : m.actionLog) {
            if (!line.empty() && line[0] == L'▶') continue;   // an approval that was still waiting: it can't be given later
            c.actionLog.push_back(line);
        }
        out.push_back(std::move(c));
    }
    return out;
}

uint64_t Fingerprint(const std::vector<ChatMessage>& messages) {
    const std::string text = MessagesJson(ForDisk(messages)).serialize(false);
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    for (unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

std::string Serialize(const Chat& chat) {
    Util::JsonValue::ObjectType root;
    root["version"] = 1;
    root["kind"] = Util::ToUtf8(NormalizeKind(chat.info.kind));
    if (!chat.source.empty()) root["source"] = Util::ToUtf8(chat.source);
    root["title"] = Util::ToUtf8(chat.info.title);
    root["created_ms"] = chat.info.createdMs;
    root["updated_ms"] = chat.info.updatedMs;
    root["messages"] = MessagesJson(chat.messages);
    return Util::JsonValue(std::move(root)).serialize(true);
}

std::optional<Chat> Parse(std::string_view json, const std::wstring& id) {
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed || !parsed->is_object() || !(*parsed)["messages"].is_array()) return std::nullopt;
    const auto& root = *parsed;
    Chat chat;
    const auto& arr = root["messages"];
    for (size_t i = 0; i < arr.size(); ++i) {
        const auto& o = arr[i];
        if (!o.is_object()) continue;
        ChatMessage m;
        m.role = Util::ToWide(o["role"].as_string());
        if (m.role != L"user" && m.role != L"assistant" && m.role != L"tool") continue;
        m.content = Util::ToWide(o["content"].as_string());
        m.context = Util::ToWide(o["context"].as_string());
        m.modelText = Util::ToWide(o["model_text"].as_string());
        m.hidden = o["hidden"].as_bool(false);
        m.outside = o["outside"].as_bool(false);
        m.side = o["side"].as_bool(false);
        m.provider = Util::ToWide(o["provider"].as_string());
        m.isError = o["error"].as_bool(false);
        m.answer = o["answer"].as_bool(false);
        m.stats = Util::ToWide(o["stats"].as_string());
        if (o["log"].is_array()) {
            for (size_t k = 0; k < o["log"].size(); ++k) m.actionLog.push_back(Util::ToWide(o["log"][k].as_string()));
        }
        m.toolCallsJson = o["tool_calls"].as_string();
        m.toolName = Util::ToWide(o["tool_name"].as_string());
        chat.messages.push_back(std::move(m));
    }
    if (!WorthSaving(chat.messages)) return std::nullopt;
    chat.info.id = id;
    chat.info.title = Util::ToWide(root["title"].as_string());
    if (Util::TrimW(chat.info.title).empty()) chat.info.title = MakeTitle(chat.messages);
    chat.info.preview = MakePreview(chat.messages);
    chat.info.createdMs = root["created_ms"].as_int64(0);
    chat.info.updatedMs = root["updated_ms"].as_int64(chat.info.createdMs);
    chat.info.messages = VisibleCount(chat.messages);
    chat.info.kind = NormalizeKind(Util::ToWide(root["kind"].as_string()));
    chat.source = Util::ToWide(root["source"].as_string());
    return chat;
}

const std::vector<std::wstring>& Kinds() {
    static const std::vector<std::wstring> kinds = { L"chat", L"screen", L"writing" };
    return kinds;
}

std::wstring NormalizeKind(const std::wstring& kind) {
    const std::wstring k = Util::ToLowerW(kind);
    return k == L"writing" || k == L"screen" ? k : L"chat";
}

std::wstring SectionName(const std::wstring& kind) {
    const std::wstring k = NormalizeKind(kind);
    return k == L"writing" ? L"Writing tools" : k == L"screen" ? L"Screen text" : L"Chats & projects";
}

std::vector<Summary> Grouped(const std::vector<Summary>& chats, const std::wstring& query, size_t perKind) {
    std::vector<Summary> out;
    for (const auto& kind : Kinds()) {
        std::vector<Summary> ofKind;
        for (const auto& c : chats) if (NormalizeKind(c.kind) == kind) ofKind.push_back(c);
        for (auto& c : Match(ofKind, query, perKind)) out.push_back(std::move(c));
    }
    return out;
}

std::vector<Summary> Match(const std::vector<Summary>& chats, const std::wstring& query, size_t maxCount) {
    const std::vector<std::wstring> words = Words(Util::ToLowerW(query));
    std::vector<Summary> out;
    for (const auto& c : chats) {
        if (out.size() >= maxCount) break;
        if (!words.empty()) {
            const std::wstring hay = Util::ToLowerW(c.title + L" " + c.preview);
            const bool all = std::all_of(words.begin(), words.end(), [&](const std::wstring& w) { return hay.find(w) != std::wstring::npos; });
            if (!all) continue;
        }
        out.push_back(c);
    }
    return out;
}

bool IsValidId(const std::wstring& id) {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(), [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'-';
    });
}

std::wstring FormatWhen(const Clock& when, const Clock& now) {
    static const wchar_t* days[] = { L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat" };
    static const wchar_t* months[] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
    const long long w = DaysFromCivil(when.year, when.month, when.day);
    const long long diff = DaysFromCivil(now.year, now.month, now.day) - w;
    wchar_t clock[8];
    swprintf_s(clock, L"%02d:%02d", when.hour, when.minute);
    if (diff == 0) return std::wstring(L"Today ") + clock;
    if (diff == 1) return std::wstring(L"Yesterday ") + clock;
    if (diff > 1 && diff < 7) return std::wstring(days[((w % 7) + 11) % 7]) + L" " + clock;   // 1970-01-01 was a Thursday
    const wchar_t* month = months[std::clamp(when.month, 1, 12) - 1];
    wchar_t buf[32];
    if (when.year == now.year) swprintf_s(buf, L"%d %s", when.day, month);
    else swprintf_s(buf, L"%d %s %d", when.day, month, when.year);
    return buf;
}

std::wstring FormatWhen(long long utcMs) {
    ULARGE_INTEGER u;
    u.QuadPart = static_cast<unsigned long long>(std::max(0ll, utcMs)) * 10000ull + 116444736000000000ull;
    FILETIME ft = { u.LowPart, u.HighPart };
    SYSTEMTIME utc, local, now;
    FileTimeToSystemTime(&ft, &utc);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) local = utc;
    GetLocalTime(&now);
    return FormatWhen(ToClock(local), ToClock(now));
}

// ---- Storage ----------------------------------------------------------------------------------------------------

std::wstring Save(const std::wstring& id, const std::vector<ChatMessage>& messages, const std::wstring& kind, const std::wstring& source) {
    if (!WorthSaving(messages)) return {};
    std::lock_guard lock(g_mutex);
    EnsureLoadedLocked();
    const long long now = Timers::NowMs();

    Chat chat;
    chat.messages = ForDisk(messages);
    auto existing = IsValidId(id) ? std::find_if(g_list.begin(), g_list.end(), [&](const Summary& s) { return s.id == id; }) : g_list.end();
    chat.info.id = existing != g_list.end() ? id : NewIdLocked(now);
    chat.info.createdMs = existing != g_list.end() ? existing->createdMs : now;
    chat.info.updatedMs = std::max(now, existing != g_list.end() ? existing->updatedMs : 0);
    chat.info.title = MakeTitle(chat.messages);
    chat.info.preview = MakePreview(chat.messages);
    chat.info.messages = VisibleCount(chat.messages);
    chat.info.kind = NormalizeKind(kind);
    chat.source = source;
    if (!WriteAtomic(PathFor(chat.info.id), Serialize(chat))) return {};

    if (existing != g_list.end()) g_list.erase(existing);
    g_list.insert(g_list.begin(), chat.info);
    WriteIndexLocked();
    return chat.info.id;
}

std::optional<Chat> Load(const std::wstring& id) {
    if (!IsValidId(id)) return std::nullopt;
    std::lock_guard lock(g_mutex);
    EnsureLoadedLocked();
    std::string data;
    if (!ReadAll(PathFor(id), data)) {
        // Deleted by hand: drop it from the list too
        const auto before = g_list.size();
        g_list.erase(std::remove_if(g_list.begin(), g_list.end(), [&](const Summary& s) { return s.id == id; }), g_list.end());
        if (g_list.size() != before) WriteIndexLocked();
        return std::nullopt;
    }
    return Parse(data, id);
}

std::vector<Summary> List() {
    std::lock_guard lock(g_mutex);
    EnsureLoadedLocked();
    return g_list;
}

bool Remove(const std::wstring& id) {
    if (!IsValidId(id)) return false;
    std::lock_guard lock(g_mutex);
    EnsureLoadedLocked();
    const bool deleted = DeleteFileW(PathFor(id).c_str()) != FALSE;
    const auto before = g_list.size();
    g_list.erase(std::remove_if(g_list.begin(), g_list.end(), [&](const Summary& s) { return s.id == id; }), g_list.end());
    const bool listed = g_list.size() != before;
    if (listed) WriteIndexLocked();
    return deleted || listed;
}

int RemoveOlderThan(int days, long long nowMs) {
    if (days <= 0) return 0;
    const long long cutoff = nowMs - static_cast<long long>(days) * 86400000LL;
    std::vector<std::wstring> old;
    for (const auto& s : List()) {
        const long long when = s.updatedMs ? s.updatedMs : s.createdMs;
        if (when > 0 && when < cutoff) old.push_back(s.id);
    }
    int removed = 0;
    for (const auto& id : old) removed += Remove(id) ? 1 : 0;
    return removed;
}

int RemoveAll() {
    std::lock_guard lock(g_mutex);
    EnsureLoadedLocked();
    int removed = 0;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(FolderLocked(), ec), end; !ec && it != end; it.increment(ec)) {
        const auto& p = it->path();
        const auto ext = p.extension();
        if (ext != L".json" && ext != L".tmp") continue;
        files.push_back(p);
    }
    for (const auto& p : files) {
        const bool isChat = p.extension() == L".json" && p.filename() != L"index.json";
        if (DeleteFileW(p.c_str()) && isChat) ++removed;
    }
    g_list.clear();
    return removed;
}

int Count() {
    std::lock_guard lock(g_mutex);
    EnsureLoadedLocked();
    return static_cast<int>(g_list.size());
}

std::wstring Folder() {
    std::lock_guard lock(g_mutex);
    return FolderLocked();
}

void SetFolderForTests(const std::wstring& dir) {
    std::lock_guard lock(g_mutex);
    g_folderOverride = dir;
    g_loaded = false;
    g_list.clear();
}

std::wstring Transcript(const std::vector<ChatMessage>& messages, size_t maxChars) {
    std::vector<std::wstring> parts;
    for (const auto& m : messages) {
        if (m.hidden || m.side || m.isError || (m.role != L"user" && m.role != L"assistant")) continue;
        std::wstring text = Util::TrimW(m.content);
        if (m.role == L"assistant") {
            for (const auto& line : m.actionLog)   // the steps it took, not their output blocks
                if (!line.empty() && line[0] != kStepDetailMark) text += L"\n  " + line;
        }
        if (Util::TrimW(text).empty()) continue;
        if (text.size() > 4000) text = text.substr(0, 3000) + L" […] " + text.substr(text.size() - 900);
        parts.push_back((m.role == L"user" ? L"User: " : L"Assistant: ") + text);
    }
    std::wstring out;
    for (size_t i = parts.size(); i-- > 0;) {   // newest first, so a long chat keeps its latest part
        if (out.size() + parts[i].size() + 2 > maxChars) {
            out = L"(earlier messages left out)\n\n" + out;
            break;
        }
        out = parts[i] + (out.empty() ? L"" : L"\n\n") + out;
    }
    return out;
}

std::wstring MovedFromCloud(const std::vector<ChatMessage>& messages, const std::wstring& nowProvider) {
    if (nowProvider != L"ollama") return {};
    for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
        if (it->role != L"assistant" || it->hidden || it->side || it->provider.empty()) continue;
        return it->provider == L"ollama" || it->provider == L"claude_code" ? std::wstring() : it->provider;
    }
    return {};
}

} // namespace Wincast::Engine::ChatStore
