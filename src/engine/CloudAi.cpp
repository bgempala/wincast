#include "engine/CloudAi.h"
#include "engine/AiActions.h"
#include "engine/SecretStore.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <deque>
#include <map>
#include <mutex>

namespace Wincast::Engine::CloudAi {

using Json = Util::JsonValue;

namespace {

std::mutex g_modelMutex;
std::map<std::wstring, std::wstring> g_pickedModel;   // provider id -> model picked from its list this session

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
        { L"openrouter", L"OpenRouter", L"https://openrouter.ai/api/v1", Protocol::OpenAi, L"openrouter/auto", true },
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

std::wstring EffectiveModel(const Settings& s) {
    if (!s.model.empty()) return s.model;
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
        pick = best([&](const std::wstring& m) { return m.find(L"gemini") != std::wstring::npos && m.find(L"flash") != std::wstring::npos && !HasAny(m, notChat) && m.find(L"lite") == std::wstring::npos && m.find(L"preview") == std::wstring::npos && m.find(L"exp") == std::wstring::npos; });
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
    } else if (!s.apiKey.empty()) {
        h += L"Authorization: Bearer " + s.apiKey + L"\r\n";
    }
    if (s.provider.id == L"openrouter") h += L"X-Title: Wincast\r\n";
    return h;
}

std::wstring ErrorMessage(const Settings& s, int status, const std::string& body) {
    std::wstring detail;
    if (auto parsed = Json::parse(body)) {
        const Json* root = &*parsed;
        if (root->is_array() && root->size() > 0) root = &(*root)[0];
        const Json& err = (*root)["error"];
        if (err.is_object()) detail = Util::ToWide(err["message"].as_string());
        else if (err.is_string()) detail = Util::ToWide(err.as_string());
        if (detail.empty()) detail = Util::ToWide((*root)["message"].as_string());
    } else if (!body.empty() && body.size() < 300) {
        detail = Util::TrimW(Util::ToWide(body));
    }
    if (detail.size() > 300) detail = detail.substr(0, 300) + L"…";
    const std::wstring name = s.provider.name;
    const std::wstring tail = detail.empty() ? std::wstring() : L" (" + detail + L")";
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
        if (d["usage"].is_object() && d["usage"]["completion_tokens"].is_number()) m_outputTokens = d["usage"]["completion_tokens"].as_int64();
        if (!d["choices"].is_array() || d["choices"].size() == 0) return;
        const Json& choice = d["choices"][0];
        const Json& delta = choice["delta"].is_object() ? choice["delta"] : choice["message"];
        if (delta["content"].is_string()) m_text += delta["content"].as_string();
        if ((delta["reasoning_content"].is_string() && !delta["reasoning_content"].as_string().empty()) ||
            (delta["reasoning"].is_string() && !delta["reasoning"].as_string().empty())) m_thinking = true;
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
        else if (dt == "thinking_delta" || dt == "signature_delta") m_thinking = true;
        else if (dt == "input_json_delta") {
            const int index = d["index"].as_int();
            if (index >= 0 && static_cast<size_t>(index) < m_blockToCall.size() && m_blockToCall[static_cast<size_t>(index)] >= 0)
                m_calls[static_cast<size_t>(m_blockToCall[static_cast<size_t>(index)])].args += delta["partial_json"].as_string();
        }
    } else if (type == "message_delta") {
        if (d["delta"]["stop_reason"].is_string()) m_stopReason = d["delta"]["stop_reason"].as_string();
        if (d["usage"]["output_tokens"].is_number()) m_outputTokens = d["usage"]["output_tokens"].as_int64();
    } else if (type == "message_start") {
        if (d["message"]["usage"]["output_tokens"].is_number()) m_outputTokens = d["message"]["usage"]["output_tokens"].as_int64();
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
        if (!id.empty()) out.push_back(Util::ToWide(id));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (out.empty()) error = s.provider.name + L" listed no models.";
    return out;
}

void RunChat(const Settings& sIn, const std::vector<ChatMessage>& historyIn, const ChatOptions& opts,
             Util::CancelToken& token, const Emit& emit) {
    Settings s = sIn;
    if (s.provider.needsKey && s.apiKey.empty()) {
        const wchar_t* env = SecretStore::EnvironmentVariable(s.provider.id);
        emit(AiEvent::Kind::Error, L"Add your " + s.provider.name + L" API key in Settings › AI" +
                                   (env ? std::wstring(L" (or set ") + env + L")" : std::wstring()) + L", or switch the provider back to Ollama.");
        return;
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
    s.model = model;
    emit(AiEvent::Kind::ModelChanged, model);

    const bool toolMode = !opts.toolsJson.empty() && opts.systemPrompt.empty();
    const std::wstring systemPrompt = toolMode && !opts.toolSystemPrompt.empty() ? opts.toolSystemPrompt
                                    : !opts.systemPrompt.empty() ? opts.systemPrompt : Ai::BuildSystemPrompt(false);
    // Cloud models see much more than a local 8K window, but every token costs money: keep about 48K of history
    const std::vector<ChatMessage> history = OllamaClient::TrimHistory(historyIn, 48000);
    const std::string tools = toolMode ? opts.toolsJson : std::string();

    Json body = s.provider.protocol == Protocol::Anthropic
                    ? BuildAnthropicBody(model, systemPrompt, history, tools, opts.temperature, opts.maxTokens)
                    : BuildOpenAiBody(model, systemPrompt, history, tools, opts.temperature, opts.maxTokens);
    if (s.provider.protocol == Protocol::OpenAi && (s.provider.id == L"openai" || s.provider.id == L"gemini")) {
        // Their reasoning models only take the default temperature, and OpenAI's newer ones want max_completion_tokens
        body.as_object().erase("temperature");
        if (body.contains("max_tokens")) {
            if (s.provider.id == L"openai") body["max_completion_tokens"] = body["max_tokens"];
            body.as_object().erase("max_tokens");
        }
    }
    const std::wstring url = s.baseUrl + (s.provider.protocol == Protocol::Anthropic ? L"/messages" : L"/chat/completions");
    emit(AiEvent::Kind::Status, L"Asking " + Util::ToWide(Util::ToUtf8(model)));

    StreamParser parser(s.provider.protocol);
    std::string buffer;
    bool gotText = false, failed = false;
    ULONGLONG firstToken = 0;
    auto flush = [&]() {
        if (parser.TakeThinking()) emit(AiEvent::Kind::Thinking, L"");
        std::string t = parser.TakeText();
        if (!t.empty()) {
            if (!firstToken) firstToken = GetTickCount64();
            gotText = true;
            emit(AiEvent::Kind::Token, Util::ToWide(t));
        }
    };
    auto result = Util::HttpPostStreamWithHeaders(url, body.serialize(false), Headers(s), [&](std::string_view chunk) -> bool {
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
    if (token.IsCancelled()) return;
    if (!buffer.empty() && !failed) parser.FeedLine(buffer);
    flush();

    if (!result.transportOk) { emit(AiEvent::Kind::Error, L"Couldn't reach " + s.provider.name + L". Check the internet connection."); return; }
    if (!result.ok()) { emit(AiEvent::Kind::Error, ErrorMessage(s, result.statusCode, result.errorBody)); return; }
    if (!parser.Error().empty()) { emit(AiEvent::Kind::Error, s.provider.name + L": " + parser.Error()); return; }

    const std::string calls = toolMode ? parser.ToolCallsJson() : std::string();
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
    emit(AiEvent::Kind::Done, L"");
}

} // namespace Wincast::Engine::CloudAi
