#include "engine/Harness.h"
#include "engine/CloudAi.h"
#include "engine/CodeTools.h"
#include "engine/OllamaClient.h"
#include "Config.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <mutex>
#include <optional>
#include <set>

namespace Wincast::Engine::Harness {

using Json = Util::JsonValue;

namespace {

bool StartsWith(const std::wstring& s, const wchar_t* prefix) { return s.rfind(prefix, 0) == 0; }

// `word` starts a word somewhere in `lower` ("organi" matches "organize"; "pic" doesn't match "topic")
bool HasWordStart(const std::wstring& lower, const std::wstring& word) {
    for (size_t p = lower.find(word); p != std::wstring::npos; p = lower.find(word, p + 1)) {
        if (p == 0 || !iswalnum(lower[p - 1])) return true;
    }
    return false;
}

bool AnyWord(const std::wstring& lower, std::initializer_list<const wchar_t*> words) {
    for (const wchar_t* w : words) if (HasWordStart(lower, w)) return true;
    return false;
}

} // namespace

// ---- Model profiles ------------------------------------------------------------------------------------------------

double ParamBillions(const std::wstring& modelIn) {
    const std::wstring m = Util::ToLowerW(modelIn);
    double best = 0;
    for (size_t i = 0; i < m.size(); ++i) {
        if (m[i] != L'b' || i == 0 || !iswdigit(m[i - 1])) continue;
        if (i + 1 < m.size() && iswalnum(m[i + 1])) continue;          // "12bit" isn't a size
        size_t start = i;
        while (start > 0 && (iswdigit(m[start - 1]) || m[start - 1] == L'.')) --start;
        if (start > 0 && iswalpha(m[start - 1]) && m[start - 1] != L'e') continue;   // "v3b"... but "e2b" is Gemma's effective size
        const double v = _wtof(m.substr(start, i - start).c_str());
        if (v > 0 && v < 1000) best = std::max(best, v);
    }
    return best;
}

Profile ProfileFor(const std::wstring& provider, const std::wstring& model, bool vision, int numCtx) {
    Profile p;
    p.provider = provider.empty() ? L"ollama" : provider;
    p.model = model;
    p.vision = vision;
    const std::wstring m = Util::ToLowerW(model);
    if (p.provider == L"ollama") {
        p.contextTokens = numCtx > 0 ? numCtx : 8192;
        p.replyTokens = p.contextTokens / 2;   // no reply limit of its own: the window is shared by question and reply
        p.limit = Limit::Vram;
        p.fullToolList = p.contextTokens >= 32768;
        const double b = ParamBillions(m);
        // Gemma 4 12B passed the tool and screen evals (8 Nov benchmark); other 7B+ models get the normal tools, small
        // ones (the 2B-4B backup models) a low-risk set
        if (b >= 7 && (m.find(L"gemma-4") != std::wstring::npos || m.find(L"gemma4") != std::wstring::npos)) p.trust = 2;
        else if (b > 0 && b < 7) p.trust = 0;
        else p.trust = 1;
        return p;
    }
    if (p.provider == L"claude_code") {
        p.contextTokens = 200000;
        p.replyTokens = 32000;   // Claude Code's own default reply limit
        p.limit = Limit::Requests;
        p.fullToolList = true;
        p.vision = true;
        p.trust = 2;
        return p;
    }
    p.limit = Limit::Requests;
    // Cloud models get packs too (speed plan, item 3): the full list is about 5K tokens on every round. A pack set always
    // gives the same bytes in the same order, so the provider's prefix cache keeps hitting; a missing group comes with
    // more_tools.
    p.fullToolList = false;
    p.historyTokens = 48000;   // cloud models see far more, but every token costs money and time
    p.toolRoundTokens = 16000;
    if (p.provider == L"gemini") {
        p.contextTokens = 1000000;
        p.replyTokens = 8192;   // no maxOutputTokens is sent; the smallest default among the Gemini models
        p.nativeWeb = true;
        p.vision = true;
        p.trust = 2;
        // AI Studio's free tier, per model (27 Nov): Flash-Lite 15 a minute / 500 a day; the other Flash models 5 / 20
        if (m.empty() || m.find(L"flash-lite") != std::wstring::npos) { p.perMinute = 15; p.perDay = 500; }
        else if (m.find(L"flash") != std::wstring::npos) { p.perMinute = 5; p.perDay = 20; }
    } else if (p.provider == L"openai") {
        p.contextTokens = 128000;
        p.replyTokens = 16384;   // no limit is sent; the smaller models' maximum
        p.vision = true;
        p.trust = 2;
    } else if (p.provider == L"anthropic") {
        p.contextTokens = 200000;
        p.replyTokens = 4096;   // the max_tokens Wincast asks Anthropic for
        p.vision = true;
        p.trust = 2;
    } else if (p.provider == L"openrouter") {
        const bool free = m.empty() || m == L"openrouter/free" || (m.size() > 5 && m.compare(m.size() - 5, 5, L":free") == 0);
        p.contextTokens = 32768;
        p.historyTokens = 24000;
        p.toolRoundTokens = 12000;
        p.replyTokens = 8192;   // kOpenRouterMaxTokens
        if (free) { p.perMinute = 20; p.perDay = 50; }
        p.trust = 1;   // free models vary a lot
    } else {
        // A custom OpenAI-compatible server is usually a local one (LM Studio, llama.cpp): treat it like a local model
        p.contextTokens = numCtx > 0 ? numCtx : 8192;
        p.historyTokens = 0;
        p.toolRoundTokens = 0;
        p.replyTokens = p.contextTokens / 2;
        p.limit = Limit::Vram;
        p.fullToolList = false;
        p.trust = 1;
    }
    return p;
}

Profile CurrentProfile() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    const std::wstring provider = cfg.aiProvider.empty() ? L"ollama" : cfg.aiProvider;
    if (provider == L"ollama") {
        auto& client = OllamaClient::Instance();
        const std::wstring model = client.ActiveModel();
        bool vision = false;
        for (const auto& m : client.Models()) if (m.name == model) vision = m.vision;
        return ProfileFor(provider, model, vision, OllamaClient::ContextSize());
    }
    if (provider == L"claude_code") return ProfileFor(provider, L"Claude Code", true, 0);
    std::wstring model = cfg.cloudModel;
    if (CloudAi::Settings s; CloudAi::CurrentSettings(s)) {
        if (const std::wstring m = CloudAi::EffectiveModel(s); !m.empty()) model = m;
    }
    return ProfileFor(provider, model, true, OllamaClient::ContextSize());
}

