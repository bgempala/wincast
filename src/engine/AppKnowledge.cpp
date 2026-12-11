#include "engine/AppKnowledge.h"
#include "engine/Actions.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <utility>

namespace Wincast::Engine::AppKnowledge {

namespace {

constexpr size_t kMaxRemembered = 300;   // per program: what a few pages of its window show
std::mutex g_cacheMutex;
std::wstring g_cacheOverride;

std::wstring CacheFile() { return g_cacheOverride.empty() ? Util::GetLocalDataDir() + L"\\app_shortcuts.json" : g_cacheOverride; }

constexpr size_t kMaxNotes = 3;   // per app
std::mutex g_notesMutex;
std::wstring g_notesOverride;
std::wstring NotesFile() { return g_notesOverride.empty() ? Util::GetLocalDataDir() + L"\\app_notes.json" : g_notesOverride; }

Util::JsonValue LoadCache(const std::wstring& file = CacheFile()) {
    std::ifstream f(file, std::ios::binary);
    if (f) {
        std::stringstream ss;
        ss << f.rdbuf();
        if (auto v = Util::JsonValue::parse(ss.str()); v && v->is_object()) return *v;
    }
    return Util::JsonValue(Util::JsonValue::ObjectType{});
}

void SaveCache(const Util::JsonValue& v, const std::wstring& file = CacheFile()) {
    const std::wstring tmp = file + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        f << v.serialize();
        if (!f) return;
    }
    MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::vector<Shortcut> FromJson(const Util::JsonValue& list) {
    std::vector<Shortcut> out;
    if (!list.is_array()) return out;
    for (size_t i = 0; i < list.size() && out.size() < kMaxRemembered; ++i) {
        const auto& o = list[i];
        Shortcut s;
        s.group = Util::ToWide(o["g"].as_string());
        s.name = Util::ToWide(o["n"].as_string());
        s.keys = AppShortcuts::CanonicalChord(Util::ToWide(o["k"].as_string()));   // a file someone edited
        if (!s.name.empty() && !s.keys.empty()) out.push_back(std::move(s));
    }
    return out;
}

Util::JsonValue ToJson(const std::vector<Shortcut>& list) {
    Util::JsonValue::ArrayType arr;
    for (const auto& s : list) {
        Util::JsonValue::ObjectType o;
        o["g"] = Util::JsonValue(Util::ToUtf8(s.group));
        o["n"] = Util::JsonValue(Util::ToUtf8(s.name));
        o["k"] = Util::JsonValue(Util::ToUtf8(s.keys));
        arr.push_back(Util::JsonValue(std::move(o)));
    }
    return Util::JsonValue(std::move(arr));
}

bool HasModifierOrFKey(const std::wstring& token) {
    if (token.find(L'+') != std::wstring::npos) return true;
    if (token.size() < 2 || token.size() > 3 || std::towlower(token[0]) != L'f') return false;
    return std::all_of(token.begin() + 1, token.end(), [](wchar_t c) { return std::iswdigit(c) != 0; });
}

// The key at the end of a short label ("Bold (Ctrl+B)" -> "ctrl+b", and `cut` = where the label's name ends)
std::wstring TailChord(const std::wstring& label, size_t& cut) {
    if (label.size() > 60) return {};
    std::wstring s = label;
    while (!s.empty() && (s.back() == L')' || s.back() == L']' || std::iswspace(s.back()))) s.pop_back();
    const size_t start = s.find_last_of(L" ([\t");
    const std::wstring token = start == std::wstring::npos ? s : s.substr(start + 1);
    if (!HasModifierOrFKey(token)) return {};   // "Tab 2", "Zoom (100%)": not keys
    if (start != std::wstring::npos) {
        // the second step of a chord ("Ctrl+K Ctrl+S", "Ctrl+K, S") can't be pressed alone
        std::wstring before = Util::TrimW(s.substr(0, start));
        if (!before.empty() && before.back() == L',') return {};
        const size_t b = before.find_last_of(L" ([\t");
        const std::wstring prev = b == std::wstring::npos ? before : before.substr(b + 1);
        if (prev.find(L'+') != std::wstring::npos && !AppShortcuts::CanonicalChord(prev).empty()) return {};
    }
    cut = start == std::wstring::npos ? 0 : start;
    return AppShortcuts::CanonicalChord(token);
}

std::wstring CleanName(std::wstring name) {
    for (wchar_t stop : { L'\t', L'(' }) {
        const size_t at = name.find(stop);
        if (at != std::wstring::npos && at > 0) name.resize(at);
    }
    name.erase(std::remove(name.begin(), name.end(), L'&'), name.end());   // menu mnemonics
    name = Util::TrimW(name);
    while (!name.empty() && (name.back() == L':' || name.back() == L'-' || name.back() == 0x2013 || name.back() == L'.' || name.back() == 0x2026))
        name.pop_back();
    return Util::TrimW(name);
}

void AddOne(std::vector<Shortcut>& out, Shortcut s) {
    if (s.name.empty() || s.name.size() > 60 || s.keys.empty() || Actions::IsDestructive(L"keys:" + s.keys)) return;
    AppShortcuts::Merge(out, { std::move(s) });   // the first of a name or a key wins
}

std::wstring JoinParts(const std::vector<std::wstring>& parts) {
    std::wstring out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += i + 1 == parts.size() ? L" and " : L", ";
        out += parts[i];
    }
    return out;
}

} // namespace

