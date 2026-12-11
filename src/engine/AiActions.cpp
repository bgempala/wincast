#include "engine/AiActions.h"
#include "engine/AppScanner.h"
#include "engine/Calculator.h"
#include "engine/CurrencyConverter.h"
#include "engine/WebSearch.h"
#include "engine/WindowManager.h"
#include "utils/ClipboardUtil.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include "Config.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <set>

namespace Wincast::Engine::Ai {

namespace {

const std::set<std::wstring>& KnownTypes() {
    static const std::set<std::wstring> types = {
        L"open_app", L"open_url", L"web_search", L"snap_window",
        L"copy", L"calculate", L"convert_currency", L"find_file",
        L"focus_app", L"inspect_app", L"click_control", L"type_text", L"press_keys", L"open_uri", L"wait", L"wait_for"
    };
    return types;
}

// Index just past the '}' matching the '{' at `open`, or npos.
size_t MatchBrace(const std::wstring& s, size_t open) {
    int depth = 0;
    bool inString = false;
    for (size_t i = open; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (inString) {
            if (c == L'\\') ++i;
            else if (c == L'"') inString = false;
            continue;
        }
        if (c == L'"') inString = true;
        else if (c == L'{') ++depth;
        else if (c == L'}') {
            if (--depth == 0) return i + 1;
        }
    }
    return std::wstring::npos;
}

std::wstring ScalarToWide(const Util::JsonValue& v) {
    if (v.is_string()) return Util::ToWide(v.as_string());
    if (v.is_bool()) return v.as_bool() ? L"true" : L"false";
    if (v.is_number()) {
        double d = v.as_double();
        return Util::FormatNumberWithCommas(d, d == static_cast<long long>(d) ? 0 : 6);
    }
    return {};
}

bool ParseActionJson(const std::wstring& json, Action& out) {
    auto parsed = Util::JsonValue::parse(Util::ToUtf8(json));
    if (!parsed || !parsed->is_object()) return false;

    std::wstring type;
    for (const char* key : { "type", "action", "name_of_action" }) {
        if (parsed->contains(key) && (*parsed)[key].is_string()) {
            type = Util::ToLowerW(Util::ToWide((*parsed)[key].as_string()));
            break;
        }
    }
    if (!KnownTypes().count(type)) return false;

    out.type = type;
    auto addArgs = [&](const Util::JsonValue& obj) {
        for (const auto& [k, v] : obj.as_object()) {
            std::wstring key = Util::ToLowerW(Util::ToWide(k));
            if (key == L"type" || key == L"action") continue;
            if (v.is_object() || v.is_array()) continue;
            out.args[key] = ScalarToWide(v);
        }
    };
    addArgs(*parsed);
    if (parsed->contains("args") && (*parsed)["args"].is_object()) addArgs((*parsed)["args"]);
    return true;
}

// Removes ```lang ... ``` fences that ended up empty after ACTION lines were cut out.
void RemoveEmptyFences(std::wstring& text) {
    size_t from = 0;
    for (;;) {
        size_t a = text.find(L"```", from);
        if (a == std::wstring::npos) return;
        size_t b = text.find(L"```", a + 3);
        if (b == std::wstring::npos) return;

        std::wstring inner = text.substr(a + 3, b - a - 3);
        // Drop an optional language tag on the first line
        size_t nl = inner.find(L'\n');
        std::wstring firstLine = Util::TrimW(inner.substr(0, nl));
        bool isTag = std::all_of(firstLine.begin(), firstLine.end(), [](wchar_t c) { return iswalpha(c); });
        std::wstring rest = isTag ? (nl == std::wstring::npos ? L"" : inner.substr(nl)) : inner;
        if (Util::TrimW(rest).empty()) {
            text.erase(a, b + 3 - a);
            from = a;
        } else {
            from = b + 3;
        }
    }
}

size_t FindIgnoreCase(const std::wstring& hay, const std::wstring& needleLower, size_t from) {
    std::wstring lower = Util::ToLowerW(hay);
    return lower.find(needleLower, from);
}

std::wstring HostOf(const std::wstring& url) {
    size_t s = url.find(L"://");
    s = (s == std::wstring::npos) ? 0 : s + 3;
    size_t e = url.find_first_of(L"/?#", s);
    return url.substr(s, e == std::wstring::npos ? std::wstring::npos : e - s);
}

} // namespace

namespace {

// Drops a trailing, incomplete UTF-8 sequence so partial chunks never produce replacement characters.
void TrimIncompleteUtf8(std::string& s) {
    size_t n = s.size();
    size_t back = 0;
    while (back < 4 && back < n && (static_cast<unsigned char>(s[n - 1 - back]) & 0xC0) == 0x80) ++back;
    if (back < n) {
        unsigned char lead = static_cast<unsigned char>(s[n - 1 - back]);
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (need > back + 1) s.erase(n - 1 - back);
    }
}

void AppendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

bool IsJsonSpace(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }

} // namespace

Util::JsonValue BuildReplySchema() {
    using Util::JsonValue;
    auto str = [] {
        JsonValue::ObjectType o;
        o["type"] = "string";
        return JsonValue(o);
    };

    JsonValue::ArrayType types;
    for (const char* t : { "open_app", "open_url", "web_search", "snap_window", "copy", "calculate", "convert_currency", "find_file",
                           "focus_app", "inspect_app", "click_control", "type_text", "press_keys", "open_uri", "wait", "wait_for" }) {
        types.emplace_back(t);
    }
    JsonValue::ObjectType typeProp;
    typeProp["type"] = "string";
    typeProp["enum"] = JsonValue(types);

    JsonValue::ObjectType actionProps;
    actionProps["type"] = JsonValue(typeProp);
    for (const char* k : { "name", "url", "query", "engine", "position", "text", "expression", "control", "keys", "uri", "ms" }) actionProps[k] = str();

    JsonValue::ArrayType requiredAction;
    requiredAction.emplace_back("type");
    JsonValue::ObjectType actionObj;
    actionObj["type"] = "object";
    actionObj["properties"] = JsonValue(actionProps);
    actionObj["required"] = JsonValue(requiredAction);

    JsonValue::ObjectType actionsArr;
    actionsArr["type"] = "array";
    actionsArr["items"] = JsonValue(actionObj);

    JsonValue::ObjectType props;
    props["reply"] = str();
    props["actions"] = JsonValue(actionsArr);

    JsonValue::ArrayType required;
    required.emplace_back("reply");
    required.emplace_back("actions");

    JsonValue::ObjectType root;
    root["type"] = "object";
    root["properties"] = JsonValue(props);
    root["required"] = JsonValue(required);
    return JsonValue(root);
}

std::wstring ExtractReplyText(const std::string& raw) {
    size_t key = raw.find("\"reply\"");
    if (key == std::string::npos) return {};
    size_t i = key + 7;
    while (i < raw.size() && IsJsonSpace(raw[i])) ++i;
    if (i >= raw.size() || raw[i] != ':') return {};
    ++i;
    while (i < raw.size() && IsJsonSpace(raw[i])) ++i;
    if (i >= raw.size() || raw[i] != '"') return {};
    ++i;

    std::string out;
    while (i < raw.size()) {
        char c = raw[i];
        if (c == '"') break; // end of the reply string
        if (c != '\\') {
            out += c;
            ++i;
            continue;
        }

        if (i + 1 >= raw.size()) break; // incomplete escape: wait for more data
        char e = raw[i + 1];
        switch (e) {
            case 'n': out += '\n'; i += 2; break;
            case 't': out += '\t'; i += 2; break;
            case 'r': case 'b': case 'f': i += 2; break;
            case '"': out += '"'; i += 2; break;
            case '\\': out += '\\'; i += 2; break;
            case '/': out += '/'; i += 2; break;
            case 'u': {
                if (i + 6 > raw.size()) { i = raw.size(); break; }
                unsigned cp = static_cast<unsigned>(std::strtoul(raw.substr(i + 2, 4).c_str(), nullptr, 16));
                i += 6;
                if (cp >= 0xD800 && cp <= 0xDBFF) { // surrogate pair needs its second half too
                    if (i + 6 > raw.size() || raw[i] != '\\' || raw[i + 1] != 'u') { i = raw.size(); break; }
                    unsigned lo = static_cast<unsigned>(std::strtoul(raw.substr(i + 2, 4).c_str(), nullptr, 16));
                    i += 6;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                AppendUtf8(out, cp);
                break;
            }
            default: out += e; i += 2; break;
        }
    }
    TrimIncompleteUtf8(out);
    return Util::ToWide(out);
}

std::vector<std::wstring> ActionLinesFromJson(const std::string& raw) {
    std::vector<std::wstring> lines;
    auto parsed = Util::JsonValue::parse(raw);
    if (!parsed || !parsed->is_object() || !(*parsed)["actions"].is_array()) return lines;
    const auto& actions = (*parsed)["actions"];
    for (size_t i = 0; i < actions.size() && i < 4; ++i) {
        if (actions[i].is_object()) lines.push_back(L"ACTION: " + Util::ToWide(actions[i].serialize(false)));
    }
    return lines;
}

std::wstring Action::Arg(const std::wstring& name) const {
    auto it = args.find(name);
    return it == args.end() ? std::wstring() : it->second;
}

std::wstring MemoryFile() { return Util::GetDataDir() + L"\\memory.md"; }

bool Remember(const std::wstring& factIn, std::wstring& error) {
    std::wstring fact = Util::TrimW(factIn);
    for (auto& c : fact) if (c == L'\r' || c == L'\n') c = L' ';
    if (fact.empty()) { error = L"Nothing to remember"; return false; }
    if (fact.size() > 500) fact.resize(500);
    std::error_code ec;
    const auto size = std::filesystem::file_size(std::filesystem::path(MemoryFile()), ec);
    if (!ec && size > 20000) { error = L"The memory file is full (20 KB); remove old lines from it in Settings > AI > Personal"; return false; }
    std::ofstream out(std::filesystem::path(MemoryFile()), std::ios::binary | std::ios::app);
    if (!out) { error = L"Couldn't write the memory file"; return false; }
    out << "- " << Util::ToUtf8(fact) << "\n";
    return true;
}

std::wstring PersonalPromptFor(const std::wstring& aboutMe, const std::wstring& memory, const std::wstring& answerLength) {
    std::wstring out;
    if (!Util::TrimW(aboutMe).empty()) out += L"\nAbout the user (they wrote this themselves): " + Util::TrimW(aboutMe);
    if (!Util::TrimW(memory).empty())
        out += L"\nThings the user asked you to remember (use them when relevant; don't recite them):\n" + Util::TrimW(memory);
    if (answerLength == L"short") out += L"\nKeep answers short: two or three sentences unless the user asks for more.";
    else if (answerLength == L"detailed") out += L"\nGive thorough answers: explain the reasoning and add an example when it helps.";
    return out;
}

std::wstring PersonalPrompt() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    std::wstring memory;
    if (cfg.aiMemory) {
        std::ifstream in(std::filesystem::path(MemoryFile()), std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (bytes.size() > 6000) bytes = bytes.substr(bytes.size() - 6000);   // the newest lines
        memory = Util::ToWide(bytes);
    }
    return PersonalPromptFor(cfg.aiAboutMe, memory, cfg.aiAnswerLength);
}

double CreativityTemperature(const std::wstring& creativity) {
    if (creativity == L"precise") return 0.15;
    if (creativity == L"creative") return 0.9;
    return -1.0;
}

std::wstring BuildSystemPrompt(bool actionsEnabled) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t date[64];
    swprintf_s(date, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);

    std::wstring p =
        L"You are Wincast AI, a fast assistant built into a Windows launcher. The user's PC runs Windows 11. "
        L"Current local time: ";
    p += date;
    p += L".\nAnswer briefly and directly in the user's language. Use plain text; put code in ``` fences. "
         L"When asked to rewrite, translate, summarize or draft text, reply with just the finished text so the user can copy it.\n";

    if (!actionsEnabled) return p;

    p += L"\nYou can also DO things on the user's PC. ALWAYS answer with a single JSON object of the form "
         L"{\"reply\": \"<what to tell the user>\", \"actions\": [<tasks to perform, or an empty list>]}.\n"
         L"Put your whole answer in \"reply\" (use \\n for line breaks, \\\" for quotes). Only add actions when the user clearly "
         L"asks you to DO something on the PC; for questions, greetings, small talk and writing tasks use \"actions\": []. "
         L"You know the current time (given above), so answer time and date questions yourself - never open a web page for them.\n"
         L"Each action looks like {\"type\":\"open_app\",\"name\":\"Chrome\"}. Task types and their fields:\n"
         L"- open_app (name): launch an installed application\n"
         L"- open_url (url): open a web page\n"
         L"- web_search (query, engine): engine is one of google, youtube, github, wikipedia, maps, reddit, stackoverflow, duckduckgo, bing\n"
         L"- snap_window (position): left, right, top, bottom, maximize, minimize, center or restore - moves the window the user was just in\n"
         L"- copy (text): put text on the clipboard - ONLY when the user explicitly says copy; the user can already copy your reply with Enter\n"
         L"- calculate (expression): calculate and copy the result, e.g. \"15% of 2340\"\n"
         L"- convert_currency (query): convert money and copy the result, e.g. \"100 usd to inr\"\n"
         L"- find_file (query): open the best matching file\n"
         L"Working INSIDE other apps:\n"
         L"- focus_app (name): open the app or bring it to the front. Always do this first before acting inside an app.\n"
         L"- inspect_app (): after focus_app, list the buttons/tabs/text boxes of that app. Every control has a number like [3]. The list is "
         L"sent back to you in the next message. Use it whenever you don't already know the controls.\n"
         L"- click_control (control): click a button, tab or menu item, or focus a text box. Use its NUMBER from the inspect_app list "
         L"(\"control\":\"3\") - or its exact name\n"
         L"- wait_for (control, ms): wait until a control (number or name) appears, up to ms (max 8000), e.g. after opening a page or dialog\n"
         L"- type_text (text): type text into the focused text box (\\n presses Enter)\n"
         L"- press_keys (keys): press shortcuts like \"ctrl+t\", or several separated by spaces: \"ctrl+l enter\"\n"
         L"- open_uri (uri): open an app deep link, the most reliable way when one exists: whatsapp://send?phone=<number with country code>&text=<text>, "
         L"spotify:search:<query>, mailto:<address>?subject=<s>&body=<b>, ms-settings:bluetooth, ms-settings:display ...\n"
         L"- wait (ms): pause up to 3000 ms\n"
         L"Plan like this: for in-app tasks reply with focus_app and inspect_app first (and nothing after them); when the control list "
         L"arrives, reply with the click_control / type_text / press_keys steps. Don't repeat steps that are already done. "
         L"If a step failed, say so in the reply instead of guessing.\n"
         L"If the user's clipboard contents are provided after their request they appear under [Clipboard].\n\n"
         L"Examples:\n"
         L"User: open spotify and snap this window to the right\n"
         L"{\"reply\":\"Opening Spotify and snapping the window to the right.\",\"actions\":[{\"type\":\"open_app\",\"name\":\"Spotify\"},{\"type\":\"snap_window\",\"position\":\"right\"}]}\n"
         L"User: search youtube for lofi hip hop\n"
         L"{\"reply\":\"Searching YouTube.\",\"actions\":[{\"type\":\"web_search\",\"query\":\"lofi hip hop\",\"engine\":\"youtube\"}]}\n"
         L"User: what is the capital of France?\n"
         L"{\"reply\":\"Paris.\",\"actions\":[]}\n"
         L"User: open notepad and type hello world\n"
         L"{\"reply\":\"Opening Notepad and typing it.\",\"actions\":[{\"type\":\"focus_app\",\"name\":\"Notepad\"},{\"type\":\"type_text\",\"text\":\"hello world\"}]}\n"
         L"User: in spotify search for lofi\n"
         L"{\"reply\":\"Searching Spotify.\",\"actions\":[{\"type\":\"open_uri\",\"uri\":\"spotify:search:lofi\"}]}\n"
         L"User: in whatsapp open the chat with Mom\n"
         L"{\"reply\":\"Opening WhatsApp to look for the chat.\",\"actions\":[{\"type\":\"focus_app\",\"name\":\"WhatsApp\"},{\"type\":\"inspect_app\"}]}\n"
         L"User: open github.com\n"
         L"{\"reply\":\"Opening GitHub.\",\"actions\":[{\"type\":\"open_url\",\"url\":\"https://github.com\"}]}\n"
         L"User: play some lofi on spotify\n"
         L"{\"reply\":\"Searching Spotify for lofi.\",\"actions\":[{\"type\":\"open_uri\",\"uri\":\"spotify:search:lofi\"}]}\n"
         L"User: wassup\n"
         L"{\"reply\":\"Hey! Not much - what can I help you with?\",\"actions\":[]}\n"
         L"User: open notepad and tell me a fun fact about owls\n"
         L"{\"reply\":\"Opening Notepad. Fun fact: owls can rotate their heads about 270 degrees.\",\"actions\":[{\"type\":\"open_app\",\"name\":\"Notepad\"}]}\n";
    return p;
}

ParsedReply ParseReply(const std::wstring& reply) {
    ParsedReply out;
    std::wstring text = reply;

    size_t pos = 0;
    while ((pos = FindIgnoreCase(text, L"action:", pos)) != std::wstring::npos) {
        size_t brace = text.find(L'{', pos + 7);
        bool onlySpaceBetween = brace != std::wstring::npos;
        for (size_t i = pos + 7; onlySpaceBetween && i < brace; ++i) {
            if (!iswspace(text[i]) && text[i] != L'`') onlySpaceBetween = false;
        }
        size_t end = onlySpaceBetween ? MatchBrace(text, brace) : std::wstring::npos;
        Action action;
        if (end != std::wstring::npos && ParseActionJson(text.substr(brace, end - brace), action)) {
            out.actions.push_back(std::move(action));
            text.erase(pos, end - pos);
        } else {
            pos += 7;
        }
        if (out.actions.size() >= 4) break; // sanity cap
    }

    // Some models answer with a bare JSON object instead of the ACTION: prefix.
    if (out.actions.empty()) {
        std::wstring trimmed = Util::TrimW(text);
        size_t brace = trimmed.find(L'{');
        if (brace != std::wstring::npos) {
            size_t end = MatchBrace(trimmed, brace);
            Action action;
            if (end != std::wstring::npos && ParseActionJson(trimmed.substr(brace, end - brace), action)) {
                out.actions.push_back(std::move(action));
                trimmed.erase(brace, end - brace);
                text = trimmed;
            }
        }
    }

    RemoveEmptyFences(text);
    out.text = Util::TrimW(text);
    return out;
}

bool LooksLikeAction(const std::wstring& partialReply) {
    std::wstring t = Util::ToLowerW(Util::TrimW(partialReply));
    if (t.empty()) return false;
    return t.rfind(L"action:", 0) == 0 || t[0] == L'{' || t.rfind(L"```json", 0) == 0 ||
           (t.rfind(L"```", 0) == 0 && t.find(L"action") != std::wstring::npos);
}

std::wstring StripThinking(const std::wstring& text) {
    std::wstring out = text;
    for (;;) {
        size_t open = out.find(L"<think>");
        if (open == std::wstring::npos) break;
        size_t close = out.find(L"</think>", open);
        if (close == std::wstring::npos) {
            out.erase(open); // still thinking: hide the unfinished block
            break;
        }
        out.erase(open, close + 8 - open);
    }
    return out;
}

std::wstring ExtractThinking(const std::wstring& text) {
    std::wstring out;
    size_t from = 0;
    for (;;) {
        const size_t open = text.find(L"<think>", from);
        if (open == std::wstring::npos) break;
        const size_t close = text.find(L"</think>", open + 7);
        const std::wstring part = Util::TrimW(text.substr(open + 7, close == std::wstring::npos ? std::wstring::npos : close - open - 7));
        if (!part.empty()) out += (out.empty() ? L"" : L"\n\n") + part;
        if (close == std::wstring::npos) break;
        from = close + 8;
    }
    return out;
}

bool WantsClipboard(const std::wstring& userText) {
    std::wstring t = Util::ToLowerW(userText);
    return t.find(L"clipboard") != std::wstring::npos || t.find(L"what i copied") != std::wstring::npos ||
           t.find(L"copied text") != std::wstring::npos;
}

namespace {

// True when `stem` starts a word in `text` ("maxim" matches "maximize", "open" doesn't match "reopen").
bool HasStem(const std::wstring& text, const std::wstring& stem) {
    for (size_t pos = text.find(stem); pos != std::wstring::npos; pos = text.find(stem, pos + 1)) {
        if (pos == 0 || !iswalnum(text[pos - 1])) return true;
    }
    return false;
}

bool HasAnyStem(const std::wstring& text, std::initializer_list<const wchar_t*> stems) {
    for (const wchar_t* s : stems) {
        if (HasStem(text, s)) return true;
    }
    return false;
}

bool HasDigit(const std::wstring& text) {
    return std::any_of(text.begin(), text.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

// True when `word` appears as a whole word ("window" matches "this window", not "Windows 11").
bool HasWord(const std::wstring& text, const std::wstring& word) {
    for (size_t pos = text.find(word); pos != std::wstring::npos; pos = text.find(word, pos + 1)) {
        const size_t end = pos + word.size();
        if ((pos == 0 || !iswalnum(text[pos - 1])) && (end >= text.size() || !iswalnum(text[end]))) return true;
    }
    return false;
}

// `routing`: deciding whether a fresh message should even get the action format. Prepositions ("in", "on") and the
// bare word "window" say nothing there - "how do I take a screenshot on Windows 11?" is a question - so they only
// count when checking an action the model already chose.
bool Justified(const Action& a, const std::wstring& t, bool routing);

} // namespace

bool IsActionJustified(const Action& a, const std::wstring& userText) {
    return Justified(a, Util::ToLowerW(userText), false);
}

namespace {

bool Justified(const Action& a, const std::wstring& t, bool routing) {
    if (routing) {
        if (a.type == L"open_url")    // "what does HTTP status 404 mean?" is a question; only a real link is a task
            return HasAnyStem(t, { L"open", L"go to", L"visit", L"browse", L"navigate", L"take me", L"http://", L"https://", L"www." });
        if (a.type == L"focus_app")
            return HasAnyStem(t, { L"open", L"launch", L"start", L"run", L"switch", L"go to", L"focus", L"bring up" });
        if (a.type == L"snap_window")
            return HasAnyStem(t, { L"snap", L"maxim", L"minim", L"fullscreen", L"full screen", L"tile" }) ||
                   (HasWord(t, L"window") && HasAnyStem(t, { L"move", L"center", L"centre", L"restore", L"half", L"left", L"right", L"put" }));
        if (a.type == L"inspect_app" || a.type == L"click_control" || a.type == L"press_keys")
            return HasAnyStem(t, { L"click", L"tap", L"press", L"type", L"send", L"message", L"text", L"search", L"play", L"pause",
                                   L"skip", L"next", L"previous", L"mute", L"unmute", L"volume", L"close", L"save", L"new", L"create", L"add",
                                   L"select", L"choose", L"switch", L"scroll", L"open", L"go to", L"enter", L"paste", L"reply", L"call",
                                   L"join", L"start", L"stop", L"upload", L"download", L"share", L"post", L"edit", L"set", L"turn", L"toggle",
                                   L"change" });
        if (a.type == L"type_text")   // "write hello in notepad": writing that names a place to write in
            return Justified(a, t, false) || (HasStem(t, L"write") && (HasWord(t, L"in") || HasWord(t, L"into")) && !HasStem(t, L"translat"));
    }

    if (a.type == L"open_app")
        return HasAnyStem(t, { L"open", L"launch", L"start", L"run", L"fire up", L"bring up", L"switch to", L"load", L"play" });
    if (a.type == L"open_url")
        return HasAnyStem(t, { L"open", L"go to", L"visit", L"browse", L"navigate", L"take me", L"http", L"www." });
    if (a.type == L"web_search")
        return HasAnyStem(t, { L"search", L"google", L"look up", L"lookup", L"find", L"youtube", L"bing", L"duckduckgo", L"wiki",
                               L"github", L"reddit", L"maps", L"stack overflow", L"stackoverflow", L"browse", L"show me" });
    if (a.type == L"snap_window")
        return HasAnyStem(t, { L"snap", L"move", L"maxim", L"minim", L"fullscreen", L"full screen", L"window", L"center", L"centre",
                               L"restore", L"half", L"left", L"right", L"tile", L"put this" });
    if (a.type == L"copy")
        return HasAnyStem(t, { L"copy", L"clipboard" });
    if (a.type == L"calculate")
        return HasDigit(t) && HasAnyStem(t, { L"calculate", L"calc", L"compute", L"work out", L"what is", L"what's", L"how much", L"percent", L"%", L"sum", L"times", L"plus", L"minus" });
    if (a.type == L"convert_currency")
        return HasDigit(t) && HasAnyStem(t, { L"convert", L"currency", L"exchange", L"worth", L"in usd", L"in inr", L"in eur", L" to ", L" in " });
    if (a.type == L"find_file")
        return HasAnyStem(t, { L"find", L"open", L"file", L"document", L"locate", L"where is", L"where's", L"show me", L"pull up" });
    if (a.type == L"focus_app")
        return HasAnyStem(t, { L"open", L"launch", L"start", L"run", L"switch", L"go to", L"focus", L"bring up", L"in ", L"on ", L"inside" });
    if (a.type == L"open_uri")
        return HasAnyStem(t, { L"open", L"send", L"message", L"text", L"play", L"search", L"call", L"email", L"mail", L"compose", L"show",
                               L"start", L"launch", L"go to", L"settings", L"join" });
    if (a.type == L"wait" || a.type == L"wait_for")
        return true;
    if (a.type == L"type_text")
        // "write" alone is a writing request ("write a haiku"); it means typing only when it names a place to write in
        return HasAnyStem(t, { L"type", L"enter", L"paste", L"send", L"message", L"text", L"reply", L"fill", L"input", L"dictate",
                               L"write in", L"write into", L"write on", L"put in", L"put into" });
    if (a.type == L"inspect_app" || a.type == L"click_control" || a.type == L"press_keys")
        return HasAnyStem(t, { L"click", L"tap", L"press", L"type", L"send", L"message", L"text", L"search", L"play", L"pause",
                               L"skip", L"next", L"previous", L"mute", L"unmute", L"volume", L"close", L"save", L"new", L"create", L"add",
                               L"select", L"choose", L"switch", L"scroll", L"open", L"go to", L"enter", L"paste", L"reply", L"call",
                               L"join", L"start", L"stop", L"upload", L"download", L"share", L"post", L"edit", L"set", L"turn", L"toggle",
                               L"change", L"in ", L"inside", L"on " });
    return false;
}

// True when any word (3+ letters) of `phrase` appears in `textLower`.
bool AnyWordIn(const std::wstring& phrase, const std::wstring& textLower, size_t minLen = 3) {
    std::wstring word;
    auto hit = [&]() { return word.size() >= minLen && textLower.find(word) != std::wstring::npos; };
    for (wchar_t c : phrase) {
        if (iswalnum(c)) {
            word += static_cast<wchar_t>(towlower(c));
        } else {
            if (hit()) return true;
            word.clear();
        }
    }
    return hit();
}

std::wstring StripWww(std::wstring host) {
    host = Util::ToLowerW(host);
    if (host.rfind(L"www.", 0) == 0) host.erase(0, 4);
    return host;
}

} // namespace

bool ArgsMatchRequest(const Action& a, const std::wstring& userText) {
    const std::wstring t = Util::ToLowerW(userText);
    if (a.type == L"open_app" || a.type == L"focus_app") {
        std::wstring name = a.Arg(L"name");
        if (name.empty()) name = a.Arg(L"app");
        return AnyWordIn(name, t);
    }
    if (a.type == L"open_url") {
        std::wstring host = StripWww(HostOf(a.Arg(L"url")));
        size_t dot = host.rfind(L'.');
        std::wstring stem = dot == std::wstring::npos ? host : host.substr(0, dot); // "github.com" -> "github"
        return stem.size() >= 3 && t.find(stem) != std::wstring::npos;
    }
    // web_search is not relaxed: its words always come from the user, so "naming the target" proves nothing
    if (a.type == L"find_file") return AnyWordIn(a.Arg(L"query"), t, 3);
    if (a.type == L"open_uri") {
        std::wstring uri = a.Arg(L"uri");
        if (uri.empty()) uri = a.Arg(L"url");
        size_t colon = uri.find(L':');
        return colon != std::wstring::npos && AnyWordIn(uri.substr(0, colon), t, 3);
    }
    // calculate / convert_currency: the numbers must come from the user
    if (a.type == L"calculate" || a.type == L"convert_currency") {
        std::wstring q = a.type == L"calculate" ? a.Arg(L"expression") : a.Arg(L"query");
        std::wstring digits;
        for (wchar_t c : q) if (c >= L'0' && c <= L'9') digits += c;
        return digits.size() >= 1 && t.find(digits.substr(0, std::min<size_t>(digits.size(), 2))) != std::wstring::npos;
    }
    // Typing, clicking, key presses, copying and window moves must be asked for in words: never relaxed.
    return false;
}

namespace {

// The English trigger words can't judge text in another language: mostly non-Latin script, or Latin
// script without a single common English word ("ouvre chrome", "abre spotify").
bool LooksNonEnglish(const std::wstring& userText) {
    size_t letters = 0, nonLatin = 0;
    for (wchar_t c : userText) {
        if (!iswalpha(c)) continue;
        ++letters;
        if (c > 0x024F) ++nonLatin;
    }
    if (letters > 0 && nonLatin * 10 > letters * 3) return true;

    {
        static const std::set<std::wstring> stopwords = {
            L"the", L"a", L"an", L"is", L"are", L"was", L"were", L"what", L"who", L"why", L"how", L"when", L"where", L"which",
            L"of", L"to", L"in", L"on", L"for", L"and", L"or", L"it", L"this", L"that", L"i", L"you", L"me", L"my", L"can",
            L"do", L"does", L"did", L"please", L"with", L"about", L"tell", L"explain", L"give", L"make", L"not", L"be", L"so",
            L"translate", L"into", L"from", L"some", L"good", L"morning", L"night", L"your", L"just", L"would", L"could", L"should",
            L"like", L"hi", L"hey", L"hello", L"thanks", L"thank", L"yes", L"no", L"more", L"less", L"show", L"find", L"get", L"let",
            L"have", L"has", L"will", L"if", L"but", L"as", L"at", L"by", L"we", L"they", L"he", L"she", L"his", L"her", L"our",
            L"people", L"say", L"says", L"why", L"want", L"need", L"know", L"think", L"write", L"summarize", L"rewrite", L"list"
        };
        std::wstring lowered = Util::ToLowerW(userText);
        size_t words = 0;
        bool english = false;
        std::wstring word;
        auto flush = [&]() {
            if (word.empty()) return;
            ++words;
            if (stopwords.count(word)) english = true;
            word.clear();
        };
        for (wchar_t c : lowered) {
            if (iswalpha(c) || c == L'\'') word += c; else flush();
        }
        flush();
        if (words >= 2 && !english) return true;
    }
    return false;
}

} // namespace

bool IsActionAllowed(const Action& a, const std::wstring& userText) {
    if (IsActionJustified(a, userText)) return true;
    // Another language: no trigger words to check, so accept an action whose target the user named
    return LooksNonEnglish(userText) && ArgsMatchRequest(a, userText);
}

int ApprovalAnswer(const std::wstring& userText) {
    // Lower case, punctuation and emoji-free, single spaces
    std::wstring t;
    for (wchar_t c : Util::ToLowerW(userText)) {
        if (iswalnum(c) || c == L'\'') t += c;
        else if (!t.empty() && t.back() != L' ') t += L' ';
    }
    while (!t.empty() && t.back() == L' ') t.pop_back();
    if (userText.find(L"👍") != std::wstring::npos && t.empty()) return 1;
    if (t.empty() || t.size() > 40) return 0;
    static const std::set<std::wstring> yes = {
        L"y", L"yes", L"yeah", L"yea", L"yep", L"yup", L"ya", L"yes please", L"yes do it", L"yes go ahead", L"ok", L"okay", L"k", L"kk",
        L"ok do it", L"okay do it", L"ok go ahead", L"ok go", L"sure", L"sure go ahead", L"go", L"go ahead", L"do it", L"do it please",
        L"please do", L"please do it", L"please", L"run it", L"approve", L"approved", L"confirm", L"confirmed", L"continue", L"proceed",
        L"alright", L"all right", L"fine", L"sounds good", L"go for it", L"yes go for it", L"of course", L"absolutely", L"yes sure",
        L"ok sure", L"yes ok", L"ok yes", L"yess", L"yesss", L"okk", L"haan", L"ha", L"han" };
    static const std::set<std::wstring> no = {
        L"n", L"no", L"nope", L"nah", L"no thanks", L"no thank you", L"cancel", L"stop", L"don't", L"dont", L"do not", L"don't do it",
        L"dont do it", L"skip", L"skip it", L"never mind", L"nevermind", L"no don't", L"no dont", L"wait", L"hold on", L"not now", L"nahi" };
    // "Always allow this": yes, and remember it (only offered where a remembered OK can cover the step)
    static const std::set<std::wstring> always = {
        L"always", L"always allow", L"always allow this", L"allow always", L"yes always", L"always yes", L"ok always", L"always ok",
        L"don't ask again", L"dont ask again", L"yes don't ask again", L"yes dont ask again", L"remember", L"remember this",
        L"yes remember", L"yes and remember", L"always do it", L"always send" };
    if (always.count(t)) return 2;
    if (yes.count(t)) return 1;
    if (no.count(t)) return -1;
    return 0;
}

bool MayWantAction(const std::wstring& userText) {
    if (LooksNonEnglish(userText)) return true;
    // "15% of 2340", "5*7", "$20 to inr": numbers with a math or currency symbol
    if (HasDigit(userText) && userText.find_first_of(L"%+*/^=$€£₹") != std::wstring::npos) return true;
    const std::wstring t = Util::ToLowerW(userText);
    for (const auto& type : KnownTypes()) {
        if (type == L"wait" || type == L"wait_for") continue; // always "justified": says nothing about the request
        Action probe;
        probe.type = type;
        if (Justified(probe, t, true)) return true;
    }
    return false;
}

bool IsAutomation(const Action& a) {
    return a.type == L"click_control" || a.type == L"type_text" || a.type == L"press_keys";
}

bool IsObservation(const Action& a) {
    return a.type == L"inspect_app";
}

std::wstring Describe(const Action& a) {
    auto clip = [](std::wstring s, size_t n) {
        for (auto& c : s) if (c == L'\n' || c == L'\r') c = L' ';
        if (s.size() > n) s = s.substr(0, n) + L"…";
        return s;
    };
    if (a.type == L"open_app") return L"Open " + clip(a.Arg(L"name"), 40);
    if (a.type == L"focus_app") return L"Switch to " + clip(a.Arg(L"name").empty() ? a.Arg(L"app") : a.Arg(L"name"), 40);
    if (a.type == L"inspect_app") return L"Look at the app's controls";
    if (a.type == L"click_control") return L"Click “" + clip(a.Arg(L"control").empty() ? a.Arg(L"name") : a.Arg(L"control"), 40) + L"”";
    if (a.type == L"type_text") return L"Type “" + clip(a.Arg(L"text"), 50) + L"”";
    if (a.type == L"press_keys") return L"Press " + clip(a.Arg(L"keys"), 40);
    if (a.type == L"open_uri") return L"Open " + clip(a.Arg(L"uri"), 50);
    if (a.type == L"open_url") return L"Open " + clip(a.Arg(L"url"), 50);
    if (a.type == L"web_search") return L"Search for “" + clip(a.Arg(L"query"), 40) + L"”";
    if (a.type == L"snap_window") return L"Snap window " + a.Arg(L"position");
    if (a.type == L"copy") return L"Copy to clipboard";
    if (a.type == L"calculate") return L"Calculate " + clip(a.Arg(L"expression"), 40);
    if (a.type == L"convert_currency") return L"Convert " + clip(a.Arg(L"query"), 40);
    if (a.type == L"find_file") return L"Open file “" + clip(a.Arg(L"query"), 40) + L"”";
    if (a.type == L"wait") return L"Wait";
    if (a.type == L"wait_for") return L"Wait for “" + clip(a.Arg(L"control").empty() ? a.Arg(L"name") : a.Arg(L"control"), 40) + L"”";
    return a.type;
}

ActionResult Execute(const Action& a) {
    ExecContext ctx;
    return Execute(a, ctx);
}

ActionResult Execute(const Action& a, ExecContext& ctx) {
    ActionResult r;
    auto& scanner = AppScanner::Instance();

    if (a.type == L"open_app") {
        std::wstring name = a.Arg(L"name");
        if (name.empty()) name = a.Arg(L"app");
        auto apps = scanner.SearchApps(name, 1);
        if (apps.empty()) {
            r.message = L"Couldn't find an app called “" + name + L"”";
            return r;
        }
        r.ok = scanner.ExecuteItem(apps[0], ActionType::Open);
        r.message = r.ok ? L"Opened " + apps[0].title : L"Couldn't open " + apps[0].title;
    } else if (a.type == L"open_url") {
        std::wstring url = Util::TrimW(a.Arg(L"url"));
        std::wstring lower = Util::ToLowerW(url);
        if (lower.rfind(L"http://", 0) != 0 && lower.rfind(L"https://", 0) != 0) {
            if (lower.find(L'.') != std::wstring::npos && lower.find(L' ') == std::wstring::npos && lower.find(L':') == std::wstring::npos) {
                url = L"https://" + url;
            } else {
                r.message = L"Only web addresses can be opened";
                return r;
            }
        }
        WebSearch::LaunchBrowser(url);
        r.ok = true;
        r.message = L"Opened " + HostOf(url);
    } else if (a.type == L"web_search") {
        std::wstring query = a.Arg(L"query");
        if (query.empty()) {
            r.message = L"No search query given";
            return r;
        }
        WebSearch::LaunchBrowser(WebSearch::UrlForEngine(a.Arg(L"engine"), query));
        r.ok = true;
        r.message = L"Searched for “" + query + L"”";
    } else if (a.type == L"snap_window") {
        static const std::map<std::wstring, WindowSnapType> positions = {
            { L"left", WindowSnapType::LeftHalf }, { L"right", WindowSnapType::RightHalf },
            { L"top", WindowSnapType::TopHalf }, { L"bottom", WindowSnapType::BottomHalf },
            { L"maximize", WindowSnapType::Maximize }, { L"max", WindowSnapType::Maximize }, { L"fullscreen", WindowSnapType::Maximize },
            { L"minimize", WindowSnapType::Minimize }, { L"min", WindowSnapType::Minimize },
            { L"center", WindowSnapType::Center }, { L"restore", WindowSnapType::Restore }
        };
        std::wstring pos = Util::ToLowerW(a.Arg(L"position"));
        auto it = positions.find(pos);
        if (it == positions.end()) {
            r.message = L"Unknown window position “" + pos + L"”";
            return r;
        }
        // The app this task opened, when there is one; otherwise the window the user was in
        HWND target = ctx.target.hwnd && IsWindow(ctx.target.hwnd) ? ctx.target.hwnd : nullptr;
        r.ok = WindowManager::Instance().SnapWindow(it->second, target);
        r.message = r.ok ? (ctx.target.title.empty() || !target ? std::wstring(L"Window") : ctx.target.title) + L" → " + pos : L"No window to move";
    } else if (a.type == L"copy") {
        std::wstring text = a.Arg(L"text");
        r.ok = !text.empty() && Util::CopyToClipboard(text);
        r.message = r.ok ? L"Copied to clipboard" : L"Nothing to copy";
    } else if (a.type == L"calculate") {
        auto calc = Calculator::Evaluate(a.Arg(L"expression"));
        if (!calc) {
            r.message = L"Couldn't calculate “" + a.Arg(L"expression") + L"”";
            return r;
        }
        Util::CopyToClipboard(calc->displayValue);
        r.ok = true;
        r.message = L"= " + calc->displayValue + L" (copied)";
    } else if (a.type == L"convert_currency") {
        auto conv = CurrencyConverter::Instance().Convert(a.Arg(L"query"));
        if (!conv) {
            r.message = L"Couldn't convert “" + a.Arg(L"query") + L"”";
            return r;
        }
        Util::CopyToClipboard(Util::FormatNumberWithCommas(conv->toAmount) + L" " + conv->toCode);
        r.ok = true;
        r.message = conv->displayValue + L" (copied)";
    } else if (a.type == L"find_file") {
        auto hits = scanner.Search(a.Arg(L"query"), 12);
        auto it = std::find_if(hits.begin(), hits.end(), [](const SearchResultItem& i) { return i.type == ItemType::File; });
        if (it == hits.end()) {
            r.message = L"No file matching “" + a.Arg(L"query") + L"”";
            return r;
        }
        r.ok = scanner.ExecuteItem(*it, ActionType::Open);
        r.message = r.ok ? L"Opened " + it->title : L"Couldn't open " + it->title;
    } else if (a.type == L"focus_app") {
        std::wstring name = a.Arg(L"name");
        if (name.empty()) name = a.Arg(L"app");
        std::wstring error;
        r.ok = Automation::FocusApp(name, ctx.target, error);
        r.message = r.ok ? L"Switched to " + name : error;
    } else if (a.type == L"inspect_app") {
        r.ok = true;
        r.message = L"Looked at the app";
    } else if (a.type == L"click_control" || a.type == L"type_text" || a.type == L"press_keys") {
        // Make sure the keystrokes / clicks land in the app the task is about
        std::wstring appHint = a.Arg(L"app");
        if (!appHint.empty() && (!ctx.target.hwnd || !IsWindow(ctx.target.hwnd))) {
            std::wstring error;
            if (!Automation::FocusApp(appHint, ctx.target, error)) {
                r.message = error;
                return r;
            }
        }
        if (ctx.target.hwnd && IsWindow(ctx.target.hwnd)) {
            if (!Automation::BringToForeground(ctx.target.hwnd)) {
                r.message = L"Couldn't get back to " + (ctx.target.title.empty() ? std::wstring(L"the app") : ctx.target.title);
                return r;
            }
            Sleep(150);
        } else if (!Automation::CurrentForeignWindow(ctx.target)) {
            r.message = L"No app window to work in";
            return r;
        }

        std::wstring error;
        if (a.type == L"click_control") {
            std::wstring control = a.Arg(L"control");
            if (control.empty()) control = a.Arg(L"name");
            r.ok = Automation::ClickControl(ctx.target.hwnd, control, error);
            r.message = error; // ClickControl reports success text through the same string
        } else if (a.type == L"type_text") {
            std::wstring text = a.Arg(L"text");
            r.ok = Automation::TypeText(text, error);
            r.message = r.ok ? L"Typed “" + (text.size() > 40 ? text.substr(0, 40) + L"…" : text) + L"”" : error;
        } else {
            r.ok = Automation::PressKeys(a.Arg(L"keys"), error);
            r.message = r.ok ? L"Pressed " + a.Arg(L"keys") : error;
        }
        Sleep(250);
    } else if (a.type == L"open_uri") {
        std::wstring error;
        std::wstring uri = Util::TrimW(a.Arg(L"uri"));
        if (uri.empty()) uri = Util::TrimW(a.Arg(L"url"));
        r.ok = Automation::OpenUri(uri, error);
        r.message = r.ok ? L"Opened " + (uri.size() > 50 ? uri.substr(0, 50) + L"…" : uri) : error;
    } else if (a.type == L"wait") {
        int ms = _wtoi(a.Arg(L"ms").c_str());
        Sleep(static_cast<DWORD>(std::clamp(ms, 100, 3000)));
        r.ok = true;
        r.message = L"Waited";
    } else if (a.type == L"wait_for") {
        // Until a control shows up, instead of guessing a pause
        std::wstring control = a.Arg(L"control");
        if (control.empty()) control = a.Arg(L"name");
        if (!ctx.target.hwnd || !IsWindow(ctx.target.hwnd)) Automation::CurrentForeignWindow(ctx.target);
        int ms = _wtoi(a.Arg(L"ms").c_str());
        r.ok = Automation::WaitForControl(ctx.target.hwnd, control, ms > 0 ? ms : 3000, r.message);
    } else {
        r.message = L"Unsupported task";
    }
    return r;
}

} // namespace Wincast::Engine::Ai
