#include "engine/CloudAi.h"
#include "engine/Harness.h"
#include "engine/AiActions.h"
#include "engine/SecretStore.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include <fstream>
#include <windows.h>
#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <set>

namespace Wincast::Engine::CloudAi {

using Json = Util::JsonValue;

namespace {

std::mutex g_modelMutex;
std::map<std::wstring, std::wstring> g_pickedModel;   // provider id -> model picked from its list this session
std::vector<std::wstring> g_freeToolModels;           // OpenRouter's free models that take tools
ULONGLONG g_freeToolModelsAt = 0;                     // GetTickCount64() of that list; 0 = never fetched
std::map<std::wstring, std::pair<std::wstring, int>> g_dailyStandIn;   // Gemini: model -> {model used instead, Pacific day}
std::set<std::wstring> g_minimalRefused;              // Gemini models that answered thinkingLevel "minimal" with a 400
std::set<std::wstring> g_mediaRefused;                // ... and generationConfig.mediaResolution

// Google's daily quotas reset at midnight Pacific time: the day number they count in (UTC-8, close enough around DST)
int PacificDay() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t{ { ft.dwLowDateTime, ft.dwHighDateTime } };
    return static_cast<int>((t.QuadPart - 8ULL * 36000000000ULL) / 864000000000ULL);
}

std::string Utf8(const std::wstring& s) { return Util::ToUtf8(s); }

std::wstring MessageText(const ChatMessage& m) {
    if (!m.modelText.empty()) return m.modelText;
    if (m.context.empty()) return m.content;
    return m.content.empty() ? m.context : m.content + L"\n\n" + m.context;
}

const char* ImageMime(const std::string& b64) { return b64.rfind("iVBOR", 0) == 0 ? "image/png" : "image/jpeg"; }

// A tool call's arguments as an object, whether the model sent an object or a JSON string
Json ArgumentsObject(const Json& fn) {
    const Json& a = fn["arguments"];
    if (a.is_object()) return a;
    if (a.is_string()) {
        if (auto parsed = Json::parse(a.as_string()); parsed && parsed->is_object()) return *parsed;
    }
    return Json(Json::ObjectType{});
}

struct NormalCall {
    std::string id, name;
    Json args;
    Json raw;   // the call as stored (keeps provider extras such as Gemini's thought signature)
};

std::vector<NormalCall> CallsOf(const ChatMessage& m, size_t messageIndex) {
    std::vector<NormalCall> out;
    if (m.toolCallsJson.empty()) return out;
    auto parsed = Json::parse(m.toolCallsJson);
    if (!parsed || !parsed->is_array()) return out;
    for (size_t k = 0; k < parsed->size(); ++k) {
        const Json& c = (*parsed)[k];
        NormalCall n;
        n.raw = c;
        n.name = c["function"]["name"].as_string();
        if (n.name.empty()) continue;
        n.id = c["id"].as_string();
        if (n.id.empty()) n.id = "call_" + std::to_string(messageIndex) + "_" + std::to_string(k);
        n.args = ArgumentsObject(c["function"]);
        out.push_back(std::move(n));
    }
    return out;
}

Json ParseTools(const std::string& toolsJson) {
    if (toolsJson.empty()) return Json();
    auto t = Json::parse(toolsJson);
    return t && t->is_array() && t->size() > 0 ? *t : Json();
}

std::wstring Lower(const std::wstring& s) { return Util::ToLowerW(s); }

bool HasAny(const std::wstring& s, std::initializer_list<const wchar_t*> words) {
    for (const wchar_t* w : words) if (s.find(w) != std::wstring::npos) return true;
    return false;
}

} // namespace

// ---- Providers --------------------------------------------------------------------------------------------------------

const std::vector<Provider>& Providers() {
    static const std::vector<Provider> list = {
        { L"openai", L"OpenAI", L"https://api.openai.com/v1", Protocol::OpenAi, L"", true },
        { L"anthropic", L"Anthropic (Claude)", L"https://api.anthropic.com/v1", Protocol::Anthropic, L"claude-sonnet-5-5", true },
        { L"gemini", L"Google Gemini", L"https://generativelanguage.googleapis.com/v1beta/openai", Protocol::OpenAi, L"", true },
        { L"openrouter", L"OpenRouter", L"https://openrouter.ai/api/v1", Protocol::OpenAi, L"openrouter/free", true },
        { L"custom", L"Custom (OpenAI-compatible)", L"http://127.0.0.1:1234/v1", Protocol::OpenAi, L"", false },
    };
    return list;
}

const Provider* Find(const std::wstring& id) {
    for (const auto& p : Providers()) if (p.id == id) return &p;
    return nullptr;
}

std::wstring DisplayName(const std::wstring& id) {
    if (id == L"ollama" || id.empty()) return L"Ollama (on this PC)";
    if (id == L"claude_code") return L"Claude Code";
    const Provider* p = Find(id);
    return p ? p->name : id;
}

bool CurrentSettings(Settings& out) {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    const Provider* p = Find(cfg.aiProvider);
    if (!p) return false;
    out.provider = *p;
    out.apiKey = SecretStore::GetKey(p->id);
    out.model = Util::TrimW(cfg.cloudModel);
    out.baseUrl = p->id == L"custom" && !cfg.cloudBaseUrl.empty() ? cfg.cloudBaseUrl : p->baseUrl;
    return true;
}

bool SettingsFor(const std::wstring& providerId, Settings& out) {
    const Provider* p = Find(providerId);
    if (!p) return false;
    const auto& cfg = ConfigManager::Instance().GetConfig();
    out.provider = *p;
    out.apiKey = SecretStore::GetKey(p->id);
    out.model = cfg.aiProvider == p->id ? Util::TrimW(cfg.cloudModel) : std::wstring();
    out.baseUrl = p->id == L"custom" && !cfg.cloudBaseUrl.empty() ? cfg.cloudBaseUrl : p->baseUrl;
    return !p->needsKey || !out.apiKey.empty();
}

std::wstring GeminiNativeBase(const std::wstring& openAiBase) {
    std::wstring b = openAiBase;
    while (!b.empty() && b.back() == L'/') b.pop_back();
    if (b.size() > 7 && b.compare(b.size() - 7, 7, L"/openai") == 0) b.resize(b.size() - 7);
    return b;
}

std::wstring EffectiveModel(const Settings& s) {
    if (!s.model.empty()) {
        // OpenRouter's ":batch" variants only work through its batch API, never in a chat: use the model itself
        if (s.provider.id == L"openrouter" && s.model.size() > 6 && s.model.compare(s.model.size() - 6, 6, L":batch") == 0)
            return s.model.substr(0, s.model.size() - 6);
        return s.model;
    }
    if (!s.provider.defaultModel.empty()) return s.provider.defaultModel;
    std::lock_guard lock(g_modelMutex);
    auto it = g_pickedModel.find(s.provider.id + L"|" + s.baseUrl);
    return it == g_pickedModel.end() ? std::wstring() : it->second;
}

std::wstring PickDefaultModel(const std::wstring& providerId, const std::vector<std::wstring>& models) {
    if (models.empty()) return {};
    auto best = [&](auto&& accept) -> std::wstring {
        std::vector<std::wstring> hits;
        for (const auto& m : models) if (accept(Lower(m))) hits.push_back(m);
        if (hits.empty()) return {};
        std::sort(hits.begin(), hits.end(), std::greater<>());   // newer version numbers sort later in names: take the highest
        return hits.front();
    };
    static const std::initializer_list<const wchar_t*> notChat = { L"embed", L"audio", L"realtime", L"transcribe", L"tts", L"whisper", L"image",
                                                                  L"dall", L"moderation", L"search", L"instruct", L"codex", L"cyber", L"live", L"veo",
                                                                  L"imagen", L"aqa", L"learnlm" };
    std::wstring pick;
    if (providerId == L"openai") {
        pick = best([&](const std::wstring& m) { return m.rfind(L"gpt-", 0) == 0 && m.find(L"mini") != std::wstring::npos && !HasAny(m, notChat) && m.find(L"nano") == std::wstring::npos; });
        if (pick.empty()) pick = best([&](const std::wstring& m) { return m.rfind(L"gpt-", 0) == 0 && !HasAny(m, notChat); });
    } else if (providerId == L"gemini") {
        // Flash-Lite first: on Google's free tier it gets 500 requests a day and 15 a minute, the Flash models 20 and 5
        pick = best([&](const std::wstring& m) { return m.find(L"gemini") != std::wstring::npos && m.find(L"flash-lite") != std::wstring::npos && !HasAny(m, notChat) && m.find(L"preview") == std::wstring::npos && m.find(L"exp") == std::wstring::npos; });
        if (pick.empty()) pick = best([&](const std::wstring& m) { return m.find(L"gemini") != std::wstring::npos && m.find(L"flash") != std::wstring::npos && !HasAny(m, notChat) && m.find(L"lite") == std::wstring::npos && m.find(L"preview") == std::wstring::npos && m.find(L"exp") == std::wstring::npos; });
        if (pick.empty()) pick = best([&](const std::wstring& m) { return m.find(L"gemini") != std::wstring::npos && !HasAny(m, notChat); });
    } else if (providerId == L"anthropic") {
        pick = best([&](const std::wstring& m) { return m.find(L"sonnet") != std::wstring::npos; });
    }
    if (pick.empty()) {
        for (const auto& m : models) if (!HasAny(Lower(m), notChat)) { pick = m; break; }
    }
    if (pick.empty()) pick = models.front();
    if (pick.rfind(L"models/", 0) == 0) pick = pick.substr(7);
    return pick;
}