std::vector<Shortcut> FromMenus(const std::vector<Automation::MenuShortcut>& menus) {
    std::vector<Shortcut> out;
    for (const auto& m : menus) {
        Shortcut s;
        s.group = m.group.empty() ? std::wstring(L"Menu") : m.group;
        s.name = CleanName(m.name);
        s.keys = AppShortcuts::CanonicalChord(m.accel);   // "Ctrl+K, Ctrl+S" and keys Wincast can't press: left out
        AddOne(out, std::move(s));
    }
    return out;
}

std::vector<Shortcut> FromHarvest(const std::vector<Automation::HarvestedKey>& raw) {
    std::vector<Shortcut> out;
    for (const auto& k : raw) {
        Shortcut s;
        s.group = L"In its window";
        if (k.fromAccelerator) {
            s.keys = AppShortcuts::CanonicalChord(k.text);
            s.name = CleanName(k.name);
        } else {
            size_t cut = 0;
            s.keys = TailChord(k.text, cut);
            // the control's own name, or the label without its key ("Bold (Ctrl+B)" -> "Bold")
            s.name = CleanName(k.name != k.text && !k.name.empty() ? k.name : k.text.substr(0, cut));
        }
        AddOne(out, std::move(s));
    }
    return out;
}

Result Combine(const std::wstring& exe, std::vector<Shortcut> known, bool knownFromSettings, const std::wstring& knownSource,
               const std::vector<Shortcut>& menus, const std::vector<Shortcut>& window) {
    Result r;
    r.exe = exe;
    std::vector<std::wstring> parts;
    auto add = [&](const std::vector<Shortcut>& more, const std::wstring& name) {
        const size_t before = r.shortcuts.size();
        AppShortcuts::Merge(r.shortcuts, more);
        if (r.shortcuts.size() > before && !name.empty()) parts.push_back(name);
    };
    if (knownFromSettings) {
        // the user's settings say what every key does now: the menus only add what the file doesn't cover
        add(known, knownSource);
        add(menus, L"its menus");
    } else {
        // the menus show the app as it is (keys changed in the app included): the default list fills in the rest
        add(menus, L"its menus");
        add(known, knownSource);
    }
    add(window, L"what its window shows");
    r.source = JoinParts(parts);
    return r;
}

std::wstring ForPrompt(const Result& result, size_t max) {
    std::wstring out;
    size_t n = 0;
    for (const auto& s : result.shortcuts) {
        if (n >= max) break;
        if (Actions::IsDestructive(L"keys:" + s.keys)) continue;
        out += L"- " + (s.group.empty() ? std::wstring() : s.group + L" › ") + s.name + L": " + s.keys;
        if (!s.context.empty()) out += L" (" + s.context + L")";
        out += L"\n";
        ++n;
    }
    return out;
}

void SetCacheFileForTests(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    g_cacheOverride = path;
}

void SetNotesFileForTests(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(g_notesMutex);
    g_notesOverride = path;
}

std::vector<std::wstring> Notes(const std::wstring& exe) {
    std::vector<std::wstring> out;
    if (exe.empty()) return out;
    std::lock_guard<std::mutex> lock(g_notesMutex);
    const Util::JsonValue all = LoadCache(NotesFile());
    const Util::JsonValue& list = all[Util::ToUtf8(Util::ToLowerW(exe))];
    if (!list.is_array()) return out;
    for (const auto& n : list.as_array())
        if (n.is_string() && !n.as_string().empty() && out.size() < kMaxNotes) out.push_back(Util::ToWide(n.as_string()));
    return out;
}

void LearnNote(const std::wstring& exe, const std::wstring& noteIn) {
    const std::wstring note = Util::TrimW(noteIn);
    if (exe.empty() || note.empty()) return;
    std::lock_guard<std::mutex> lock(g_notesMutex);
    Util::JsonValue all = LoadCache(NotesFile());
    const std::string key = Util::ToUtf8(Util::ToLowerW(exe)), text = Util::ToUtf8(note);
    Util::JsonValue::ArrayType list = { Util::JsonValue(text) };   // newest first; the same note again moves to the front
    if (const Util::JsonValue& old = std::as_const(all)[key]; old.is_array())
        for (const auto& n : old.as_array())
            if (n.is_string() && n.as_string() != text && list.size() < kMaxNotes) list.push_back(n);
    all.as_object()[key] = Util::JsonValue(std::move(list));
    SaveCache(all, NotesFile());
}

