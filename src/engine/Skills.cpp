#include "engine/Skills.h"
#include "engine/WebSearch.h"
#include "utils/ClipboardUtil.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace Wincast::Engine::Skills {

namespace {

std::mutex g_mutex;
std::vector<Skill> g_skills;
bool g_loaded = false;

bool ValidType(const std::wstring& t) {
    return t == L"open_url" || t == L"open" || t == L"run" || t == L"copy" || t == L"ai_prompt";
}

std::wstring Str(const Util::JsonValue& o, const char* key) {
    return o.contains(key) && o[key].is_string() ? Util::ToWide(o[key].as_string()) : std::wstring();
}

void ParseOne(const Util::JsonValue& o, std::vector<Skill>& out) {
    if (!o.is_object()) return;
    Skill s;
    s.name = Util::TrimW(Str(o, "name"));
    s.trigger = Util::ToLowerW(Util::TrimW(Str(o, "trigger")));
    s.type = Util::ToLowerW(Util::TrimW(Str(o, "type")));
    s.target = Str(o, "target");
    s.args = Str(o, "args");
    s.subtitle = Str(o, "subtitle");
    s.icon = Str(o, "icon");
    if (s.name.empty() || s.trigger.empty() || s.target.empty() || !ValidType(s.type)) return;
    if (s.trigger.find_first_of(L" \t") != std::wstring::npos) return; // a trigger is one word
    out.push_back(std::move(s));
}

void LoadFolder(const std::wstring& dir, std::vector<Skill>& out) {
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::path(dir), ec)) return;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(dir), ec)) {
        if (entry.is_regular_file(ec) && Util::ToLowerW(entry.path().extension().wstring()) == L".json") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        std::ifstream in(file, std::ios::binary);
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        auto parsed = ParseSkills(ss.str());
        out.insert(out.end(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
    }
}

std::wstring Encode(const std::wstring& text) {
    const std::string utf8 = Util::ToUtf8(text);
    std::wstring out;
    for (unsigned char c : utf8) {
        if (iswalnum(c) && c < 128) out += static_cast<wchar_t>(c);
        else if (c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<wchar_t>(c);
        else {
            wchar_t buf[8];
            swprintf_s(buf, L"%%%02X", c);
            out += buf;
        }
    }
    return out;
}

void EnsureLoaded() {
    std::lock_guard lock(g_mutex);
    if (g_loaded) return;
    g_loaded = true;
    g_skills.clear();
    LoadFolder(Util::GetExeDir() + L"\\skills", g_skills);
    LoadFolder(Util::GetDataDir() + L"\\skills", g_skills);
}

} // namespace

std::vector<Skill> ParseSkills(const std::string& json) {
    std::vector<Skill> out;
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed) return out;
    if (parsed->is_array()) {
        for (size_t i = 0; i < parsed->size(); ++i) ParseOne((*parsed)[i], out);
    } else {
        ParseOne(*parsed, out);
    }
    return out;
}

void Load() {
    std::lock_guard lock(g_mutex);
    g_loaded = false; // read again on next use
}

const std::vector<Skill>& All() {
    EnsureLoaded();
    return g_skills;
}

std::wstring Fill(const std::wstring& text, const std::wstring& query, bool urlEncode) {
    const std::wstring value = urlEncode ? Encode(query) : query;
    std::wstring out = text;
    const std::wstring key = L"{query}";
    for (size_t pos = out.find(key); pos != std::wstring::npos; pos = out.find(key, pos + value.size())) {
        out.replace(pos, key.size(), value);
    }
    return out;
}

std::vector<SearchResultItem> Match(const std::wstring& query) {
    std::vector<SearchResultItem> out;
    const std::wstring q = Util::TrimW(query);
    if (q.empty()) return out;
    const std::wstring lower = Util::ToLowerW(q);

    const auto& skills = All();
    for (size_t i = 0; i < skills.size(); ++i) {
        const Skill& s = skills[i];
        if (lower.compare(0, s.trigger.size(), s.trigger) != 0) continue;
        if (lower.size() > s.trigger.size() && lower[s.trigger.size()] != L' ') continue;

        const std::wstring rest = Util::TrimW(q.substr(s.trigger.size()));
        SearchResultItem item;
        item.id = L"skill:" + std::to_wstring(i);
        item.type = ItemType::SystemCommand;
        item.title = rest.empty() ? s.name : s.name + L": " + rest;
        item.subtitle = !s.subtitle.empty() ? s.subtitle
                      : (s.target.find(L"{query}") != std::wstring::npos && rest.empty()) ? std::wstring(L"Type what to look for after “") + s.trigger + L"”"
                      : std::wstring(L"Your command • ") + s.type;
        item.accessory = L"Skill";
        item.iconGlyph = s.icon.empty() ? L"⚡" : s.icon;
        item.executionArg = rest;
        item.score = 1900;
        out.push_back(std::move(item));
    }
    return out;
}

bool Run(const SearchResultItem& item, bool& wantsChat, std::wstring& aiPrompt, std::wstring& error) {
    wantsChat = false;
    if (item.id.rfind(L"skill:", 0) != 0) { error = L"Not a skill"; return false; }
    const size_t index = static_cast<size_t>(_wtoi(item.id.c_str() + 6));
    const auto& skills = All();
    if (index >= skills.size()) { error = L"That skill is gone"; return false; }
    const Skill& s = skills[index];
    const std::wstring& query = item.executionArg;

    if (s.type == L"open_url") {
        WebSearch::LaunchBrowser(Fill(s.target, query, true));
        return true;
    }
    if (s.type == L"copy") {
        return Util::CopyToClipboard(Fill(s.target, query, false)) || (error = L"The clipboard is busy", false);
    }
    if (s.type == L"ai_prompt") {
        wantsChat = true;
        aiPrompt = Fill(s.target, query, false);
        return true;
    }
    // open / run
    const std::wstring file = Fill(s.target, query, false);
    const std::wstring args = Fill(s.args, query, false);
    HINSTANCE r = ShellExecuteW(nullptr, L"open", file.c_str(), args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        error = L"Windows couldn't open " + file;
        return false;
    }
    return true;
}

} // namespace Wincast::Engine::Skills