std::wstring Headers(const Settings& s) {
    std::wstring h;
    if (s.provider.protocol == Protocol::Anthropic) {
        h += L"x-api-key: " + s.apiKey + L"\r\n";
        h += L"anthropic-version: 2023-06-01\r\n";
    } else if (s.provider.protocol == Protocol::Gemini) {
        if (!s.apiKey.empty()) h += L"x-goog-api-key: " + s.apiKey + L"\r\n";
    } else if (!s.apiKey.empty()) {
        h += L"Authorization: Bearer " + s.apiKey + L"\r\n";
    }
    if (s.provider.id == L"openrouter") h += L"X-Title: Wincast\r\n";
    return h;
}

std::vector<std::wstring> ParseFreeToolModels(const std::string& modelsJson) {
    std::vector<std::wstring> out;
    auto parsed = Json::parse(modelsJson);
    if (!parsed) return out;
    const Json& data = (*parsed)["data"];
    for (size_t i = 0; data.is_array() && i < data.size(); ++i) {
        const std::string id = data[i]["id"].as_string();
        if (id.size() <= 5 || id.compare(id.size() - 5, 5, ":free") != 0) continue;
        const Json& params = data[i]["supported_parameters"];
        bool tools = false;
        for (size_t k = 0; params.is_array() && k < params.size(); ++k) tools = tools || params[k].as_string() == "tools";
        if (tools) out.push_back(Util::ToWide(id));
    }
    return out;
}

namespace {
// "nvidia/nemotron-3-nano-30b-a3b:free" -> 30; 0 when the name gives no size. Small models are poor at tool work.
double ParamsInBillions(const std::wstring& id) {
    double best = 0;
    for (size_t i = 0; i < id.size(); ++i) {
        if (!iswdigit(id[i]) || (i > 0 && (iswalnum(id[i - 1]) || id[i - 1] == L'.'))) continue;
        size_t j = i;
        while (j < id.size() && (iswdigit(id[j]) || id[j] == L'.')) ++j;
        if (j < id.size() && (id[j] == L'b' || id[j] == L'B') && (j + 1 == id.size() || !iswalpha(id[j + 1])))
            best = std::max(best, _wtof(id.substr(i, j - i).c_str()));
        i = j;
    }
    return best;
}
} // namespace

std::vector<std::wstring> FreeRoute(const std::wstring& model, const std::vector<std::wstring>& freeToolModels) {
    const bool router = model == L"openrouter/free";
    const bool free = model.size() > 5 && model.compare(model.size() - 5, 5, L":free") == 0;
    if (!router && !free) return {};
    // Strongest first: families known to handle Wincast's tools, then any free tool model that isn't tiny
    static const wchar_t* const preferred[] = { L"nemotron-3.5-super", L"nemotron-3-ultra", L"gemma-4-31b", L"gemma-4-26b", L"qwen3", L"deepseek",
                                                L"glm", L"kimi", L"llama-4", L"gpt-oss" };
    std::vector<std::wstring> ranked;
    for (const wchar_t* p : preferred)
        for (const auto& m : freeToolModels)
            if (Lower(m).find(p) != std::wstring::npos && std::find(ranked.begin(), ranked.end(), m) == ranked.end()) ranked.push_back(m);
    for (const auto& m : freeToolModels) {
        const double size = ParamsInBillions(m);
        if ((size == 0 || size >= 20) && std::find(ranked.begin(), ranked.end(), m) == ranked.end()) ranked.push_back(m);
    }
    std::vector<std::wstring> route;
    if (free) route.push_back(model);
    for (const auto& m : ranked) {
        if (route.size() >= 3) break;   // OpenRouter tries them in order
        if (std::find(route.begin(), route.end(), m) == route.end()) route.push_back(m);
    }
    if (route.size() < 3 && std::find(route.begin(), route.end(), L"openrouter/free") == route.end()) route.push_back(L"openrouter/free");
    return route;
}

std::wstring DailyStandIn(const std::wstring& current, const std::vector<std::wstring>& models) {
    std::vector<std::wstring> lite;
    for (std::wstring m : models) {
        if (m.rfind(L"models/", 0) == 0) m = m.substr(7);
        const std::wstring l = Lower(m);
        if (m == current || l.find(L"gemini") == std::wstring::npos || l.find(L"flash-lite") == std::wstring::npos) continue;
        if (HasAny(l, { L"preview", L"exp", L"tts", L"image", L"live", L"audio" })) continue;
        lite.push_back(m);
    }
    std::sort(lite.begin(), lite.end(), std::greater<>());   // the newest version first
    return lite.empty() ? std::wstring() : lite.front();
}

int RetryDelaySeconds(const std::string& body) {
    auto number = [&](size_t from) -> int {
        while (from < body.size() && (body[from] == ' ' || body[from] == '"' || body[from] == ':')) ++from;
        if (from >= body.size() || body[from] < '0' || body[from] > '9') return -1;
        double v = atof(body.c_str() + from);
        return static_cast<int>(v + 0.999);   // round up: retrying early only fails again
    };
    // Google: {"@type":"type.googleapis.com/google.rpc.RetryInfo","retryDelay":"33s"} and "Please retry in 33.6s."
    if (size_t at = body.find("\"retryDelay\""); at != std::string::npos) {
        if (int n = number(at + 12); n >= 0) return n;
    }
    for (const char* phrase : { "retry in ", "try again in " }) {
        std::string lower = body;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        if (size_t at = lower.find(phrase); at != std::string::npos) {
            if (int n = number(at + strlen(phrase)); n >= 0) return n;
        }
    }
    return -1;
}

bool TakesMinimalThinking(const std::wstring& model) {
    const std::wstring m = Util::ToLowerW(model);
    if (m.find(L"flash-lite") == std::wstring::npos) return false;
    std::lock_guard lock(g_modelMutex);
    return !g_minimalRefused.count(m);
}

bool IsToolRound(const std::vector<ChatMessage>& history) {
    return !history.empty() && (history.back().role == L"tool" || (history.back().role == L"user" && history.back().hidden));
}

bool IsDailyQuota(const std::string& body) {
    // OpenRouter "free-models-per-day"; Google's quotaId "GenerateRequestsPerDayPerProjectPerModel-FreeTier"
    return body.find("per-day") != std::string::npos || body.find("PerDay") != std::string::npos;
}

int AffordableTokens(const std::string& body) {
    const std::string marker = "can only afford ";
    const size_t at = body.find(marker);
    if (at == std::string::npos) return 0;
    long long n = 0;
    for (size_t i = at + marker.size(); i < body.size() && body[i] >= '0' && body[i] <= '9' && n < 10000000; ++i) n = n * 10 + (body[i] - '0');
    return static_cast<int>(n);
}