bool HasNotes() {
    std::lock_guard<std::mutex> lock(g_notesMutex);
    return GetFileAttributesW(NotesFile().c_str()) != INVALID_FILE_ATTRIBUTES;
}

void ForgetNotes() {
    std::lock_guard<std::mutex> lock(g_notesMutex);
    DeleteFileW(NotesFile().c_str());
}

void DropNotesNaming(const std::wstring& exe, const std::wstring& name) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (exe.empty() || wanted.empty()) return;
    std::lock_guard<std::mutex> lock(g_notesMutex);
    Util::JsonValue all = LoadCache(NotesFile());
    const std::string key = Util::ToUtf8(Util::ToLowerW(exe));
    const Util::JsonValue& old = std::as_const(all)[key];
    if (!old.is_array()) return;
    // A note names a control as “Kind: name”: the whole line or its name part
    const std::wstring asLine = L"\u201C" + wanted + L"\u201D", asName = L": " + wanted + L"\u201D";
    Util::JsonValue::ArrayType kept;
    for (const auto& n : old.as_array()) {
        const std::wstring lower = Util::ToLowerW(Util::ToWide(n.as_string()));
        if (lower.find(asLine) == std::wstring::npos && lower.find(asName) == std::wstring::npos) kept.push_back(n);
    }
    if (kept.size() == old.as_array().size()) return;
    all.as_object()[key] = Util::JsonValue(std::move(kept));
    SaveCache(all, NotesFile());
}

std::wstring BuildStamp(const std::wstring& exePath) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (exePath.empty() || !GetFileAttributesExW(exePath.c_str(), GetFileExInfoStandard, &data)) return {};
    wchar_t buf[64];
    swprintf_s(buf, L"%08lx%08lx-%08lx%08lx", data.nFileSizeHigh, data.nFileSizeLow, data.ftLastWriteTime.dwHighDateTime,
               data.ftLastWriteTime.dwLowDateTime);
    return buf;
}

std::vector<Shortcut> Remember(const std::wstring& exe, const std::wstring& exePath, const std::wstring& build,
                               const std::vector<Shortcut>& fresh) {
    if (exe.empty() || build.empty()) return fresh;
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    Util::JsonValue cache = LoadCache();
    const std::string key = Util::ToUtf8(exe);
    std::vector<Shortcut> list = fresh;
    const Util::JsonValue& old = std::as_const(cache)[key];
    if (old.is_object() && old["build"].as_string() == Util::ToUtf8(build)) AppShortcuts::Merge(list, FromJson(old["keys"]));
    if (list.size() > kMaxRemembered) list.resize(kMaxRemembered);
    Util::JsonValue::ObjectType entry;
    entry["path"] = Util::JsonValue(Util::ToUtf8(exePath));
    entry["build"] = Util::JsonValue(Util::ToUtf8(build));
    entry["keys"] = ToJson(list);
    cache.as_object()[key] = Util::JsonValue(std::move(entry));
    SaveCache(cache);
    return list;
}

std::vector<Shortcut> Remembered(const std::wstring& exe, const std::wstring& build) {
    if (exe.empty()) return {};
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    const Util::JsonValue cache = LoadCache();
    const auto& entry = cache[Util::ToUtf8(exe)];
    if (!entry.is_object()) return {};
    const std::wstring now = build.empty() ? BuildStamp(Util::ToWide(entry["path"].as_string())) : build;
    if (now.empty() || Util::ToUtf8(now) != entry["build"].as_string()) return {};   // updated since: read it again
    return FromJson(entry["keys"]);
}

Result Quick(const std::wstring& exe, HWND hwnd) {
    std::wstring source;
    bool fromSettings = false;
    auto known = AppShortcuts::ForApp(exe, &source, &fromSettings);
    std::vector<Shortcut> menus;
    std::wstring build;
    if (hwnd && IsWindow(hwnd)) {
        menus = FromMenus(Automation::MenuShortcuts(hwnd));
        build = BuildStamp(Automation::ExePathOfWindow(hwnd));
    }
    return Combine(exe, std::move(known), fromSettings, source, menus, Remembered(exe, build));
}

Result Full(HWND hwnd) {
    const std::wstring exe = Automation::AppOfWindow(hwnd);
    if (exe.empty()) return {};
    std::wstring source;
    bool fromSettings = false;
    auto known = AppShortcuts::ForApp(exe, &source, &fromSettings);
    const auto menus = FromMenus(Automation::MenuShortcuts(hwnd));
    const auto fresh = FromHarvest(Automation::HarvestShortcuts(hwnd, 4000));
    const std::wstring path = Automation::ExePathOfWindow(hwnd);
    const std::wstring build = BuildStamp(path);
    const auto window = build.empty() ? fresh : Remember(exe, path, build, fresh);
    return Combine(exe, std::move(known), fromSettings, source, menus, window);
}

} // namespace Wincast::Engine::AppKnowledge