// ---- Counting tokens -----------------------------------------------------------------------------------------------

namespace {
std::mutex g_ratioMutex;
std::map<std::wstring, double> g_ratio;
}

double TokenRatioFrom(double current, size_t estimated, long long measured) {
    if (estimated < 500 || measured <= 0) return current;
    // A prompt Ollama found mostly in its cache reports only the new part: that says nothing about the ratio
    if (static_cast<double>(measured) < static_cast<double>(estimated) * current * 0.6) return current;
    const double seen = std::clamp(static_cast<double>(measured) / static_cast<double>(estimated), 0.55, 1.1);
    // Lean towards the higher (safer) value; a new measurement moves it half way
    return std::clamp(std::max(seen, (current + seen) / 2.0 - 0.02), 0.55, 1.1);
}

void NoteMeasured(const std::wstring& model, size_t estimated, long long measured) {
    if (model.empty()) return;
    std::lock_guard lock(g_ratioMutex);
    auto it = g_ratio.find(model);
    const double current = it == g_ratio.end() ? 1.0 : it->second;
    g_ratio[model] = TokenRatioFrom(current, estimated, measured);
}

double TokenRatio(const std::wstring& model) {
    std::lock_guard lock(g_ratioMutex);
    auto it = g_ratio.find(model);
    return it == g_ratio.end() ? 1.0 : it->second;
}

// ---- Context budget ------------------------------------------------------------------------------------------------

double SizeInLine(const std::wstring& lineIn) {
    const std::wstring line = Util::ToLowerW(lineIn);
    double best = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        if (!iswdigit(line[i]) || (i > 0 && (iswalnum(line[i - 1]) || line[i - 1] == L'.'))) continue;
        size_t j = i;
        while (j < line.size() && (iswdigit(line[j]) || line[j] == L'.' || line[j] == L',')) ++j;
        std::wstring num = line.substr(i, j - i);
        num.erase(std::remove(num.begin(), num.end(), L','), num.end());
        size_t k = j;
        while (k < line.size() && line[k] == L' ') ++k;
        double mult = 0;
        auto unit = [&](const wchar_t* u) {
            const size_t n = wcslen(u);
            return line.compare(k, n, u) == 0 && (k + n >= line.size() || !iswalpha(line[k + n]));
        };
        if (unit(L"tb")) mult = 1e12;
        else if (unit(L"gb")) mult = 1e9;
        else if (unit(L"mb")) mult = 1e6;
        else if (unit(L"kb")) mult = 1e3;
        else if (unit(L"bytes")) mult = 1;
        if (mult > 0) best = std::max(best, _wtof(num.c_str()) * mult);
        i = j;
    }
    return best;
}