std::wstring ErrorMessage(const Settings& s, int status, const std::string& body) {
    std::wstring detail, limitSource, upstream;
    if (auto parsed = Json::parse(body)) {
        const Json* root = &*parsed;
        if (root->is_array() && root->size() > 0) root = &(*root)[0];
        const Json& err = (*root)["error"];
        if (err.is_object()) {
            detail = Util::ToWide(err["message"].as_string());
            limitSource = Util::ToWide(err["metadata"]["limit_source"].as_string());   // OpenRouter: which limit refused it
            upstream = Util::ToWide(err["metadata"]["raw"].as_string());              // OpenRouter: the provider's own words
        }
        else if (err.is_string()) detail = Util::ToWide(err.as_string());
        if (detail.empty()) detail = Util::ToWide((*root)["message"].as_string());
    } else if (!body.empty() && body.size() < 300) {
        detail = Util::TrimW(Util::ToWide(body));
    }
    if (detail.size() > 300) detail = detail.substr(0, 300) + L"…";
    const std::wstring name = s.provider.name;
    const std::wstring tail = detail.empty() ? std::wstring() : L" (" + detail + L")";
    const std::wstring lower = Util::ToLowerW(detail + L" " + upstream);
    const bool openRouter = s.provider.id == L"openrouter";
    const std::wstring freeHint = openRouter ? L", or pick a free model (one ending in :free, or openrouter/free)" : L"";

    // OpenRouter's free models: 20 requests a minute, and 50 a day until $10 of credit was ever bought
    if (openRouter && status == 429 && lower.find(L"per-day") != std::wstring::npos) {
        SYSTEMTIME utc{};
        GetSystemTime(&utc);
        FILETIME ft{};
        SystemTimeToFileTime(&utc, &ft);
        ULARGE_INTEGER t{ { ft.dwLowDateTime, ft.dwHighDateTime } };
        const ULONGLONG day = 864000000000ULL;   // 100 ns ticks in a day
        t.QuadPart = (t.QuadPart / day + 1) * day;   // the next midnight UTC
        ft = { t.LowPart, t.HighPart };
        SYSTEMTIME reset{}, local{};
        FileTimeToSystemTime(&ft, &reset);
        SystemTimeToTzSpecificLocalTime(nullptr, &reset, &local);
        wchar_t at[16];
        swprintf_s(at, L"%02u:%02u", local.wHour, local.wMinute);
        return L"You've used today's free OpenRouter requests. They come back at " + std::wstring(at) +
               L" (midnight UTC). Buying $10 of credit once raises the daily limit from 50 to 1000.";
    }
    if (s.provider.id == L"gemini" && status == 429) {
        if (IsDailyQuota(body))
            return L"You've used today's free Gemini requests for " + EffectiveModel(s) + L". They come back at midnight Pacific time; "
                   L"until then pick another Gemini model in Settings › AI (each has its own daily allowance).";
        if (body.find("PerMinute") != std::string::npos)
            return L"Gemini's free tier takes only a few requests a minute for " + EffectiveModel(s) + L". Wait a minute and try again.";
        // Another limit (Google Search grounding, a model with no free allowance): name it, Google's message says too little
        if (const size_t q = body.find("\"quotaId\""); q != std::string::npos) {
            const size_t open = body.find('"', body.find(':', q) + 1);
            const size_t close = open == std::string::npos ? open : body.find('"', open + 1);
            if (close != std::string::npos)
                return L"Gemini refused " + EffectiveModel(s) + L": the free-tier limit “" + Util::ToWide(body.substr(open + 1, close - open - 1)) +
                       L"” was reached (or is 0 for this model). Pick another Gemini model in Settings › AI.";
        }
    }
    if (openRouter && status == 429 && lower.find(L"per-min") != std::wstring::npos)
        return L"Free OpenRouter models take 20 requests a minute. Wait a minute and try again.";
    if (openRouter && status == 429 && (lower.find(L"upstream") != std::wstring::npos || lower.find(L"provider returned error") != std::wstring::npos))
        return L"This model is busy at its provider right now" + tail + L". Try again shortly, or pick another model in Settings › AI.";
    if (limitSource == L"openrouter_in_flight_budget")
        return L"OpenRouter is still settling your last requests against your balance. Try again in a few seconds.";
    // A key that works but may not spend (OpenRouter answers 403 "Key limit exceeded") is not a wrong key
    if (limitSource == L"openrouter_key_limit" || (lower.find(L"limit exceeded") != std::wstring::npos && lower.find(L"key") != std::wstring::npos))
        return L"Your " + name + L" key reached its spending limit" + tail + L". Raise the key's limit on " + name + L"'s website" + freeHint + L".";
    if (status == 402 || lower.find(L"insufficient credits") != std::wstring::npos || lower.find(L"insufficient_quota") != std::wstring::npos)
        return L"Your " + name + L" balance can't pay for this request" + tail + L". Add credits on " + name + L"'s website" + freeHint + L".";
    if (status == 401 || status == 403) return name + L" refused the API key" + tail + L". Check it in Settings › AI.";
    if (status == 404) return name + L" doesn't know the model “" + EffectiveModel(s) + L"”" + tail + L". Pick another in Settings › AI.";
    if (status == 429) return name + L" says a rate or spending limit was reached" + tail + L".";
    if (status == 400 || status == 422) return name + L" rejected the request" + tail + L".";
    if (status >= 500) return name + L" had a server problem (HTTP " + std::to_wstring(status) + L")" + tail + L". Try again in a moment.";
    return name + L" returned HTTP " + std::to_wstring(status) + tail + L".";
}

// ---- Request bodies -------------------------------------------------------------------------------------------------------

Json BuildOpenAiBody(const std::wstring& model, const std::wstring& systemPrompt, const std::vector<ChatMessage>& history,
                     const std::string& toolsJson, double temperature, int maxTokens) {
    Json::ArrayType msgs;
    {
        Json::ObjectType sys;
        sys["role"] = "system";
        sys["content"] = Utf8(systemPrompt);
        msgs.push_back(Json(sys));
    }
    std::deque<std::string> pending;   // ids of tool calls that still need a result
    auto closePending = [&]() {
        while (!pending.empty()) {
            Json::ObjectType t;
            t["role"] = "tool";
            t["tool_call_id"] = pending.front();
            t["content"] = "(not run)";
            msgs.push_back(Json(t));
            pending.pop_front();
        }
    };
    for (size_t i = 0; i < history.size(); ++i) {
        const ChatMessage& m = history[i];
        if (m.role == L"system") continue;
        const std::string text = Utf8(MessageText(m));
        if (m.role == L"tool") {
            Json::ObjectType t;
            if (pending.empty()) {   // a result without its call (trimmed history): keep it as plain text
                t["role"] = "user";
                t["content"] = "[Result of " + Utf8(m.toolName) + "]\n" + text;
            } else {
                t["role"] = "tool";
                t["tool_call_id"] = pending.front();
                t["content"] = text.empty() ? std::string("(empty)") : text;
                pending.pop_front();
            }
            msgs.push_back(Json(t));
            continue;
        }
        closePending();
        if (m.role == L"assistant") {
            auto calls = CallsOf(m, i);
            if (calls.empty() && text.empty()) continue;
            Json::ObjectType a;
            a["role"] = "assistant";
            a["content"] = text.empty() ? Json() : Json(text);
            if (!calls.empty()) {
                Json::ArrayType tc;
                for (const auto& c : calls) {
                    Json call = c.raw.is_object() ? c.raw : Json(Json::ObjectType{});
                    call["id"] = c.id;
                    call["type"] = "function";
                    Json::ObjectType fn;
                    fn["name"] = c.name;
                    fn["arguments"] = c.args.serialize(false);   // OpenAI wants the arguments as a JSON string
                    call["function"] = Json(fn);
                    tc.push_back(call);
                    pending.push_back(c.id);
                }
                a["tool_calls"] = Json(tc);
            }
            msgs.push_back(Json(a));
            continue;
        }
        // user
        Json::ObjectType u;
        u["role"] = "user";
        if (m.images.empty()) {
            u["content"] = text;
        } else {
            Json::ArrayType parts;
            if (!text.empty()) {
                Json::ObjectType p;
                p["type"] = "text";
                p["text"] = text;
                parts.push_back(Json(p));
            }
            for (const auto& img : m.images) {
                Json::ObjectType url;
                url["url"] = std::string("data:") + ImageMime(img) + ";base64," + img;
                Json::ObjectType p;
                p["type"] = "image_url";
                p["image_url"] = Json(url);
                parts.push_back(Json(p));
            }
            u["content"] = Json(parts);
        }
        msgs.push_back(Json(u));
    }
    closePending();

    Json body(Json::ObjectType{});
    body["model"] = Utf8(model);
    body["stream"] = true;
    Json::ObjectType so;
    so["include_usage"] = true;
    body["stream_options"] = Json(so);
    body["messages"] = Json(msgs);
    if (Json tools = ParseTools(toolsJson); tools.is_array()) body["tools"] = tools;
    if (temperature >= 0) body["temperature"] = temperature;
    if (maxTokens > 0) body["max_tokens"] = maxTokens;
    return body;
}

Json BuildAnthropicBody(const std::wstring& model, const std::wstring& systemPrompt, const std::vector<ChatMessage>& history,
                        const std::string& toolsJson, double temperature, int maxTokens) {
    Json::ArrayType msgs;
    auto append = [&](const char* role, Json block) {
        if (!msgs.empty() && msgs.back()["role"].as_string() == role) msgs.back()["content"].as_array().push_back(std::move(block));
        else {
            Json::ObjectType m;
            m["role"] = role;
            Json::ArrayType content;
            content.push_back(std::move(block));
            m["content"] = Json(content);
            msgs.push_back(Json(m));
        }
    };
    auto textBlock = [](const std::string& t) { Json::ObjectType b; b["type"] = "text"; b["text"] = t; return Json(b); };
    auto resultBlock = [](const std::string& id, const std::string& t) {
        Json::ObjectType b;
        b["type"] = "tool_result";
        b["tool_use_id"] = id;
        b["content"] = t.empty() ? std::string("(empty)") : t;
        return Json(b);
    };
    std::deque<std::string> pending;
    auto closePending = [&]() {
        while (!pending.empty()) { append("user", resultBlock(pending.front(), "(not run)")); pending.pop_front(); }
    };
    for (size_t i = 0; i < history.size(); ++i) {
        const ChatMessage& m = history[i];
        if (m.role == L"system") continue;
        const std::string text = Utf8(MessageText(m));
        if (m.role == L"tool") {
            if (pending.empty()) append("user", textBlock("[Result of " + Utf8(m.toolName) + "]\n" + (text.empty() ? std::string("(empty)") : text)));
            else { append("user", resultBlock(pending.front(), text)); pending.pop_front(); }
            continue;
        }
        closePending();
        if (m.role == L"assistant") {
            auto calls = CallsOf(m, i);
            if (!text.empty()) append("assistant", textBlock(text));
            for (const auto& c : calls) {
                Json::ObjectType b;
                b["type"] = "tool_use";
                b["id"] = c.id;
                b["name"] = c.name;
                b["input"] = c.args;
                append("assistant", Json(b));
                pending.push_back(c.id);
            }
            continue;
        }
        for (const auto& img : m.images) {   // pictures first, then the words about them
            Json::ObjectType src;
            src["type"] = "base64";
            src["media_type"] = ImageMime(img);
            src["data"] = img;
            Json::ObjectType b;
            b["type"] = "image";
            b["source"] = Json(src);
            append("user", Json(b));
        }
        if (!text.empty()) append("user", textBlock(text));
        else if (m.images.empty()) append("user", textBlock("(empty)"));
    }
    closePending();
    if (!msgs.empty() && msgs.front()["role"].as_string() != "user") {
        Json::ObjectType first;
        first["role"] = "user";
        Json::ArrayType c;
        c.push_back(textBlock("(earlier messages were left out)"));
        first["content"] = Json(c);
        msgs.insert(msgs.begin(), Json(first));
    }

    Json body(Json::ObjectType{});
    body["model"] = Utf8(model);
    body["stream"] = true;
    body["max_tokens"] = maxTokens > 0 ? maxTokens : 4096;
    body["system"] = Utf8(systemPrompt);
    body["messages"] = Json(msgs);
    if (Json tools = ParseTools(toolsJson); tools.is_array()) {
        Json::ArrayType out;
        for (size_t i = 0; i < tools.size(); ++i) {
            const Json& fn = tools[i]["function"];
            Json::ObjectType t;
            t["name"] = fn["name"];
            t["description"] = fn["description"];
            t["input_schema"] = fn["parameters"];
            out.push_back(Json(t));
        }
        body["tools"] = Json(out);
    }
    if (temperature >= 0) body["temperature"] = std::min(temperature, 1.0);
    return body;
}

