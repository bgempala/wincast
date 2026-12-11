#include "engine/Permissions.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace Wincast::Engine::Permissions {

namespace {

// Lower case, letters and digits kept, everything else one space, a space at both ends: text compared as whole words
std::wstring Words(const std::wstring& s) {
    std::wstring out = L" ";
    for (wchar_t c : Util::ToLowerW(s)) {
        if (std::iswalnum(c)) out += c;
        else if (out.back() != L' ') out += L' ';
    }
    if (out.back() != L' ') out += L' ';
    return out;
}

bool HasWord(const std::wstring& words, const wchar_t* w) { return words.find(std::wstring(L" ") + w + L" ") != std::wstring::npos; }

bool HasDigit(const std::wstring& s) {
    return std::any_of(s.begin(), s.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

// Pieces of text between spaces and brackets or quotes, without the punctuation that ends a sentence
std::vector<std::wstring> Tokens(const std::wstring& lower) {
    std::vector<std::wstring> out;
    std::wstring t;
    auto flush = [&]() {
        while (!t.empty() && (t.back() == L'.' || t.back() == L',' || t.back() == L'!' || t.back() == L'?' || t.back() == L':' || t.back() == L';'))
            t.pop_back();
        if (!t.empty()) out.push_back(t);
        t.clear();
    };
    for (wchar_t c : lower) {
        if (std::iswspace(c) || c == L'(' || c == L')' || c == L'[' || c == L']' || c == L'<' || c == L'>' || c == L'"' || c == L'\'' ||
            c == 0x201C || c == 0x201D || c == 0x2018 || c == 0x2019 || c == L',' || c == L';')
            flush();
        else
            t += c;
    }
    flush();
    return out;
}

bool AsciiLetters(const std::wstring& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z'); });
}

// ---- The store ----
std::mutex g_mutex;
std::wstring g_fileOverride;
bool g_loaded = false;
std::vector<Grant> g_grants;
constexpr size_t kMaxGrants = 200;

std::wstring FilePath() { return g_fileOverride.empty() ? Util::GetDataDir() + L"\\ai_grants.json" : g_fileOverride; }

void LoadLocked() {
    if (g_loaded) return;
    g_loaded = true;
    g_grants.clear();
    std::ifstream f(std::filesystem::path(FilePath()), std::ios::binary);
    if (!f) return;
    std::stringstream ss;
    ss << f.rdbuf();
    auto root = Util::JsonValue::parse(ss.str());
    if (!root || !root->is_object()) return;
    const auto& list = (*root)["grants"];
    if (!list.is_array()) return;
    const long long now = Now();
    for (size_t i = 0; i < list.size() && g_grants.size() < kMaxGrants; ++i) {
        const auto& o = list[i];
        Grant g;
        g.key.kind = Util::ToWide(o["kind"].as_string());
        g.key.app = Util::ToWide(o["app"].as_string());
        g.key.target = Util::ToWide(o["target"].as_string());
        g.title = Util::ToWide(o["title"].as_string());
        g.granted = o["granted"].as_int64();
        g.lastUsed = o["used"].as_int64(g.granted);
        g.uses = o["uses"].as_int();
        g.longest = static_cast<size_t>(std::max(0, o["longest"].as_int()));
        // A file someone edited: only the kinds Wincast makes, with what they need, and not expired
        const bool known = (g.key.kind == L"open_app" && !g.key.app.empty()) || (g.key.kind == L"message" && !g.key.app.empty() && !g.key.target.empty());
        if (!known || now - g.granted > kMaxAgeSeconds) continue;
        g_grants.push_back(std::move(g));
    }
}

void SaveLocked() {
    Util::JsonValue::ArrayType arr;
    for (const auto& g : g_grants) {
        Util::JsonValue::ObjectType o;
        o["kind"] = Util::JsonValue(Util::ToUtf8(g.key.kind));
        o["app"] = Util::JsonValue(Util::ToUtf8(g.key.app));
        o["target"] = Util::JsonValue(Util::ToUtf8(g.key.target));
        o["title"] = Util::JsonValue(Util::ToUtf8(g.title));
        o["granted"] = Util::JsonValue(g.granted);
        o["used"] = Util::JsonValue(g.lastUsed);
        o["uses"] = Util::JsonValue(g.uses);
        o["longest"] = Util::JsonValue(static_cast<int>(std::min<size_t>(g.longest, 1000000)));
        arr.push_back(Util::JsonValue(std::move(o)));
    }
    Util::JsonValue::ObjectType root;
    root["version"] = Util::JsonValue(1);
    root["grants"] = Util::JsonValue(std::move(arr));
    const std::wstring file = FilePath(), tmp = file + L".tmp";
    {
        std::ofstream f(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!f) return;
        f << Util::JsonValue(std::move(root)).serialize(true);
        if (!f) return;
    }
    MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}

Grant* FindLocked(const Key& key) {
    for (auto& g : g_grants) if (g.key == key) return &g;
    return nullptr;
}

} // namespace

// ---- Pure rules ----

size_t LongLimit(size_t longestBefore) { return std::max(longestBefore * 2, longestBefore + 40); }

bool HasLink(const std::wstring& text) {
    const std::wstring lower = Util::ToLowerW(text);
    if (lower.find(L"://") != std::wstring::npos || lower.find(L"www.") != std::wstring::npos) return true;
    for (const auto& t : Tokens(lower)) {
        const size_t at = t.find(L'@');
        if (at != std::wstring::npos && at > 0 && t.find(L'.', at) != std::wstring::npos) return true;   // an e-mail address
        const size_t dot = t.rfind(L'.');
        if (dot == std::wstring::npos || dot == 0 || dot + 1 >= t.size()) continue;
        // "example.com", "bit.ly/x": letters after the last dot (before any path), something before it
        std::wstring tld = t.substr(dot + 1);
        if (const size_t slash = tld.find(L'/'); slash != std::wstring::npos) tld.resize(slash);
        if (tld.size() >= 2 && tld.size() <= 24 && AsciiLetters(tld) && std::iswalnum(t[dot - 1])) return true;
    }
    return false;
}

bool HasMoneyOrCode(const std::wstring& text) {
    const std::wstring w = Words(text);
    // Codes and passwords, with or without a number
    for (const wchar_t* code : { L"otp", L"password", L"passwd", L"passcode", L"pin", L"cvv", L"cvc", L"iban", L"ifsc", L"upi", L"bitcoin", L"btc",
                                 L"usdt", L"crypto", L"seed phrase", L"account number", L"card number", L"routing number", L"bank details" })
        if (w.find(std::wstring(L" ") + code + L" ") != std::wstring::npos) return true;
    if (!HasDigit(text)) return false;
    // An amount: a currency sign or word, and a number
    for (wchar_t c : text) {
        if (c == L'$' || c == 0x20AC || c == 0x00A3 || c == 0x20B9 || c == 0x00A5 || c == 0x20A9 || c == 0x20BD || c == 0x20BA || c == 0x20A6 ||
            c == 0x0E3F || c == 0x00A2)
            return true;
    }
    for (const wchar_t* cur : { L"rs", L"inr", L"usd", L"eur", L"gbp", L"aed", L"rupee", L"rupees", L"dollar", L"dollars", L"euro", L"euros",
                                L"pound", L"pounds", L"lakh", L"lakhs", L"crore", L"crores", L"bucks", L"paise", L"cents" })
        if (HasWord(w, cur)) return true;
    return false;
}

bool HasFile(const std::wstring& text) {
    const std::wstring lower = Util::ToLowerW(text);
    for (size_t i = 1; i + 1 < lower.size(); ++i) {   // "C:\..." or "D:/..."
        if (lower[i] == L':' && (lower[i + 1] == L'\\' || lower[i + 1] == L'/') && lower[i - 1] >= L'a' && lower[i - 1] <= L'z' &&
            (i < 2 || !std::iswalnum(lower[i - 2])))
            return true;
    }
    if (lower.find(L"\\\\") != std::wstring::npos || lower.find(L"attach") != std::wstring::npos) return true;
    static const wchar_t* exts[] = { L"pdf", L"doc", L"docx", L"xls", L"xlsx", L"ppt", L"pptx", L"zip", L"rar", L"7z", L"jpg", L"jpeg", L"png", L"gif",
                                     L"heic", L"webp", L"mp4", L"mov", L"avi", L"mkv", L"mp3", L"wav", L"m4a", L"txt", L"csv", L"json", L"xml",
                                     L"exe", L"msi", L"apk", L"bat", L"ps1", L"vcf" };
    for (const auto& t : Tokens(lower)) {
        const size_t dot = t.rfind(L'.');
        if (dot == std::wstring::npos || dot == 0) continue;
        const std::wstring ext = t.substr(dot + 1);
        for (const wchar_t* e : exts) if (ext == e) return true;
    }
    return false;
}

std::wstring UnusualPayload(const std::wstring& text, size_t longestBefore) {
    if (HasFile(text)) return L"it names a file or an attachment";
    if (HasLink(text)) return L"it has a link or an address in it";
    if (HasMoneyOrCode(text)) return L"it mentions money, a code or a password";
    if (text.size() > LongLimit(longestBefore)) return L"it is much longer than what you allowed before";
    return {};
}

Verdict Decide(const Ask& a, const std::vector<Grant>& grants, long long now) {
    Verdict v;
    if (a.key.kind.empty()) { v.why = L"no remembered OK can cover this step"; return v; }
    const auto it = std::find_if(grants.begin(), grants.end(), [&](const Grant& g) { return g.key == a.key; });
    if (it == grants.end()) { v.why = L"you haven't allowed this before"; return v; }
    v.known = true;
    // In the order of the user's own list of reasons to ask again
    if (now - it->granted > kMaxAgeSeconds) v.why = L"you allowed it more than 90 days ago";
    else if (!a.undoable) v.why = L"it can't be undone";
    else if (a.readOutside) v.why = L"it read text you didn't write in this chat";
    else if (!a.ownWords) v.why = L"the text isn't your own words";
    else if (!a.personNamed) v.why = L"your request doesn't name who it goes to";
    else if (a.pasted) v.why = L"it pasted something, so what goes out may not be what it typed";
    else if (!a.windowMatches) v.why = L"a different window is in front";
    else v.why = UnusualPayload(a.payload, it->longest);
    v.skip = v.why.empty();
    return v;
}

bool Offerable(const Ask& a, long long now) {
    if (a.key.kind.empty()) return false;
    Grant fresh;
    fresh.key = a.key;
    fresh.granted = now;
    fresh.longest = a.payload.size();
    return Decide(a, { fresh }, now).skip;
}

bool AsksForSelf(const std::wstring& request) {
    const std::wstring w = Words(request);
    for (const wchar_t* p : { L" myself ", L" to me ", L" my own chat ", L" saved messages ", L" note to self ", L" notes to self ", L" to self ",
                              L" self chat " })
        if (w.find(p) != std::wstring::npos) return true;
    for (const wchar_t* verb : { L"send", L"text", L"message", L"msg", L"ping", L"dm", L"whatsapp", L"telegram", L"mail", L"email", L"forward", L"tell" })
        if (w.find(std::wstring(L" ") + verb + L" me ") != std::wstring::npos) return true;
    return false;
}

bool LooksLikeSelfChat(const std::wstring& appShown) {
    const std::wstring lower = Util::ToLowerW(appShown);
    for (const wchar_t* m : { L"(you)", L"message yourself", L"saved messages", L"note to self", L"notes to self" })
        if (lower.find(m) != std::wstring::npos) return true;
    return false;
}

bool IsChatApp(const std::wstring& exe) {
    const std::wstring app = Util::ToLowerW(exe);
    if (app.empty()) return false;
    for (const wchar_t* a : { L"whatsapp", L"telegram", L"slack", L"discord", L"teams", L"signal", L"messenger", L"skype", L"viber", L"element" })
        if (app.find(a) != std::wstring::npos) return true;
    return false;
}

bool IsBrowserApp(const std::wstring& exe) {
    static const wchar_t* browsers[] = { L"chrome", L"msedge", L"firefox", L"brave", L"opera", L"vivaldi", L"arc", L"zen", L"iexplore",
                                         L"chromium", L"waterfox", L"librewolf", L"thorium", L"floorp" };
    const std::wstring app = Util::ToLowerW(exe);
    for (const wchar_t* b : browsers) if (app == b) return true;
    return false;
}

bool SendsMessage(const wchar_t* seriousWord) {
    if (!seriousWord) return false;
    const std::wstring w = seriousWord;
    return w == L"send" || w == L"post" || w == L"reply";
}

bool Pastes(const std::wstring& keys) {
    std::wstring k = Util::ToLowerW(keys);
    k.erase(std::remove(k.begin(), k.end(), L' '), k.end());
    for (const wchar_t* chord : { L"ctrl+v", L"control+v", L"ctrl+shift+v", L"shift+insert", L"shift+ins" })
        if (k.find(chord) != std::wstring::npos) return true;
    return false;
}

// ---- The leak rule ----

bool ReachesOutsideWorkFolder(const std::wstring& command) {
    const std::wstring c = Util::ToLowerW(command);
    for (size_t i = 1; i + 1 < c.size(); ++i) {   // a drive path: "c:\", "d:/"
        if (c[i] == L':' && (c[i + 1] == L'\\' || c[i + 1] == L'/') && c[i - 1] >= L'a' && c[i - 1] <= L'z' && (i < 2 || !std::iswalnum(c[i - 2])))
            return true;
    }
    for (const wchar_t* p : { L"\\\\", L"~\\", L"~/", L"..\\", L"../", L"$env:", L"${env:", L"$home", L"%userprofile%", L"%appdata%", L"%localappdata%",
                              L"%homepath%", L"%homedrive%", L"%onedrive%", L"%public%", L"getfolderpath", L"shell:", L"get-clipboard", L"[windows.forms.clipboard]",
                              L"psdrive", L"hklm:", L"hkcu:", L"registry::" })
        if (c.find(p) != std::wstring::npos) return true;
    if (HasWord(Words(command), L"gcb")) return true;   // Get-Clipboard's short name
    for (const auto& t : Util::SplitW(c, L' ')) if (Util::TrimW(t) == L"..") return true;   // "cd .."
    return false;
}

bool ReadsPrivateData(const std::wstring& tool, const std::wstring& command) {
    if (tool == L"read_file" || tool == L"search_in_files" || tool == L"find_files" || tool == L"list_folder" || tool == L"get_clipboard" ||
        tool == L"get_selected_text")
        return true;
    return tool == L"run_command" && ReachesOutsideWorkFolder(command);
}

std::wstring LeakAskReason(const LeakStep& s) {
    const std::wstring& t = s.tool;
    if (t == L"run_command") {
        // The sandbox can reach the internet whatever the command looks like: words like "curl" can be hidden
        if (s.readPrivate) return L"it read your files or private data in this chat, and a command can reach the internet";
        if (s.readOutside && ReachesOutsideWorkFolder(s.command))
            return L"it read text you didn't write in this chat, and this command reads your files and can reach the internet";
        return {};
    }
    if (!s.readPrivate) return {};
    const std::wstring why = L"it read your files or private data in this chat, and ";
    if (t == L"web_search" || t == L"look_up") return why + L"this search goes to the internet";
    if ((t == L"open_url" || t == L"read_page") && !s.urlKnown) return why + L"this address could carry some of it";
    if (s.connector) return why + L"this connector could send it on";
    if (s.inBrowser && (t == L"type_text" || (t == L"press_keys" && s.enter))) return why + L"typing into a browser can send it to a website";
    return {};
}

// ---- The store ----

long long Now() { return static_cast<long long>(std::time(nullptr)); }

std::vector<Grant> All() {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    std::vector<Grant> out = g_grants;
    std::stable_sort(out.begin(), out.end(), [](const Grant& a, const Grant& b) { return a.lastUsed > b.lastUsed; });
    return out;
}

void Allow(const Ask& ask, long long now) {
    if (ask.key.kind.empty()) return;
    std::lock_guard lock(g_mutex);
    LoadLocked();
    if (Grant* g = FindLocked(ask.key)) {
        g->granted = now;   // renewed: the 90 days start again
        g->lastUsed = now;
        if (!ask.title.empty()) g->title = ask.title;
        g->longest = std::max(g->longest, ask.payload.size());
    } else {
        if (g_grants.size() >= kMaxGrants) {   // the one used longest ago makes room
            auto oldest = std::min_element(g_grants.begin(), g_grants.end(), [](const Grant& a, const Grant& b) { return a.lastUsed < b.lastUsed; });
            g_grants.erase(oldest);
        }
        Grant fresh;
        fresh.key = ask.key;
        fresh.title = ask.title;
        fresh.granted = fresh.lastUsed = now;
        fresh.longest = ask.payload.size();
        g_grants.push_back(std::move(fresh));
    }
    SaveLocked();
}

void Used(const Key& key, size_t payloadChars, long long now) {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    Grant* g = FindLocked(key);
    if (!g) return;
    g->lastUsed = now;
    ++g->uses;
    // `longest` stays what the user approved: raising it here would let each silent send stretch the limit for the next
    (void)payloadChars;
    SaveLocked();
}

bool Revoke(const Key& key) {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    const auto before = g_grants.size();
    g_grants.erase(std::remove_if(g_grants.begin(), g_grants.end(), [&](const Grant& g) { return g.key == key; }), g_grants.end());
    if (g_grants.size() == before) return false;
    SaveLocked();
    return true;
}

int ForgetAll() {
    std::lock_guard lock(g_mutex);
    LoadLocked();
    const int n = static_cast<int>(g_grants.size());
    g_grants.clear();
    DeleteFileW(FilePath().c_str());
    return n;
}

void SetFileForTests(const std::wstring& path) {
    std::lock_guard lock(g_mutex);
    g_fileOverride = path;
    g_loaded = false;
    g_grants.clear();
}

} // namespace Wincast::Engine::Permissions