std::wstring DigestResult(const std::wstring& text, size_t capChars, const std::wstring& request, const std::wstring& savedPath) {
    static const std::wstring kMark = L"[… cut to fit the model's memory …]";
    if (text.size() <= capChars || capChars < 60) return text.size() <= capChars ? text : text.substr(0, capChars);
    const std::wstring where = savedPath.empty() ? std::wstring() : L" The full text is saved in " + savedPath + L" (read_file can open it).";
    std::vector<std::wstring> lines = Util::SplitW(text, L'\n');
    if (lines.size() < 8) {
        const std::wstring note = L"\n" + kMark + where + L"\n";
        const size_t room = capChars > note.size() + 20 ? capChars - note.size() : 20;
        return text.substr(0, room * 2 / 3) + note + text.substr(text.size() - room / 3);
    }
    const size_t headRoom = capChars * 45 / 100, tailRoom = capChars * 20 / 100, pickRoom = capChars * 30 / 100;
    size_t head = 0, used = 0;
    while (head < lines.size() && used + lines[head].size() + 1 <= headRoom) used += lines[head++].size() + 1;
    if (head == 0) head = 1;
    size_t tail = lines.size(), tailUsed = 0;
    while (tail > head + 1 && tailUsed + lines[tail - 1].size() + 1 <= tailRoom) tailUsed += lines[--tail].size() + 1;
    if (tail <= head) return text.substr(0, capChars);

    // The rare words of the request ("holiday", "invoice"): words of 4+ letters found in under 10% of the lines
    std::vector<std::wstring> rare;
    {
        std::wstring word;
        const std::wstring r = Util::ToLowerW(request) + L" ";
        for (wchar_t c : r) {
            if (iswalnum(c)) { word += c; continue; }
            if (word.size() >= 4) {
                size_t hits = 0;
                for (const auto& l : lines) if (Util::ToLowerW(l).find(word) != std::wstring::npos) ++hits;
                if (hits > 0 && hits * 10 < lines.size()) rare.push_back(word);
            }
            word.clear();
        }
    }
    // Lines from the cut part that stand out: the 5 largest sizes, then lines with a rare request word
    std::vector<std::pair<double, size_t>> sized;
    for (size_t i = head; i < tail; ++i) if (double s = SizeInLine(lines[i]); s > 0) sized.push_back({ s, i });
    std::sort(sized.begin(), sized.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::set<size_t> picked;
    size_t pickUsed = 0;
    auto pick = [&](size_t i) {
        if (picked.count(i) || pickUsed + lines[i].size() + 1 > pickRoom) return;
        picked.insert(i);
        pickUsed += lines[i].size() + 1;
    };
    for (size_t i = 0; i < sized.size() && i < 5; ++i) pick(sized[i].second);
    for (size_t i = head; i < tail && !rare.empty(); ++i) {
        const std::wstring l = Util::ToLowerW(lines[i]);
        for (const auto& w : rare) if (l.find(w) != std::wstring::npos) { pick(i); break; }
    }

    std::wstring out;
    for (size_t i = 0; i < head; ++i) out += lines[i] + L"\n";
    out += kMark + L"\n(" + std::to_wstring(tail - head) + L" of " + std::to_wstring(lines.size()) + L" lines left out." + where + L")\n";
    if (!picked.empty()) {
        out += L"Lines from the left-out part that stand out (largest sizes, words from the request):\n";
        for (size_t i : picked) out += lines[i] + L"\n";
        out += L"[end of those lines]\n";
    }
    for (size_t i = tail; i < lines.size(); ++i) out += lines[i] + (i + 1 < lines.size() ? L"\n" : L"");
    return out;
}

// ---- Tool packs ----------------------------------------------------------------------------------------------------

unsigned PackOf(const std::wstring& tool) {
    static const std::map<std::wstring, unsigned> packs = {
        { L"get_active_window", kCore }, { L"get_selected_text", kCore }, { L"read_screen_text", kCore }, { L"open_app", kCore },
        { L"open_url", kCore }, { L"web_search", kCore }, { L"look_up", kCore }, { L"system_status", kCore }, { L"calculate", kCore },
        { L"list_folder", kFiles }, { L"find_files", kFiles }, { L"search_in_files", kFiles }, { L"read_file", kFiles }, { L"open_file", kFiles },
        { L"sort_files", kFiles }, { L"organize_files", kFiles }, { L"move_items", kFiles }, { L"rename_item", kFiles },
        { L"create_folder", kFiles }, { L"create_text_file", kFiles }, { L"undo_file_changes", kFiles },
        { L"inspect_app", kApps }, { L"click_control", kApps }, { L"type_text", kApps }, { L"press_keys", kApps }, { L"window_control", kApps },
        { L"list_windows", kApps }, { L"switch_to_window", kApps }, { L"look_at_screen", kApps },
        { L"click_at", kMouse }, { L"click_text", kMouse }, { L"scroll", kMouse }, { L"drag", kMouse },
        { L"media_control", kEveryday }, { L"set_timer", kEveryday }, { L"set_reminder", kEveryday }, { L"cancel_timer", kEveryday },
        { L"convert_currency", kEveryday }, { L"world_time", kEveryday }, { L"open_settings", kEveryday }, { L"system_action", kEveryday },
        { L"copy_to_clipboard", kEveryday }, { L"get_clipboard", kEveryday }, { L"remember", kEveryday }, { L"run_skill", kEveryday },
        { L"run_command", kCommand }, { L"save_work_files", kCommand },
        { L"controller_explain", kController }, { L"controller_set_binding", kController }, { L"hotkey_set_binding", kController },
        { L"read_page", kWeb },
        { L"task_done", kCore }, { L"more_tools", kCore },
    };
    if (auto it = packs.find(tool); it != packs.end()) return it->second;
    if (tool.find(L"__") != std::wstring::npos) return kConnectors;
    if (Code::IsCodeTool(tool)) return kCode;
    return kCore;   // unknown names stay visible rather than vanish
}

unsigned AllowedPacks(int trust) {
    if (trust <= 0) return kCore | kEveryday | kFiles | kWeb;   // the backup model: looking, everyday things, the undoable file tools
    if (trust == 1) return kAllPacks & ~kMouse;                 // clicking by position needs a model that passed the screen eval
    return kAllPacks;
}

unsigned PacksFor(const std::wstring& request, unsigned already, int trust, bool workspace, bool commandLine,
                  const std::vector<std::wstring>& connectorTitles) {
    const std::wstring r = Util::ToLowerW(request);
    unsigned p = kCore | (already & kAllPacks);
    if (AnyWord(r, { L"file", L"folder", L"download", L"document", L"desktop", L"picture", L"photo", L"video", L"image", L"screenshot",
                     L"sort", L"organi", L"move", L"rename", L"pdf", L"mp4", L"mp3", L"jpg", L"png", L"txt", L"csv", L"biggest", L"largest",
                     L"smallest", L"size", L"explorer", L"path", L"drive", L"backup", L"zip", L"duplicate", L"clean up", L"old ", L"this folder",
                     L"that folder", L"read the", L"open the", L"note", L"save", L"store it", L"keep it" })) p |= kFiles;
    if (AnyWord(r, { L"click", L"type ", L"typing", L"press", L"write in", L"send", L"message", L"whatsapp", L"telegram", L"discord", L"slack",
                     L"reply", L"email", L"mail", L"window", L"snap", L"maximi", L"minimi", L"close", L"tab", L"button", L"inside", L"fill",
                     L"notepad", L"word", L"excel", L"powerpoint", L"in the app", L"menu", L"dialog", L"scroll", L"drag", L"switch to",
                     L"go to", L"select", L"chat with", L"post", L"search in", L"youtube", L"chrome", L"browser", L"firefox",
                     L"text him", L"text her", L"tell him", L"tell her" })) p |= kApps;
    if ((p & kApps) && trust >= 2) p |= kMouse;
    if (AnyWord(r, { L"timer", L"remind", L"alarm", L"music", L"song", L"play", L"pause", L"resume", L"volume", L"mute", L"louder",
                     L"quieter", L"next track", L"skip", L"convert", L"currency", L"dollar", L"euro", L"rupee", L"pound", L"usd", L"eur",
                     L"inr", L"time in", L"what time", L"timezone", L"settings", L"bluetooth", L"wifi", L"wi-fi", L"display", L"brightness",
                     L"dark mode", L"light mode", L"night light", L"lock", L"clipboard", L"copy", L"paste", L"remember", L"forget",
                     L"skill", L"sound", L"spotify", L"youtube music" }) ||
        r.find_first_of(L"$€£₹¥") != std::wstring::npos) p |= kEveryday;
    if (AnyWord(r, { L"http", L"www.", L"link", L"web page", L"webpage", L"article", L"website", L"site", L"url", L"blog", L"wiki",
                     L"this page", L"that page", L"news" }) || r.find(L".com") != std::wstring::npos || r.find(L".org") != std::wstring::npos)
        p |= kWeb;
    if (commandLine && AnyWord(r, { L"ffmpeg", L"command", L"script", L"powershell", L"python", L"compress", L"crop", L"trim", L"gif",
                                    L"extract", L"resize", L"encode", L"convert the video", L"convert this video", L"audio from", L"9:16",
                                    L"16:9", L"batch", L"curl", L"terminal" }))
        p |= kCommand | kFiles;
    if (AnyWord(r, { L"controller", L"gamepad", L"joystick", L"xbox", L"paddle", L"evofox", L"button map", L"remap", L"shortcut", L"hotkey",
                     L"key combination", L"keybind" })) p |= kController;
    if (workspace && AnyWord(r, { L"project", L"code", L"build", L"bug", L"fix", L"test", L"repo", L"function", L"compile", L"commit",
                                  L"refactor", L"error", L"crash", L"feature", L"implement", L"class", L"todo", L"run it", L"app i'm" }))
        p |= kCode | kFiles;
    for (const auto& title : connectorTitles) {
        const std::wstring t = Util::ToLowerW(Util::TrimW(title));
        if (t.size() >= 3 && r.find(t) != std::wstring::npos) p |= kConnectors;
    }
    // Nothing specific: the everyday tools are cheap and cover most short requests
    if (p == kCore) p |= kEveryday;
    if (!commandLine) p &= ~kCommand;
    if (!workspace) p &= ~kCode;
    return p & AllowedPacks(trust);
}

std::string FilterDefinitions(const std::string& definitionsJson, unsigned packs) {
    if ((packs & kAllPacks) == kAllPacks) return definitionsJson;
    auto parsed = Json::parse(definitionsJson);
    if (!parsed || !parsed->is_array()) return definitionsJson;
    Json::ArrayType kept;
    for (size_t i = 0; i < parsed->size(); ++i) {
        const std::wstring name = Util::ToWide((*parsed)[i]["function"]["name"].as_string());
        if (PackOf(name) & packs) kept.push_back((*parsed)[i]);
    }
    return Json(std::move(kept)).serialize(false);
}

namespace {
// The packs a model can be told about by name (more_tools' groups), with the tools each holds
struct NamedPack { unsigned pack; const wchar_t* group; const wchar_t* label; const wchar_t* tools; };
const NamedPack kNamedPacks[] = {
    { kFiles, L"files", L"files", L"list_folder, find_files, read_file, sort_files, organize_files, move_items, rename_item, create_text_file" },
    { kApps, L"apps", L"inside apps", L"inspect_app, click_control, type_text, press_keys, window_control, look_at_screen" },
    { kMouse, L"mouse", L"mouse", L"click_at, click_text, scroll, drag" },
    { kEveryday, L"everyday", L"everyday", L"media_control, set_timer, set_reminder, convert_currency, world_time, open_settings, copy_to_clipboard, remember" },
    { kWeb, L"web", L"web", L"read_page" },
    { kController, L"controller", L"controller and keyboard shortcuts", L"controller_explain, controller_set_binding, hotkey_set_binding" },
    { kCommand, L"command", L"command line", L"run_command, save_work_files" },
    { kCode, L"project", L"project work", L"open_project, read, glob, grep, edit, multi_edit, write, run, run_output, todo" },
};
}

unsigned PackNamed(const std::wstring& group) {
    const std::wstring g = Util::ToLowerW(Util::TrimW(group));
    for (const auto& n : kNamedPacks)
        if (g == n.group) return n.pack;
    return 0;
}

std::wstring PackTools(unsigned pack) {
    for (const auto& n : kNamedPacks)
        if (n.pack == pack) return n.tools;
    return {};
}

std::wstring LeftOutLine(unsigned packs, unsigned allowed, bool listedOnly) {
    std::wstring list, groups;
    for (const auto& n : kNamedPacks) {
        if ((packs & n.pack) || !(allowed & n.pack)) continue;
        list += (list.empty() ? L"" : L"; ") + std::wstring(listedOnly ? n.group : n.label) + L" (" + n.tools + L")";
        groups += (groups.empty() ? L"" : L", ") + std::wstring(n.group);
    }
    if (list.empty()) return {};
    if (listedOnly)
        return L"\n- More tools exist but aren't listed, to keep requests small: " + list + L". If the task needs one, call more_tools "
               L"with its group (" + groups + L") and use them in your next answer.";
    return L"\n- More tools exist but aren't listed to save memory: " + list + L". If the task needs one, call it by that exact name "
           L"with the obvious arguments.";
}

// ---- Guard rails ---------------------------------------------------------------------------------------------------

namespace {
size_t EditDistance(const std::wstring& a, const std::wstring& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = std::min({ prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1) });
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

bool IsNumber(const std::wstring& v) {
    const std::wstring t = Util::TrimW(v);
    if (t.empty()) return false;
    wchar_t* end = nullptr;
    wcstod(t.c_str(), &end);
    return end && *end == 0;
}
} // namespace

std::wstring ValidateCall(const std::wstring& name, const std::map<std::wstring, std::wstring>& args, const std::string& definitionsJson,
                          const std::function<bool(const std::wstring&)>& exists) {
    auto parsed = Json::parse(definitionsJson);
    if (!parsed || !parsed->is_array()) return {};
    const Json* fn = nullptr;
    std::vector<std::wstring> names;
    for (size_t i = 0; i < parsed->size(); ++i) {
        const Json& f = (*parsed)[i]["function"];
        const std::wstring n = Util::ToWide(f["name"].as_string());
        names.push_back(n);
        if (n == name) fn = &f;
    }
    if (!fn) {
        if (exists && exists(name)) return {};   // a real tool that just isn't listed this time (another pack)
        std::vector<std::pair<size_t, std::wstring>> close;
        for (const auto& n : names) close.push_back({ EditDistance(Util::ToLowerW(name), n), n });
        std::sort(close.begin(), close.end());
        std::wstring hint;
        for (size_t i = 0; i < close.size() && i < 3; ++i) hint += (hint.empty() ? L"" : L", ") + close[i].second;
        return L"Error: there is no tool called \"" + name + L"\"." + (hint.empty() ? std::wstring() : L" Did you mean: " + hint + L"?");
    }
    const Json& params = (*fn)["parameters"];
    const Json& props = params["properties"];
    std::wstring problems;
    if (params["required"].is_array()) {
        for (size_t i = 0; i < params["required"].size(); ++i) {
            const std::wstring key = Util::ToWide(params["required"][i].as_string());
            auto it = args.find(key);
            if (it == args.end() || Util::TrimW(it->second).empty()) problems += L" Missing \"" + key + L"\".";
        }
    }
    if (props.is_object()) {
        for (const auto& [key, value] : args) {
            const std::string k = Util::ToUtf8(key);
            if (!props.contains(k) || Util::TrimW(value).empty()) continue;
            const Json& p = props[k];
            if (p["enum"].is_array()) {
                bool ok = false;
                std::wstring allowed;
                for (size_t i = 0; i < p["enum"].size(); ++i) {
                    const std::wstring e = Util::ToWide(p["enum"][i].as_string());
                    allowed += (allowed.empty() ? L"" : L", ") + e;
                    ok = ok || Util::ToLowerW(e) == Util::ToLowerW(Util::TrimW(value));
                }
                if (!ok) problems += L" \"" + key + L"\" must be one of: " + allowed + L".";
            } else if (p["type"].as_string() == "number" && !IsNumber(value)) {
                problems += L" \"" + key + L"\" must be a number.";
            }
        }
    }
    if (problems.empty()) return {};
    return L"Error: " + name + L" wasn't run." + problems + L" Call it again with the arguments fixed.";
}

namespace {
// {"name":..,"arguments":{..}} and its variants -> {"type":"function","function":{"name","arguments"}}; null if not a call
std::optional<Json> AsCall(const Json& v, const std::function<bool(const std::wstring&)>& known) {
    if (!v.is_object()) return std::nullopt;
    const Json* src = &v;
    if (v["function"].is_object()) src = &v["function"];
    std::string name = (*src)["name"].as_string();
    if (name.empty()) name = (*src)["tool"].as_string();
    if (name.empty()) name = (*src)["tool_name"].as_string();
    if (name.empty() || !known(Util::ToWide(name))) return std::nullopt;
    Json args(Json::ObjectType{});
    for (const char* key : { "arguments", "parameters", "args", "input" }) {
        const Json& a = (*src)[key];
        if (a.is_object()) { args = a; break; }
        if (a.is_string()) {
            if (auto inner = Json::parse(a.as_string()); inner && inner->is_object()) { args = *inner; break; }
        }
    }
    Json::ObjectType fn;
    fn["name"] = name;
    fn["arguments"] = args;
    Json::ObjectType call;
    call["type"] = "function";
    call["function"] = Json(std::move(fn));
    return Json(std::move(call));
}

bool CollectCalls(const std::string& text, const std::function<bool(const std::wstring&)>& known, Json::ArrayType& out) {
    auto parsed = Json::parse(text);
    if (!parsed) return false;
    if (parsed->is_array()) {
        if (parsed->size() == 0) return false;
        for (size_t i = 0; i < parsed->size(); ++i) {
            auto c = AsCall((*parsed)[i], known);
            if (!c) return false;
            out.push_back(*c);
        }
        return true;
    }
    auto c = AsCall(*parsed, known);
    if (!c) return false;
    out.push_back(*c);
    return true;
}
} // namespace

std::string ParseTextToolCalls(const std::wstring& reply, const std::function<bool(const std::wstring&)>& known) {
    std::wstring t = Util::TrimW(reply);
    if (t.empty() || !known) return {};
    Json::ArrayType calls;
    // <tool_call>{...}</tool_call> blocks (Qwen, Hermes style); prose around them is allowed
    if (t.find(L"<tool_call>") != std::wstring::npos) {
        size_t pos = 0;
        while ((pos = t.find(L"<tool_call>", pos)) != std::wstring::npos) {
            const size_t start = pos + 11;
            size_t end = t.find(L"</tool_call>", start);
            const std::wstring inner = Util::TrimW(t.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
            if (!CollectCalls(Util::ToUtf8(inner), known, calls)) return {};
            if (end == std::wstring::npos) break;
            pos = end + 12;
        }
        return calls.empty() ? std::string() : Json(std::move(calls)).serialize(false);
    }
    // A fenced block that is the whole reply: ```json / ```tool_code / ```
    if (StartsWith(t, L"```")) {
        const size_t nl = t.find(L'\n');
        const size_t close = t.rfind(L"```");
        if (nl == std::wstring::npos || close <= nl) return {};
        if (!Util::TrimW(t.substr(close + 3)).empty()) return {};
        t = Util::TrimW(t.substr(nl + 1, close - nl - 1));
    }
    if (t.empty() || (t[0] != L'{' && t[0] != L'[')) return {};
    if (!CollectCalls(Util::ToUtf8(t), known, calls)) return {};
    return Json(std::move(calls)).serialize(false);
}

std::wstring TaskGuard::BeforeRound(unsigned long long nowMs) {
    if (!startMs) startMs = nowMs;
    ++rounds;
    if (rounds > maxRounds) return L"Stopped after " + std::to_wstring(maxRounds) + L" rounds of steps - tell me how to continue";
    if (maxSeconds > 0 && nowMs - startMs > static_cast<unsigned long long>(maxSeconds) * 1000ull)
        return L"Stopped after " + std::to_wstring(maxSeconds / 60) + L" minutes of work - tell me how to continue";
    if (maxCloudRequests > 0 && cloudRequests > maxCloudRequests)
        return L"Stopped: this task used " + std::to_wstring(maxCloudRequests) + L" cloud requests, its share of today's free allowance - tell me how to continue";
    return {};
}

std::wstring TaskGuard::NoteCall(const std::wstring& name, const std::string& rawArgs) {
    const int n = ++repeats[Util::ToUtf8(name) + "|" + rawArgs];
    if (n >= 5) return L"Stopped: the same step (" + name + L") was asked for 5 times, so it isn't working - tell me how to continue";
    return {};
}

std::wstring TaskGuard::NoteMalformed(bool allMalformed) {
    malformedInARow = allMalformed ? malformedInARow + 1 : 0;
    if (malformedInARow >= 3) return L"Stopped: the model sent 3 replies in a row that weren't valid steps - try again, or another model";
    return {};
}

int CloudBudgetFor(const Profile& p) {
    if (p.limit != Limit::Requests || p.perDay <= 0) return 0;
    return std::clamp(p.perDay / 10, 8, 40);
}

// ---- Lanes ---------------------------------------------------------------------------------------------------------

namespace {
std::mutex g_laneMutex;
std::condition_variable g_laneCv;
std::deque<unsigned long long> g_laneQueue;
unsigned long long g_laneNext = 0;
bool g_laneBusy = false;

std::mutex g_cloudMutex;
std::map<std::wstring, std::vector<unsigned long long>> g_cloudStarts;
} // namespace

LocalTurn::~LocalTurn() {
    if (!held) return;
    {
        std::lock_guard lock(g_laneMutex);
        g_laneBusy = false;
    }
    g_laneCv.notify_all();
}

bool TakeLocalTurn(LocalTurn& turn, Util::CancelToken& token, const std::function<void()>& waiting) {
    std::unique_lock lock(g_laneMutex);
    const unsigned long long ticket = ++g_laneNext;
    g_laneQueue.push_back(ticket);
    bool told = false;
    while (g_laneBusy || g_laneQueue.front() != ticket) {
        if (token.IsCancelled()) {
            g_laneQueue.erase(std::find(g_laneQueue.begin(), g_laneQueue.end(), ticket));
            lock.unlock();
            g_laneCv.notify_all();
            return false;
        }
        if (!told && waiting) {
            told = true;
            lock.unlock();
            waiting();
            lock.lock();
            continue;
        }
        g_laneCv.wait_for(lock, std::chrono::milliseconds(100));
    }
    g_laneQueue.pop_front();
    g_laneBusy = true;
    turn.held = true;
    return true;
}

int LocalWaiting() {
    std::lock_guard lock(g_laneMutex);
    return static_cast<int>(g_laneQueue.size());
}

int CloudWaitMs(const std::vector<unsigned long long>& starts, int perMinute, unsigned long long nowMs) {
    if (perMinute <= 0) return 0;
    std::vector<unsigned long long> recent;
    for (auto s : starts) if (s + 60000 > nowMs) recent.push_back(s);
    if (static_cast<int>(recent.size()) < perMinute) return 0;
    std::sort(recent.begin(), recent.end());
    const unsigned long long freeAt = recent[recent.size() - static_cast<size_t>(perMinute)] + 60000 + 250;
    return freeAt > nowMs ? static_cast<int>(freeAt - nowMs) : 0;
}

bool WaitCloudSlot(const std::wstring& model, int perMinute, Util::CancelToken& token, const std::function<void(int)>& status) {
    int lastTold = -1;
    while (!token.IsCancelled()) {
        int wait;
        {
            std::lock_guard lock(g_cloudMutex);
            auto& starts = g_cloudStarts[model];
            const unsigned long long now = GetTickCount64();
            starts.erase(std::remove_if(starts.begin(), starts.end(), [&](unsigned long long s) { return s + 60000 <= now; }), starts.end());
            wait = CloudWaitMs(starts, perMinute, now);
            if (wait == 0) { starts.push_back(now); return true; }
        }
        const int secs = (wait + 999) / 1000;
        if (status && secs != lastTold && (lastTold < 0 || secs % 5 == 0)) { lastTold = secs; status(secs); }
        Sleep(static_cast<DWORD>(std::min(wait, 250)));
    }
    return false;
}

// ---- The input lock ------------------------------------------------------------------------------------------------

namespace { std::timed_mutex g_input; }

bool UsesInput(const std::wstring& tool) {
    static const std::set<std::wstring> s = {
        L"type_text", L"press_keys", L"click_control", L"click_at", L"click_text", L"scroll", L"drag", L"open_app", L"switch_to_window",
        L"window_control", L"copy_to_clipboard", L"get_clipboard", L"get_selected_text", L"read_screen_text", L"look_at_screen", L"inspect_app",
    };
    return s.count(tool) > 0;
}

InputLock::InputLock(int waitMs) { m_held = g_input.try_lock_for(std::chrono::milliseconds(waitMs)); }
InputLock::~InputLock() { if (m_held) g_input.unlock(); }

// ---- One approval at a time ------------------------------------------------------------------------------------------

void* TakeApprovalTurn(int waitMs) {
    HANDLE m = CreateMutexW(nullptr, FALSE, L"Local\\WincastApprovalTurn");
    if (!m) return nullptr;
    const DWORD r = WaitForSingleObject(m, waitMs < 0 ? INFINITE : static_cast<DWORD>(waitMs));
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) return m;   // abandoned: its holder ended without giving it back
    CloseHandle(m);
    return nullptr;
}

void GiveBackApprovalTurn(void* turn) {
    if (!turn) return;
    ReleaseMutex(static_cast<HANDLE>(turn));
    CloseHandle(static_cast<HANDLE>(turn));
}

std::wstring ApprovalText(const std::wstring& client, const std::wstring& step, const std::wstring& reason, bool waited) {
    const std::wstring who = client.empty() ? std::wstring(L"An AI app") : client;
    std::wstring text = L"Asked by: " + who + L" (through Wincast's tools, not the Wincast chat)\n\n" + who +
                        L" wants Wincast to:\n\n    " + step + L"\n\nWincast asks because " + reason + L".";
    if (waited) text += L"\n\n(This waited until you had answered another question first.)";
    return text + L"\n\nAllow this step?";
}

// ---- Tool lists ----

bool HasTool(const std::string& definitionsJson, const std::wstring& name) {
    auto parsed = Json::parse(definitionsJson);
    if (!parsed || !parsed->is_array() || name.empty()) return false;
    const std::string wanted = Util::ToUtf8(name);
    for (size_t i = 0; i < parsed->size(); ++i)
        if ((*parsed)[i]["function"]["name"].as_string() == wanted) return true;
    return false;
}

std::wstring ToolCatalog(const std::string& definitionsJson) {
    auto parsed = Json::parse(definitionsJson);
    if (!parsed || !parsed->is_array()) return {};
    std::wstring out;
    for (size_t i = 0; i < parsed->size(); ++i) {
        const Json& f = (*parsed)[i]["function"];
        const std::wstring n = Util::ToWide(f["name"].as_string());
        if (n.empty()) continue;
        std::wstring d = Util::ToWide(f["description"].as_string());
        if (size_t dot = d.find(L". "); dot != std::wstring::npos) d.resize(dot + 1);
        if (d.size() > 160) d = d.substr(0, 157) + L"...";
        out += L"\n- " + n + (d.empty() ? L"" : L": " + d);
    }
    return out;
}

} // namespace Wincast::Engine::Harness