namespace {
// Gemini 3 wants each function call's thought signature back with it; it is kept with the call in either shape
std::string ThoughtSignature(const Json& raw) {
    if (raw["extra_content"]["google"]["thought_signature"].is_string()) return raw["extra_content"]["google"]["thought_signature"].as_string();
    if (raw["thought_signature"].is_string()) return raw["thought_signature"].as_string();
    return {};
}

// Gemini's schema dialect: the JSON schema subset of OpenAPI, and no empty "properties" object
Json GeminiParameters(const Json& p) {
    if (!p.is_object() || !p["properties"].is_object() || p["properties"].as_object().empty()) return Json();
    Json out(Json::ObjectType{});
    out["type"] = "object";
    out["properties"] = p["properties"];
    if (p["required"].is_array() && p["required"].size() > 0) out["required"] = p["required"];
    return out;
}
} // namespace

Json BuildGeminiBody(const std::wstring& systemPrompt, const std::vector<ChatMessage>& history, const std::string& toolsJson,
                     double temperature, int maxTokens, bool grounding) {
    Json::ArrayType contents;
    auto append = [&](const char* role, Json part) {
        if (!contents.empty() && contents.back()["role"].as_string() == role) contents.back()["parts"].as_array().push_back(std::move(part));
        else {
            Json::ObjectType c;
            c["role"] = role;
            Json::ArrayType parts;
            parts.push_back(std::move(part));
            c["parts"] = Json(parts);
            contents.push_back(Json(c));
        }
    };
    auto textPart = [](const std::string& t) { Json::ObjectType p; p["text"] = t; return Json(p); };
    auto responsePart = [](const std::string& name, const std::string& text) {
        Json::ObjectType resp;
        resp["result"] = text.empty() ? std::string("(empty)") : text;
        Json::ObjectType fr;
        fr["name"] = name;
        fr["response"] = Json(resp);
        Json::ObjectType p;
        p["functionResponse"] = Json(fr);
        return Json(p);
    };
    std::deque<std::string> pending;   // names of calls that still need a result
    auto closePending = [&]() {
        while (!pending.empty()) { append("user", responsePart(pending.front(), "(not run)")); pending.pop_front(); }
    };
    for (size_t i = 0; i < history.size(); ++i) {
        const ChatMessage& m = history[i];
        if (m.role == L"system") continue;
        const std::string text = Utf8(MessageText(m));
        if (m.role == L"tool") {
            if (pending.empty()) append("user", textPart("[Result of " + Utf8(m.toolName) + "]\n" + (text.empty() ? std::string("(empty)") : text)));
            else { append("user", responsePart(pending.front(), text)); pending.pop_front(); }
            continue;
        }
        closePending();
        if (m.role == L"assistant") {
            auto calls = CallsOf(m, i);
            if (!text.empty()) append("model", textPart(text));
            for (const auto& c : calls) {
                Json::ObjectType fc;
                fc["name"] = c.name;
                fc["args"] = c.args;
                Json::ObjectType p;
                p["functionCall"] = Json(fc);
                if (const std::string sig = ThoughtSignature(c.raw); !sig.empty()) p["thoughtSignature"] = sig;
                append("model", Json(p));
                pending.push_back(c.name);
            }
            continue;
        }
        for (const auto& img : m.images) {
            Json::ObjectType data;
            data["mime_type"] = ImageMime(img);
            data["data"] = img;
            Json::ObjectType p;
            p["inline_data"] = Json(data);
            append("user", Json(p));
        }
        if (!text.empty()) append("user", textPart(text));
        else if (m.images.empty()) append("user", textPart("(empty)"));
    }
    closePending();
    if (!contents.empty() && contents.front()["role"].as_string() != "user") {
        Json::ObjectType first;
        first["role"] = "user";
        Json::ArrayType parts;
        parts.push_back(textPart("(earlier messages were left out)"));
        first["parts"] = Json(parts);
        contents.insert(contents.begin(), Json(first));
    }

    Json body(Json::ObjectType{});
    body["contents"] = Json(contents);
    if (!systemPrompt.empty()) {
        Json::ArrayType parts;
        parts.push_back(textPart(Utf8(systemPrompt)));
        Json::ObjectType sys;
        sys["parts"] = Json(parts);
        body["systemInstruction"] = Json(sys);
    }
    Json::ArrayType tools;
    if (Json defs = ParseTools(toolsJson); defs.is_array()) {
        Json::ArrayType decls;
        for (size_t i = 0; i < defs.size(); ++i) {
            const Json& fn = defs[i]["function"];
            Json::ObjectType d;
            d["name"] = fn["name"];
            d["description"] = fn["description"];
            if (Json params = GeminiParameters(fn["parameters"]); params.is_object()) d["parameters"] = params;
            decls.push_back(Json(d));
        }
        Json::ObjectType t;
        t["functionDeclarations"] = Json(decls);
        tools.push_back(Json(t));
    } else if (grounding) {
        Json::ObjectType search;
        search["google_search"] = Json(Json::ObjectType{});
        tools.push_back(Json(search));
        Json::ObjectType urls;
        urls["url_context"] = Json(Json::ObjectType{});
        tools.push_back(Json(urls));
    }
    if (!tools.empty()) body["tools"] = Json(tools);
    Json::ObjectType gen;
    if (temperature >= 0) gen["temperature"] = temperature;
    if (maxTokens > 0) gen["maxOutputTokens"] = maxTokens;
    if (!gen.empty()) body["generationConfig"] = Json(gen);
    return body;
}

Grounded ParseGrounded(const std::string& responseJson) {
    Grounded g;
    auto parsed = Json::parse(responseJson);
    if (!parsed || !(*parsed)["candidates"].is_array() || (*parsed)["candidates"].size() == 0) return g;
    const Json& cand = (*parsed)["candidates"][0];
    const Json& parts = cand["content"]["parts"];
    for (size_t i = 0; parts.is_array() && i < parts.size(); ++i) {
        if (parts[i]["thought"].as_bool(false)) continue;
        if (parts[i]["text"].is_string()) g.answer += Util::ToWide(parts[i]["text"].as_string());
    }
    const Json& chunks = cand["groundingMetadata"]["groundingChunks"];
    for (size_t i = 0; chunks.is_array() && i < chunks.size(); ++i) {
        const Json& web = chunks[i]["web"];
        if (!web["uri"].is_string()) continue;
        g.sources.push_back({ Util::ToWide(web["title"].as_string()), Util::ToWide(web["uri"].as_string()) });
    }
    g.answer = Util::TrimW(g.answer);
    return g;
}

// ---- Streaming -----------------------------------------------------------------------------------------------------------

bool StreamParser::FeedLine(const std::string& rawLine) {
    std::string line = rawLine;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty() || line[0] == ':') return true;            // keep-alive comments (OpenRouter)
    if (line.rfind("event:", 0) == 0 || line.rfind("id:", 0) == 0 || line.rfind("retry:", 0) == 0) return true;
    std::string payload;
    if (line.rfind("data:", 0) == 0) payload = Util::Trim(line.substr(5));
    else if (line[0] == '{') payload = line;                   // some servers skip the "data:" prefix
    else return true;
    if (payload == "[DONE]") { m_done = true; return true; }
    auto parsed = Json::parse(payload);
    if (!parsed || !parsed->is_object()) return true;
    Handle(*parsed);
    return m_error.empty();
}

void StreamParser::Handle(const Json& d) {
    if (d["error"].is_object() || d["error"].is_string()) {
        m_error = Util::ToWide(d["error"].is_object() ? d["error"]["message"].as_string() : d["error"].as_string());
        if (m_error.empty()) m_error = L"The provider reported an error.";
        return;
    }
    if (m_protocol == Protocol::OpenAi) {
        if (const Json& u = d["usage"]; u.is_object()) {
            if (u["completion_tokens"].is_number()) m_outputTokens = u["completion_tokens"].as_int64();
            if (u["prompt_tokens"].is_number()) m_promptTokens = u["prompt_tokens"].as_int64();
            if (u["prompt_tokens_details"]["cached_tokens"].is_number()) m_cachedTokens = u["prompt_tokens_details"]["cached_tokens"].as_int64();
            if (u["completion_tokens_details"]["reasoning_tokens"].is_number()) m_thinkingTokens = u["completion_tokens_details"]["reasoning_tokens"].as_int64();
        }
        if (!d["choices"].is_array() || d["choices"].size() == 0) return;
        const Json& choice = d["choices"][0];
        const Json& delta = choice["delta"].is_object() ? choice["delta"] : choice["message"];
        if (delta["content"].is_string()) m_text += delta["content"].as_string();
        for (const char* key : { "reasoning_content", "reasoning" }) {
            if (delta[key].is_string() && !delta[key].as_string().empty()) {
                m_thinking = true;
                m_thinkText += delta[key].as_string();
                break;
            }
        }
        if (delta["tool_calls"].is_array()) {
            for (size_t k = 0; k < delta["tool_calls"].size(); ++k) {
                const Json& tc = delta["tool_calls"][k];
                int index = tc["index"].is_number() ? tc["index"].as_int() : -1;
                if (index < 0) {   // no index (some servers): match by id, else a new call
                    const std::string id = tc["id"].as_string();
                    for (size_t c = 0; c < m_calls.size() && index < 0; ++c) if (!id.empty() && m_calls[c].id == id) index = static_cast<int>(c);
                    if (index < 0) index = id.empty() && !m_calls.empty() ? static_cast<int>(m_calls.size()) - 1 : static_cast<int>(m_calls.size());
                }
                if (index > 64) continue;
                if (static_cast<size_t>(index) >= m_calls.size()) m_calls.resize(static_cast<size_t>(index) + 1);
                Pending& p = m_calls[static_cast<size_t>(index)];
                if (tc["id"].is_string() && !tc["id"].as_string().empty()) p.id = tc["id"].as_string();
                if (tc["function"]["name"].is_string() && !tc["function"]["name"].as_string().empty()) p.name = tc["function"]["name"].as_string();
                const Json& args = tc["function"]["arguments"];
                if (args.is_string()) p.args += args.as_string();
                else if (args.is_object()) p.args = args.serialize(false);
                for (const auto& [key, value] : tc.as_object()) {   // provider extras (Gemini's thought signature) go back as they came
                    if (key == "index" || key == "id" || key == "type" || key == "function") continue;
                    if (!p.extra.is_object()) p.extra = Json(Json::ObjectType{});
                    p.extra[key] = value;
                }
            }
        }
        if (choice["finish_reason"].is_string()) m_stopReason = choice["finish_reason"].as_string();
        return;
    }
    if (m_protocol == Protocol::Gemini) {
        if (d["promptFeedback"]["blockReason"].is_string()) {
            m_error = L"Gemini refused the request (" + Util::ToWide(d["promptFeedback"]["blockReason"].as_string()) + L").";
            return;
        }
        if (const Json& u = d["usageMetadata"]; u.is_object()) {
            if (u["candidatesTokenCount"].is_number()) m_outputTokens = u["candidatesTokenCount"].as_int64();
            if (u["promptTokenCount"].is_number()) m_promptTokens = u["promptTokenCount"].as_int64();
            if (u["cachedContentTokenCount"].is_number()) m_cachedTokens = u["cachedContentTokenCount"].as_int64();
            if (u["thoughtsTokenCount"].is_number()) m_thinkingTokens = u["thoughtsTokenCount"].as_int64();
        }
        if (!d["candidates"].is_array() || d["candidates"].size() == 0) return;
        const Json& cand = d["candidates"][0];
        const Json& parts = cand["content"]["parts"];
        for (size_t i = 0; parts.is_array() && i < parts.size(); ++i) {
            const Json& part = parts[i];
            if (part["functionCall"].is_object()) {   // a call arrives whole, in one chunk
                Pending p;
                p.name = part["functionCall"]["name"].as_string();
                p.id = part["functionCall"]["id"].as_string();
                p.args = part["functionCall"]["args"].is_object() ? part["functionCall"]["args"].serialize(false) : std::string("{}");
                if (part["thoughtSignature"].is_string()) {
                    Json::ObjectType google;
                    google["thought_signature"] = part["thoughtSignature"];
                    Json::ObjectType extra;
                    extra["google"] = Json(google);
                    p.extra = Json(Json::ObjectType{});
                    p.extra["extra_content"] = Json(extra);
                }
                m_calls.push_back(std::move(p));
            } else if (part["text"].is_string()) {
                if (part["thought"].as_bool(false)) { m_thinking = true; m_thinkText += part["text"].as_string(); }
                else m_text += part["text"].as_string();
            }
        }
        if (cand["finishReason"].is_string()) {
            std::string reason = cand["finishReason"].as_string();
            for (auto& c : reason) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            m_stopReason = reason == "max_tokens" ? "length" : reason;
            m_done = true;
        }
        return;
    }
    // Anthropic
    const std::string type = d["type"].as_string();
    if (type == "content_block_start") {
        const int index = d["index"].as_int();
        const Json& block = d["content_block"];
        if (index < 0 || index > 256) return;
        if (static_cast<size_t>(index) >= m_blockToCall.size()) m_blockToCall.resize(static_cast<size_t>(index) + 1, -1);
        if (block["type"].as_string() == "tool_use") {
            Pending p;
            p.id = block["id"].as_string();
            p.name = block["name"].as_string();
            m_calls.push_back(std::move(p));
            m_blockToCall[static_cast<size_t>(index)] = static_cast<int>(m_calls.size()) - 1;
        } else if (block["type"].as_string() == "text" && block["text"].is_string()) {
            m_text += block["text"].as_string();
        } else if (block["type"].as_string().find("thinking") != std::string::npos) {
            m_thinking = true;
        }
    } else if (type == "content_block_delta") {
        const Json& delta = d["delta"];
        const std::string dt = delta["type"].as_string();
        if (dt == "text_delta") m_text += delta["text"].as_string();
        else if (dt == "thinking_delta" || dt == "signature_delta") {
            m_thinking = true;
            if (dt == "thinking_delta" && delta["thinking"].is_string()) m_thinkText += delta["thinking"].as_string();
        }
        else if (dt == "input_json_delta") {
            const int index = d["index"].as_int();
            if (index >= 0 && static_cast<size_t>(index) < m_blockToCall.size() && m_blockToCall[static_cast<size_t>(index)] >= 0)
                m_calls[static_cast<size_t>(m_blockToCall[static_cast<size_t>(index)])].args += delta["partial_json"].as_string();
        }
    } else if (type == "message_delta") {
        if (d["delta"]["stop_reason"].is_string()) m_stopReason = d["delta"]["stop_reason"].as_string();
        if (d["usage"]["output_tokens"].is_number()) m_outputTokens = d["usage"]["output_tokens"].as_int64();
    } else if (type == "message_start") {
        const Json& u = d["message"]["usage"];
        if (u["output_tokens"].is_number()) m_outputTokens = u["output_tokens"].as_int64();
        if (u["input_tokens"].is_number())   // Anthropic counts cached tokens apart from input_tokens
            m_promptTokens = u["input_tokens"].as_int64() + (u["cache_read_input_tokens"].is_number() ? u["cache_read_input_tokens"].as_int64() : 0) +
                             (u["cache_creation_input_tokens"].is_number() ? u["cache_creation_input_tokens"].as_int64() : 0);
        if (u["cache_read_input_tokens"].is_number()) m_cachedTokens = u["cache_read_input_tokens"].as_int64();
    } else if (type == "message_stop") {
        m_done = true;
    }
}

std::string StreamParser::ToolCallsJson() const {
    Json::ArrayType out;
    for (size_t i = 0; i < m_calls.size(); ++i) {
        const Pending& p = m_calls[i];
        if (p.name.empty()) continue;
        Json call = p.extra.is_object() ? p.extra : Json(Json::ObjectType{});
        call["id"] = p.id.empty() ? "call_" + std::to_string(i) : p.id;
        call["type"] = "function";
        Json::ObjectType fn;
        fn["name"] = p.name;
        auto args = Json::parse(p.args.empty() ? std::string("{}") : p.args);
        fn["arguments"] = args && args->is_object() ? *args : Json(Json::ObjectType{});
        call["function"] = Json(fn);
        out.push_back(call);
    }
    return out.empty() ? std::string() : Json(out).serialize(false);
}

// ---- Running -------------------------------------------------------------------------------------------------------------

bool IsGeminiChatModel(const std::string& idIn) {
    std::string id = idIn;
    for (auto& c : id) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    for (const char* w : { "tts", "image", "embedding", "imagen", "veo", "aqa", "native-audio", "live", "lyria", "robotics", "computer-use",
                           "audio", "learnlm" })
        if (id.find(w) != std::string::npos) return false;
    return id.rfind("gemini", 0) == 0 || id.rfind("gemma", 0) == 0;
}

std::vector<std::wstring> ListModels(const Settings& s, std::wstring& error, Util::CancelToken* token) {
    std::vector<std::wstring> out;
    if (s.provider.needsKey && s.apiKey.empty()) { error = L"Add your " + s.provider.name + L" API key first."; return out; }
    const std::wstring url = s.baseUrl + (s.provider.protocol == Protocol::Anthropic ? L"/models?limit=1000" : L"/models");
    auto r = Util::HttpGetWithHeaders(url, Headers(s), 15000, token);
    if (!r) { error = L"Couldn't reach " + s.provider.name + L"."; return out; }
    if (r->statusCode != 200) { error = ErrorMessage(s, r->statusCode, r->body); return out; }
    auto parsed = Json::parse(r->body);
    const Json* data = parsed ? &(*parsed)["data"] : nullptr;
    if (parsed && parsed->is_object() && (*parsed)["models"].is_array()) data = &(*parsed)["models"];   // Ollama-style servers
    if (!data || !data->is_array()) { error = L"Unexpected answer from " + s.provider.name + L"."; return out; }
    for (size_t i = 0; i < data->size(); ++i) {
        std::string id = (*data)[i]["id"].as_string();
        if (id.empty()) id = (*data)[i]["name"].as_string();
        if (id.rfind("models/", 0) == 0) id = id.substr(7);
        if (s.provider.id == L"openrouter" && id.size() > 6 && id.compare(id.size() - 6, 6, ":batch") == 0) continue;   // batch API only, can't chat
        if (s.provider.id == L"gemini" && !IsGeminiChatModel(id)) continue;   // speech, pictures, video, embeddings: can't hold a chat
        if (!id.empty()) out.push_back(Util::ToWide(id));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (out.empty()) error = s.provider.name + L" listed no models.";
    return out;
}

void RunChat(const Settings& sIn, const std::vector<ChatMessage>& historyIn, const ChatOptions& opts,
             Util::CancelToken& token, const Emit& emit, RoundLog::Round* round) {
    Settings s = sIn;
    if (s.provider.needsKey && s.apiKey.empty()) {
        const wchar_t* env = SecretStore::EnvironmentVariable(s.provider.id);
        emit(AiEvent::Kind::Error, L"Add your " + s.provider.name + L" API key in Settings › AI" +
                                   (env ? std::wstring(L" (or set ") + env + L")" : std::wstring()) + L", or switch the provider back to Ollama.");
        return;
    }
    // Settings › AI › Gemini's own connection: Google's generateContent API instead of its OpenAI-compatible endpoint
    if (s.provider.id == L"gemini" && s.provider.protocol == Protocol::OpenAi && ConfigManager::Instance().GetConfig().geminiNative) {
        s.provider.protocol = Protocol::Gemini;
        s.baseUrl = GeminiNativeBase(s.baseUrl);
    }
    std::wstring model = EffectiveModel(s);
    if (model.empty()) {
        emit(AiEvent::Kind::Status, L"Asking " + s.provider.name + L" for its models");
        std::wstring error;
        auto models = ListModels(s, error, &token);
        if (token.IsCancelled()) return;
        model = PickDefaultModel(s.provider.id, models);
        if (model.empty()) { emit(AiEvent::Kind::Error, error.empty() ? L"No model to use. Pick one in Settings › AI." : error); return; }
        std::lock_guard lock(g_modelMutex);
        g_pickedModel[s.provider.id + L"|" + s.baseUrl] = model;
    }
    if (s.provider.id == L"gemini") {   // its daily quota ran out earlier today: keep using the stand-in until it resets
        std::lock_guard lock(g_modelMutex);
        if (auto it = g_dailyStandIn.find(model); it != g_dailyStandIn.end() && it->second.second == PacificDay()) model = it->second.first;
    }
    s.model = model;
    emit(AiEvent::Kind::ModelChanged, model);

    const bool toolMode = !opts.toolsJson.empty() && opts.systemPrompt.empty();
    const Harness::Profile profile = Harness::ProfileFor(s.provider.id, model, true, OllamaClient::ContextSize());
    std::wstring systemPrompt = (toolMode && !opts.toolSystemPrompt.empty() ? opts.toolSystemPrompt
                              : !opts.systemPrompt.empty() ? opts.systemPrompt : Ai::BuildSystemPrompt(false)) + opts.personal + opts.extraSystem;
    if (opts.finalRound) systemPrompt += L"\n- This is the task's last step: don't call any tools now. Answer with what you found and what is left to do.";
    // Cloud models see much more than a local 8K window, but every token costs money: the profile says how much history
    // goes along (about 48K for most; a custom local server gets what its context holds)
    size_t historyBudget = profile.historyTokens > 0 ? static_cast<size_t>(profile.historyTokens)
                                                     : static_cast<size_t>(std::max(1024, profile.contextTokens - 600 - static_cast<int>(OllamaClient::EstimateTokens(systemPrompt) + opts.toolsJson.size() / 3)));
    // A round of a task in progress needs the task, not the whole chat (TrimHistory keeps the task's request and newest
    // round whatever the budget): about a third of the history makes those rounds faster (speed plan, item 3)
    if (profile.toolRoundTokens > 0 && IsToolRound(historyIn)) historyBudget = std::min(historyBudget, static_cast<size_t>(profile.toolRoundTokens));
    int dropped = 0;
    const std::vector<ChatMessage> history = OllamaClient::TrimHistory(historyIn, historyBudget, true, &dropped);
    if (dropped > 0) systemPrompt += L"\n- Older messages of this chat were left out; if the user refers to them, say so.";
    const std::string tools = toolMode ? opts.toolsJson : std::string();

    Json body = s.provider.protocol == Protocol::Anthropic ? BuildAnthropicBody(model, systemPrompt, history, tools, opts.temperature, opts.maxTokens)
              : s.provider.protocol == Protocol::Gemini    ? BuildGeminiBody(systemPrompt, history, tools, -1.0, opts.maxTokens, false)
                                                           : BuildOpenAiBody(model, systemPrompt, history, tools, opts.temperature, opts.maxTokens);
    if (s.provider.protocol == Protocol::OpenAi && (s.provider.id == L"openai" || s.provider.id == L"gemini")) {
        // Their reasoning models only take the default temperature, and OpenAI's newer ones want max_completion_tokens
        body.as_object().erase("temperature");
        if (body.contains("max_tokens")) {
            if (s.provider.id == L"openai") body["max_completion_tokens"] = body["max_tokens"];
            body.as_object().erase("max_tokens");
        }
    }
    // Gemini's thinking (Settings › AI › Gemini thinking): its own API takes a level on Gemini 3 and later; the
    // OpenAI-compatible one takes reasoning_effort. Thinking is most of the wait on Gemini 3.x Flash (33-60 s a round
    // on medium in real tasks), and "low" is the lowest level 3.8 Flash accepts.
    bool thinkingSet = false, minimalSent = false, mediaSent = false;
    std::wstring level = s.provider.id == L"gemini" ? Util::ToLowerW(ConfigManager::Instance().GetConfig().geminiThinking) : std::wstring();
    if (s.provider.id == L"gemini") {
        if (level == L"low" || level == L"medium" || level == L"high") {
            const std::wstring m = Util::ToLowerW(model);
            if (s.provider.protocol == Protocol::Gemini && (m.rfind(L"gemini-3", 0) == 0 || m.rfind(L"gemini-4", 0) == 0)) {
                // Routine rounds of a task (the last steps worked) think the least the model allows: the first round, and the
                // one after a step that didn't work, keep the setting (speed plan, item 4)
                minimalSent = opts.followUp && TakesMinimalThinking(m);
                Json::ObjectType tc;
                tc["thinkingLevel"] = Util::ToUtf8(minimalSent ? std::wstring(L"minimal") : level);
                if (!body.contains("generationConfig")) body["generationConfig"] = Json(Json::ObjectType{});
                body["generationConfig"]["thinkingConfig"] = Json(tc);
                thinkingSet = true;
            } else if (s.provider.protocol == Protocol::OpenAi) {
                body["reasoning_effort"] = Util::ToUtf8(level);
                thinkingSet = true;
            }
        }
        // A screenshot at medium detail: about 560 tokens instead of 1,120 on Gemini 3 and later. The numbered boxes and the
        // control list as text carry what the model needs to act (speed plan, item 14). Only the newest picture goes along,
        // so the request-wide setting is that picture's.
        const bool pictures = std::any_of(history.begin(), history.end(), [](const ChatMessage& m) { return !m.images.empty(); });
        bool mediaRefused = false;
        { std::lock_guard lock(g_modelMutex); mediaRefused = g_mediaRefused.count(Util::ToLowerW(model)) > 0; }
        if (s.provider.protocol == Protocol::Gemini && pictures && !mediaRefused) {
            if (!body.contains("generationConfig")) body["generationConfig"] = Json(Json::ObjectType{});
            body["generationConfig"]["mediaResolution"] = "MEDIA_RESOLUTION_MEDIUM";
            mediaSent = true;
        }
    }
    // OpenRouter reserves credit for the longest reply a request allows, and without max_tokens that is the model's
    // whole output limit (64K for some): a key with a small limit is refused before anything is said
    if (s.provider.id == L"openrouter" && !body.contains("max_tokens")) body["max_tokens"] = kOpenRouterMaxTokens;
    // Free models: a strong free model that takes tools, with free fallbacks for when one is busy (never a paid one)
    if (s.provider.id == L"openrouter") {
        std::vector<std::wstring> freeTools;
        {
            std::lock_guard lock(g_modelMutex);
            if (g_freeToolModelsAt && GetTickCount64() - g_freeToolModelsAt < 3600000) freeTools = g_freeToolModels;
        }
        const bool wantsFree = model == L"openrouter/free" || (model.size() > 5 && model.compare(model.size() - 5, 5, L":free") == 0);
        if (wantsFree && freeTools.empty()) {
            if (auto r = Util::HttpGetWithHeaders(s.baseUrl + L"/models", Headers(s), 15000, &token); r && r->statusCode == 200) {
                freeTools = ParseFreeToolModels(r->body);
                std::lock_guard lock(g_modelMutex);
                g_freeToolModels = freeTools;
                g_freeToolModelsAt = GetTickCount64();
            }
        }
        const std::vector<std::wstring> route = FreeRoute(model, freeTools);
        if (!route.empty()) {
            body["model"] = Util::ToUtf8(route.front());
            if (route.size() > 1) {
                Json::ArrayType list;
                for (const auto& m : route) list.push_back(Json(Util::ToUtf8(m)));
                body["models"] = Json(std::move(list));
            }
            if (route.front() != model) emit(AiEvent::Kind::ModelChanged, route.front());   // show which free model answers
        }
    }
    // Gemini's own API names the model in the address, so a stand-in model changes it
    auto urlFor = [&]() {
        if (s.provider.protocol == Protocol::Gemini) return s.baseUrl + L"/models/" + Util::UrlEncodeW(s.model) + L":streamGenerateContent?alt=sse";
        return s.baseUrl + (s.provider.protocol == Protocol::Anthropic ? L"/messages" : L"/chat/completions");
    };
    emit(AiEvent::Kind::Status, L"Asking " + Util::ToWide(Util::ToUtf8(model)));

    StreamParser parser(s.provider.protocol);
    std::string buffer;
    bool gotText = false, failed = false;
    ULONGLONG firstToken = 0, sentAt = 0, firstOutput = 0, firstCall = 0;
    auto flush = [&]() {
        const ULONGLONG now = GetTickCount64();
        if (parser.TakeThinking()) {
            if (!firstOutput) firstOutput = now;
            emit(AiEvent::Kind::Thinking, Util::ToWide(parser.TakeThinkingText()));
        }
        if (parser.CallCount() > 0 && !firstCall) firstCall = now;
        if (firstCall && !firstOutput) firstOutput = now;
        std::string t = parser.TakeText();
        if (!t.empty()) {
            if (!firstToken) firstToken = now;
            if (!firstOutput) firstOutput = now;
            gotText = true;
            emit(AiEvent::Kind::Token, Util::ToWide(t));
        }
    };
    auto post = [&]() {
        // A free tier's per-minute limit: wait for a free slot here instead of being refused (and burning a retry)
        if (profile.perMinute > 0)
            Harness::WaitCloudSlot(s.provider.id + L"|" + s.model, profile.perMinute, token, [&](int secs) {
                emit(AiEvent::Kind::Status, L"Waiting " + std::to_wstring(secs) + L" s for " + s.provider.name + L"'s per-minute limit");
            });
        if (token.IsCancelled()) return Util::HttpStreamResult{};
        NoteRequest(s.provider.id);
        std::string payload = body.serialize(false);
        if (round) round->bytesSent = payload.size();
        sentAt = GetTickCount64();
        firstOutput = firstCall = 0;
        return Util::HttpPostStreamWithHeaders(urlFor(), std::move(payload), Headers(s), [&](std::string_view chunk) -> bool {
            buffer.append(chunk);
            size_t nl;
            while ((nl = buffer.find('\n')) != std::string::npos) {
                const std::string line = buffer.substr(0, nl);
                buffer.erase(0, nl + 1);
                if (!parser.FeedLine(line)) { failed = true; return false; }
            }
            flush();
            return !token.IsCancelled();
        }, &token, 10000, 300000);
    };
    auto result = post();
    auto again = [&]() {
        buffer.clear();
        failed = false;
        parser = StreamParser(s.provider.protocol);
        result = post();
    };
    // A model that refuses the lighter settings ("minimal" thinking, medium pictures): the same request with the user's
    // thinking level and full pictures. The setting the error names is remembered for the rest of the session.
    if ((minimalSent || mediaSent) && !token.IsCancelled() && result.transportOk && result.statusCode == 400 && !gotText) {
        const std::string e = Util::ToLower(result.errorBody);
        const bool blamesThinking = e.find("think") != std::string::npos, blamesMedia = e.find("media") != std::string::npos;
        {
            std::lock_guard lock(g_modelMutex);
            if (minimalSent && blamesThinking) g_minimalRefused.insert(Util::ToLowerW(model));
            if (mediaSent && blamesMedia) g_mediaRefused.insert(Util::ToLowerW(model));
        }
        if (minimalSent) body["generationConfig"]["thinkingConfig"]["thinkingLevel"] = Util::ToUtf8(level);
        if (mediaSent) body["generationConfig"].as_object().erase("mediaResolution");
        minimalSent = mediaSent = false;
        again();
    }
    // A model that doesn't take the thinking setting (an older or unusual one): the same request without it
    if (thinkingSet && !token.IsCancelled() && result.transportOk && result.statusCode == 400 && !gotText) {
        if (body.contains("reasoning_effort")) body.as_object().erase("reasoning_effort");
        if (body.contains("generationConfig") && body["generationConfig"].contains("thinkingConfig"))
            body["generationConfig"].as_object().erase("thinkingConfig");
        again();
    }
    // "You requested up to 8192 tokens, but can only afford 1500": ask again for a reply that fits what the key may spend
    if (!token.IsCancelled() && result.transportOk && result.statusCode == 402 && !gotText && body.contains("max_tokens")) {
        const int afford = AffordableTokens(result.errorBody);
        if (afford >= 256) {
            body["max_tokens"] = afford - 16;
            again();
        }
    }
    // Limits that pass in seconds (a free tier's per-minute cap, a busy provider, OpenRouter settling recent requests):
    // wait as asked instead of failing the step. A daily cap won't pass, so it is reported at once.
    for (int attempt = 0; attempt < 2 && !token.IsCancelled() && result.transportOk && !gotText; ++attempt) {
        const bool transient = (result.statusCode == 429 && !IsDailyQuota(result.errorBody)) ||
                               result.statusCode == 503 ||   // "This model is currently experiencing high demand" (free tiers)
                               (result.statusCode == 402 && result.errorBody.find("in_flight_budget") != std::string::npos);
        if (!transient) break;
        int wait = result.retryAfterSeconds >= 0 ? result.retryAfterSeconds : RetryDelaySeconds(result.errorBody);
        if (wait < 0) wait = 5;
        if (wait > 60) break;   // longer than a step should hang: report it
        wait = std::max(wait, 1);
        emit(AiEvent::Kind::Status, s.provider.name + L" asked to wait " + std::to_wstring(wait) + L" s");
        for (int i = 0; i < wait * 4 && !token.IsCancelled(); ++i) Sleep(250);
        if (!token.IsCancelled()) again();
    }
    // Gemini: each model has its own daily allowance, so when one is used up another Flash-Lite carries on
    if (!token.IsCancelled() && result.transportOk && !gotText && s.provider.id == L"gemini" && result.statusCode == 429 &&
        IsDailyQuota(result.errorBody)) {
        std::wstring error;
        const std::wstring standIn = DailyStandIn(model, ListModels(s, error, &token));
        if (!standIn.empty() && !token.IsCancelled()) {
            {
                std::lock_guard lock(g_modelMutex);
                g_dailyStandIn[EffectiveModel(sIn)] = { standIn, PacificDay() };
            }
            emit(AiEvent::Kind::Status, model + L" used today's free requests; switching to " + standIn);
            emit(AiEvent::Kind::ModelChanged, standIn);
            model = standIn;
            s.model = standIn;
            if (s.provider.protocol != Protocol::Gemini) body["model"] = Util::ToUtf8(standIn);
            again();
        }
    }
    if (token.IsCancelled()) return;
    if (!buffer.empty() && !failed) parser.FeedLine(buffer);
    flush();
    if (round) {   // what the round log measures
        round->reused = result.reused;
        round->messagesSent = static_cast<int>(history.size());
        round->pictures = 0;
        round->pictureBytes = 0;
        for (const auto& m : history) {
            round->pictures += static_cast<int>(m.images.size());
            for (const auto& img : m.images) round->pictureBytes += img.size();
        }
        round->promptTokens = parser.PromptTokens();
        round->cachedTokens = parser.CachedTokens();
        round->thinkingTokens = parser.ThinkingTokens();
        if (parser.OutputTokens() > 0) round->outputTokens = parser.OutputTokens();
        if (sentAt && firstOutput) round->firstOutputSeconds = static_cast<double>(firstOutput - sentAt) / 1000.0;
        if (sentAt && firstCall) round->toolCallSeconds = static_cast<double>(firstCall - sentAt) / 1000.0;
    }

    if (!result.transportOk) { emit(AiEvent::Kind::Error, L"Couldn't reach " + s.provider.name + L". Check the internet connection."); return; }
    if (!result.ok()) { emit(AiEvent::Kind::Error, ErrorMessage(s, result.statusCode, result.errorBody)); return; }
    if (!parser.Error().empty()) { emit(AiEvent::Kind::Error, s.provider.name + L": " + parser.Error()); return; }

    const std::string calls = toolMode ? parser.ToolCallsJson() : std::string();
    // A stream that stopped without its end marker or a finish reason was cut off: its tool calls may be half written,
    // so none of them run (and the broken reply isn't resent as if it were whole)
    if (!calls.empty() && !parser.Done() && parser.StopReason().empty()) {
        emit(AiEvent::Kind::Error, s.provider.name + L"'s answer was cut off before it finished, so none of its steps were run. Try again.");
        return;
    }
    if (!calls.empty()) emit(AiEvent::Kind::ToolCalls, Util::ToWide(calls));
    if (parser.OutputTokens() > 0) {
        const double secs = firstToken ? static_cast<double>(GetTickCount64() - firstToken) / 1000.0 : 0.0;
        wchar_t stats[96];
        if (secs > 0.2) swprintf_s(stats, L"%.1f tok/s · %lld tokens", static_cast<double>(parser.OutputTokens()) / secs, parser.OutputTokens());
        else swprintf_s(stats, L"%lld tokens", parser.OutputTokens());
        emit(AiEvent::Kind::Stats, stats);
    }
    if (!gotText && calls.empty()) {
        emit(AiEvent::Kind::Error, parser.StopReason() == "length" || parser.StopReason() == "max_tokens"
                                       ? s.provider.name + L" stopped before answering (length limit)."
                                       : s.provider.name + L" sent an empty answer. Try again or pick another model.");
        return;
    }
    // "length": the answer was cut off at the length limit (a writing version then isn't offered to paste)
    emit(AiEvent::Kind::Done, parser.StopReason() == "length" || parser.StopReason() == "max_tokens" ? L"length" : L"");
}

// ---- One-off requests: the web helper and the planner ----

namespace {
// The model a helper uses: the chat's own when Gemini is the chat's provider, else a Flash-Lite from the list
std::wstring HelperModel(Settings& s, Util::CancelToken& token, std::wstring& error) {
    std::wstring model = EffectiveModel(s);
    if (model.empty()) {
        model = PickDefaultModel(s.provider.id, ListModels(s, error, &token));
        if (model.empty()) return {};
        std::lock_guard lock(g_modelMutex);
        g_pickedModel[s.provider.id + L"|" + s.baseUrl] = model;
    }
    if (s.provider.id == L"gemini") {
        std::lock_guard lock(g_modelMutex);
        if (auto it = g_dailyStandIn.find(model); it != g_dailyStandIn.end() && it->second.second == PacificDay()) model = it->second.first;
    }
    return model;
}

// One streamed request, collected whole (the helpers don't show their words as they come)
bool PostCollect(const Settings& s, const std::wstring& url, const Json& body, Util::CancelToken& token, std::string& out, std::wstring& error) {
    const Harness::Profile profile = Harness::ProfileFor(s.provider.id, s.model, true, 0);
    if (profile.perMinute > 0) Harness::WaitCloudSlot(s.provider.id + L"|" + s.model, profile.perMinute, token, {});
    if (token.IsCancelled()) return false;
    NoteRequest(s.provider.id);
    auto r = Util::HttpPostStreamWithHeaders(url, body.serialize(false), Headers(s), [&](std::string_view chunk) {
        if (out.size() < 4000000) out.append(chunk);
        return !token.IsCancelled();
    }, &token, 10000, 120000);
    if (token.IsCancelled()) return false;
    if (!r.transportOk) { error = L"Couldn't reach " + s.provider.name + L"."; return false; }
    if (!r.ok()) { error = ErrorMessage(s, r.statusCode, r.errorBody); return false; }
    return true;
}
} // namespace

Grounded GroundedAnswer(const std::wstring& question, Util::CancelToken& token, std::wstring& error) {
    Settings s;
    if (!SettingsFor(L"gemini", s)) { error = L"No Gemini key."; return {}; }
    s.provider.protocol = Protocol::Gemini;
    s.baseUrl = GeminiNativeBase(s.baseUrl);
    s.model = HelperModel(s, token, error);
    if (s.model.empty()) { if (error.empty()) error = L"No Gemini model to use."; return {}; }
    ChatMessage q;
    q.role = L"user";
    q.content = question;
    const Json body = BuildGeminiBody(L"Answer the question with Google Search, in at most 150 words, plain text. Give numbers, dates and names "
                                      L"exactly as the sources say. If the sources don't answer it, say so.",
                                      { q }, std::string(), -1.0, 700, true);
    std::string raw;
    if (!PostCollect(s, s.baseUrl + L"/models/" + Util::UrlEncodeW(s.model) + L":generateContent", body, token, raw, error)) return {};
    Grounded g = ParseGrounded(raw);
    if (g.answer.empty()) error = L"Gemini gave no answer.";
    return g;
}

std::wstring AskOnce(const Settings& sIn, const std::wstring& systemPrompt, const std::wstring& question, Util::CancelToken& token, std::wstring& error) {
    Settings s = sIn;
    if (s.provider.needsKey && s.apiKey.empty()) { error = L"No " + s.provider.name + L" key."; return {}; }
    s.model = HelperModel(s, token, error);
    if (s.model.empty()) { if (error.empty()) error = L"No model to use."; return {}; }
    ChatOptions o;
    o.systemPrompt = systemPrompt;
    o.maxTokens = 900;
    std::wstring text, failure;
    bool done = false;
    ChatMessage q;
    q.role = L"user";
    q.content = question;
    RunChat(s, { q }, o, token, [&](AiEvent::Kind k, std::wstring t) {
        if (k == AiEvent::Kind::Token) text += t;
        else if (k == AiEvent::Kind::Error) failure = t;
        else if (k == AiEvent::Kind::Done) done = true;
    });
    if (!done) { error = failure.empty() ? L"No answer." : failure; return {}; }
    return Util::TrimW(text);
}

// ---- Requests per day (Settings > AI shows what is left of a free tier) ----

namespace {
std::mutex g_countMutex;
std::map<std::wstring, std::pair<int, int>> g_counts;   // provider -> {day, requests}
bool g_countsLoaded = false;

int DayFor(const std::wstring& provider) {
    if (provider == L"gemini") return PacificDay();   // Google resets at midnight Pacific; others at midnight UTC
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t{ { ft.dwLowDateTime, ft.dwHighDateTime } };
    return static_cast<int>(t.QuadPart / 864000000000ULL);
}
std::wstring CountsFile() { return Util::GetDataDir() + L"\\ai_requests.txt"; }
void LoadCounts() {
    if (g_countsLoaded) return;
    g_countsLoaded = true;
    std::wifstream in(CountsFile());
    std::wstring provider;
    int day = 0, n = 0;
    while (in >> provider >> day >> n) g_counts[provider] = { day, n };
}
void SaveCounts() {
    std::wofstream out(CountsFile(), std::ios::trunc);
    for (const auto& [p, c] : g_counts) out << p << L' ' << c.first << L' ' << c.second << L'\n';
}
} // namespace

void NoteRequest(const std::wstring& provider) {
    std::lock_guard lock(g_countMutex);
    LoadCounts();
    auto& c = g_counts[provider];
    const int day = DayFor(provider);
    if (c.first != day) c = { day, 0 };
    ++c.second;
    SaveCounts();
}

int RequestsToday(const std::wstring& provider) {
    std::lock_guard lock(g_countMutex);
    LoadCounts();
    auto it = g_counts.find(provider);
    return it != g_counts.end() && it->second.first == DayFor(provider) ? it->second.second : 0;
}

int FreeDailyLimit(const std::wstring& provider) {
    const std::wstring model = Util::ToLowerW(ConfigManager::Instance().GetConfig().cloudModel);
    if (provider == L"gemini" && (model.empty() || model.find(L"flash-lite") != std::wstring::npos)) return 500;   // AI Studio's free tier, per model
    if (provider == L"openrouter" && (model.empty() || model == L"openrouter/free" ||
                                      (model.size() > 5 && model.compare(model.size() - 5, 5, L":free") == 0)))
        return 50;   // free models without bought credits
    return 0;
}

} // namespace Wincast::Engine::CloudAi
