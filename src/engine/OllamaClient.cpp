#include "engine/OllamaClient.h"
#include "engine/AiActions.h"
#include "engine/CloudAi.h"
#include "engine/ClaudeCodeBridge.h"
#include "engine/Harness.h"
#include "engine/McpClient.h"
#include "engine/RoundLog.h"
#include "engine/Workspace.h"
#include "Config.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include "utils/HttpUtil.h"
#include "utils/PathUtil.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace Wincast::Engine {

struct OllamaClient::Settings {
    std::wstring endpoint;
    std::wstring preferredModel;
    bool autoStart = true;
    bool think = false;
    bool actions = true;
    bool toolsAllowed = false;   // "Let the AI do things" is on: tool definitions may be sent
    std::string toolsJson;       // prewarm only: tool list + prompt to read once so they are cached
    std::wstring toolSystemPrompt;
    bool gpuOnly = true;
    int numCtx = 8192;
    int keepAliveMinutes = 3;
};

namespace {

// Connector tools (a browser alone adds ~25 tools, ~5K tokens) and the pages they return don't fit next to Wincast's own
// tools in an 8K context: Ollama would cut the start of the prompt, request included. With any connector listed, chat
// and prewarm both use at least 16K (the same value for both, so Ollama doesn't reload the model in between).
int EffectiveNumCtx(int configured) {
    constexpr int kMinimum = 8192;   // the tool definitions and prompt alone are ~4.5K tokens: 4K made every task fail
    constexpr int kWithConnectors = 16384;
    if (configured < kMinimum) configured = kMinimum;
    // connectors and project work bring long tool lists and long results: never less than 16K
    if (configured < kWithConnectors && (!McpClient::Tools().empty() || Workspace::Any())) return kWithConnectors;
    return configured;
}

// Same options for prewarm and chat: Ollama reloads the model when num_ctx differs.
Util::JsonValue BuildOptions(bool gpuOnly, int numCtx, double temperature, int maxTokens) {
    Util::JsonValue options(Util::JsonValue::ObjectType{});
    options["temperature"] = temperature;
    options["num_ctx"] = numCtx;
    if (gpuOnly) options["num_gpu"] = 999; // offload every layer to the GPU
    if (maxTokens > 0) options["num_predict"] = maxTokens;
    return options;
}

int CountTools(const std::string& toolsJson) {
    if (toolsJson.empty()) return 0;
    auto parsed = Util::JsonValue::parse(toolsJson);
    return parsed && parsed->is_array() ? static_cast<int>(parsed->size()) : 0;
}

// What a round log entry needs to know about a request before it is sent (the parts every provider shares)
RoundLog::Round StartRound(const std::wstring& provider, const ChatOptions& o, const std::vector<ChatMessage>& history) {
    RoundLog::Round r;
    r.provider = provider;
    r.kind = !o.systemPrompt.empty() ? "text" : o.toolsJson.empty() ? "chat" : "tools";
    r.toolsOffered = CountTools(o.toolsJson);
    r.toolsBytes = o.toolsJson.size();
    const std::wstring& system = !o.systemPrompt.empty() ? o.systemPrompt : o.toolSystemPrompt;
    r.systemTokens = OllamaClient::EstimateTokens(system + o.personal);
    size_t messages = 0;
    for (const auto& m : history) messages += OllamaClient::EstimateTokens(m.modelText.empty() ? m.content + m.context : m.modelText) + 4 + m.toolCallsJson.size() / 3;
    r.estPromptTokens = r.systemTokens + r.toolsBytes / 3 + messages;
    r.messagesIn = r.messagesSent = static_cast<int>(history.size());
    return r;
}

// Watches a request's events so the round can say how it ended
struct RoundWatch {
    std::mutex m;
    int toolCalls = 0;
    bool error = false;
    bool text = false;
    bool done = false;   // the answer finished (a later cancel, e.g. by the next request, doesn't make it "cancelled")
    std::wstring model;
    void See(const AiEvent& ev) {
        std::lock_guard lock(m);
        if (ev.kind == AiEvent::Kind::Done) done = true;
        else if (ev.kind == AiEvent::Kind::ToolCalls) {
            auto parsed = Util::JsonValue::parse(Util::ToUtf8(ev.text));
            toolCalls += parsed && parsed->is_array() ? static_cast<int>(parsed->size()) : 1;
        } else if (ev.kind == AiEvent::Kind::Error) error = true;
        else if (ev.kind == AiEvent::Kind::Token && !ev.text.empty()) text = true;
        else if (ev.kind == AiEvent::Kind::ModelChanged) model = ev.text;
    }
    void Finish(RoundLog::Round& r, bool cancelled, std::chrono::steady_clock::time_point start) {
        std::lock_guard lock(m);
        if (r.model.empty()) r.model = model;
        r.toolCalls = toolCalls;
        r.stop = RoundLog::StopReason(cancelled && !done && !error, error, toolCalls, text);
        r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }
};

std::wstring FindOllamaExe() {
    wchar_t found[MAX_PATH] = { 0 };
    if (SearchPathW(nullptr, L"ollama.exe", nullptr, MAX_PATH, found, nullptr) > 0) return found;

    auto fromEnv = [](const wchar_t* var, const wchar_t* tail) -> std::wstring {
        wchar_t base[MAX_PATH] = { 0 };
        if (GetEnvironmentVariableW(var, base, MAX_PATH) == 0) return {};
        std::wstring path = std::wstring(base) + tail;
        return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES ? path : std::wstring();
    };

    for (auto candidate : {
            fromEnv(L"LOCALAPPDATA", L"\\Programs\\Ollama\\ollama.exe"),
            fromEnv(L"ProgramFiles", L"\\Ollama\\ollama.exe"),
            fromEnv(L"ProgramFiles(x86)", L"\\Ollama\\ollama.exe") }) {
        if (!candidate.empty()) return candidate;
    }
    return {};
}

// Our environment plus `extra` (a variable the user already set keeps their value), as a CreateProcess block.
std::wstring EnvironmentWith(std::initializer_list<std::pair<const wchar_t*, const wchar_t*>> extra) {
    std::vector<std::wstring> vars;
    if (wchar_t* env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) vars.emplace_back(p);
        FreeEnvironmentStringsW(env);
    }
    for (const auto& [name, value] : extra) {
        if (GetEnvironmentVariableW(name, nullptr, 0) == 0) vars.push_back(std::wstring(name) + L"=" + value);
    }
    std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::wstring block;
    for (const auto& v : vars) { block += v; block += L'\0'; }
    block += L'\0';
    return block;
}

bool LaunchOllamaServe(const std::wstring& exe) {
    std::wstring cmd = L"\"" + exe + L"\" serve";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    // Flash attention + an 8-bit KV cache roughly halve the context's GPU memory, so a 12B model fits entirely on an
    // 8 GB card (measured: 42 vs 37 tok/s, follow-ups 1.3 vs 2.1 s). Only for the server we start, never for apps
    // launched from Wincast, and the user's own OLLAMA_* settings win.
    std::wstring env = EnvironmentWith({ { L"OLLAMA_FLASH_ATTENTION", L"1" }, { L"OLLAMA_KV_CACHE_TYPE", L"q8_0" } });
    // A hidden console, not "no console" (DETACHED_PROCESS): Ollama starts a runner process whenever it loads
    // a model, and a runner with no console to inherit gets a brand-new visible terminal window that steals the focus.
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT,
                        env.data(), nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool SleepUnlessCancelled(Util::CancelToken& token, int ms) {
    for (int waited = 0; waited < ms; waited += 50) {
        if (token.IsCancelled()) return false;
        Sleep(50);
    }
    return !token.IsCancelled();
}

std::wstring ToLowerTrim(const std::wstring& s) { return Util::ToLowerW(Util::TrimW(s)); }

std::wstring NamePart(const std::wstring& modelLower) {
    size_t colon = modelLower.rfind(L':');
    size_t slash = modelLower.rfind(L'/');
    if (colon != std::wstring::npos && (slash == std::wstring::npos || colon > slash)) {
        return modelLower.substr(0, colon);
    }
    return modelLower;
}

bool HasTag(const std::wstring& modelLower) {
    size_t colon = modelLower.rfind(L':');
    size_t slash = modelLower.rfind(L'/');
    return colon != std::wstring::npos && (slash == std::wstring::npos || colon > slash);
}

} // namespace

OllamaClient& OllamaClient::Instance() {
    // Intentionally leaked: detached worker threads may still reference it while the process exits.
    static OllamaClient* s_instance = new OllamaClient();
    return *s_instance;
}

// ---- Pure helpers ---------------------------------------------------------------------------

bool OllamaClient::ModelMatches(const std::wstring& installedName, const std::wstring& wanted) {
    std::wstring have = ToLowerTrim(installedName);
    std::wstring want = ToLowerTrim(wanted);
    if (want.empty()) return false;
    if (have == want) return true;
    if (!HasTag(want)) {
        // "llama3" matches "llama3:latest", "llama3:8b", ...
        return NamePart(have) == want;
    }
    return false;
}

std::wstring OllamaClient::PickModel(const std::vector<OllamaModel>& installed,
                                     const std::wstring& preferred,
                                     const std::wstring& current,
                                     bool* usedFallback) {
    if (usedFallback) *usedFallback = false;
    if (installed.empty()) return {};

    const bool hasPreference = !Util::TrimW(preferred).empty();
    if (hasPreference) {
        // Exact name first, then name-without-tag
        for (const auto& m : installed) {
            if (m.chat && ToLowerTrim(m.name) == ToLowerTrim(preferred)) return m.name;
        }
        for (const auto& m : installed) {
            if (m.chat && ModelMatches(m.name, preferred)) return m.name;
        }
        if (usedFallback) *usedFallback = true;
    }

    if (!current.empty()) {
        for (const auto& m : installed) {
            if (m.chat && m.name == current) return m.name;
        }
    }
    // Never fall back to an embedding model: every chat request to it fails with "does not support chat"
    for (const auto& m : installed) {
        if (m.chat) return m.name;
    }
    return {};
}

std::wstring OllamaClient::PlainError(const std::wstring& raw) {
    std::wstring low = raw;
    for (auto& ch : low) ch = static_cast<wchar_t>(towlower(ch));
    if (low.find(L"context size") != std::wstring::npos || low.find(L"context length") != std::wstring::npos ||
        low.find(L"context window") != std::wstring::npos)
        return L"This chat got too long for the model's memory. Start a new chat (Ctrl+N), or give it more in "
               L"Settings › AI › Memory of the conversation.";
    return raw;
}

std::wstring OllamaClient::ErrorFromBody(std::string_view body) {
    auto parsed = Util::JsonValue::parse(body);
    if (parsed && parsed->is_object() && parsed->contains("error")) {
        return PlainError(Util::ToWide((*parsed)["error"].as_string()));
    }
    std::wstring raw = Util::TrimW(Util::ToWide(body.substr(0, 300)));
    return raw;
}

std::wstring OllamaClient::DisplayName(const std::wstring& model, size_t maxChars) {
    std::wstring name = model;
    size_t slash = name.rfind(L'/');
    if (slash != std::wstring::npos) name.erase(0, slash + 1);
    if (name.size() <= maxChars) return name;

    // Keep the tag (":e2b") visible, ellipsize the middle of the name
    size_t colon = name.rfind(L':');
    std::wstring tag = (colon == std::wstring::npos) ? L"" : name.substr(colon);
    std::wstring base = (colon == std::wstring::npos) ? name : name.substr(0, colon);
    size_t keep = maxChars > tag.size() + 1 ? maxChars - tag.size() - 1 : 1;
    return base.substr(0, keep) + L"…" + tag;
}

bool OllamaClient::IsLocalEndpoint(const std::wstring& endpoint) {
    std::wstring e = Util::ToLowerW(endpoint);
    size_t start = e.find(L"://");
    start = (start == std::wstring::npos) ? 0 : start + 3;
    size_t end = e.find_first_of(L"/", start);
    std::wstring hostPort = e.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);

    std::wstring host;
    if (!hostPort.empty() && hostPort[0] == L'[') {
        size_t close = hostPort.find(L']');
        host = hostPort.substr(0, close == std::wstring::npos ? std::wstring::npos : close + 1);
    } else {
        host = hostPort.substr(0, hostPort.find(L':'));
    }
    return host == L"localhost" || host == L"127.0.0.1" || host == L"[::1]" || host == L"0.0.0.0";
}

size_t OllamaClient::EstimateTokens(const std::wstring& text) {
    // ~3 characters per token for Latin text (a bit pessimistic); CJK and similar scripts are ~1 token per character
    size_t wide = 0;
    for (wchar_t c : text) {
        if (c >= 0x2E80) ++wide;
    }
    return wide + (text.size() - wide + 2) / 3;
}

namespace {
// A long tool result's full text, kept for a day in %LOCALAPPDATA%\Wincast\results so the model can read_file it
std::wstring SaveFullResult(const std::wstring& text) {
    const std::wstring dir = Util::GetLocalDataDir() + L"\\results";
    CreateDirectoryW(dir.c_str(), nullptr);
    static std::once_flag cleaned;
    std::call_once(cleaned, [&] {   // results older than a day go
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.txt").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const ULONGLONG nowT = (static_cast<ULONGLONG>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
        do {
            const ULONGLONG t = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            if (nowT > t && nowT - t > 864000000000ULL) DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    });
    const size_t hash = std::hash<std::wstring>{}(text);
    wchar_t name[40];
    swprintf_s(name, L"\\result_%016llx.txt", static_cast<unsigned long long>(hash));
    const std::wstring path = dir + name;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return path;
    const std::string utf8 = Util::ToUtf8(text);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    DWORD written = 0;
    const bool ok = WriteFile(f, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr) && written == utf8.size();
    CloseHandle(f);
    return ok ? path : std::wstring();
}
} // namespace

void OllamaClient::DropOlderScreenshots(std::vector<ChatMessage>& history) {
    bool newest = true;
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        if (it->images.empty() || it->role != L"user" || !it->hidden) continue;
        if (newest) { newest = false; continue; }
        it->images.clear();
        it->content = L"(An earlier screenshot, not sent again: the newer results show the screen since.)";
        it->modelText.clear();
    }
}

std::vector<ChatMessage> OllamaClient::TrimHistory(const std::vector<ChatMessage>& historyIn, size_t budgetTokens, bool saveFull, int* dropped) {
    if (dropped) *dropped = 0;
    if (historyIn.empty()) return {};
    // Only the newest screenshot goes along (copied only when there is more than one: pictures are large)
    std::vector<ChatMessage> pruned;
    if (std::count_if(historyIn.begin(), historyIn.end(), [](const ChatMessage& m) { return m.hidden && m.role == L"user" && !m.images.empty(); }) > 1) {
        pruned = historyIn;
        DropOlderScreenshots(pruned);
    }
    const std::vector<ChatMessage>& history = pruned.empty() ? historyIn : pruned;
    auto costOf = [](const ChatMessage& m) {
        size_t cost = (m.modelText.empty() ? EstimateTokens(m.content) + EstimateTokens(m.context) : EstimateTokens(m.modelText)) + 4;
        return cost + m.toolCallsJson.size() / 3 + m.images.size() * 800;   // a picture costs a few hundred tokens
    };
    auto total = [&](const std::vector<ChatMessage>& v) {
        size_t t = 0;
        for (const auto& m : v) t += costOf(m);
        return t;
    };
    if (total(history) <= budgetTokens) return history;

    // The task in progress: from the newest message the user typed to the end. It is never dropped (without it a small
    // model sees only tool results and forgets what it was asked); long tool results in it are shortened instead.
    size_t task = history.size() - 1;
    for (size_t i = history.size(); i-- > 0;) {
        if (history[i].role == L"user" && !history[i].hidden) { task = i; break; }
    }
    std::vector<ChatMessage> earlier(history.begin(), history.begin() + static_cast<std::ptrdiff_t>(task));
    std::vector<ChatMessage> current(history.begin() + static_cast<std::ptrdiff_t>(task), history.end());

    // 1. Before anything of this task is cut: earlier tasks' tool output and pictures (the answers that followed them
    //    say what mattered) become one-line notes
    for (auto& m : earlier) {
        if (total(earlier) + total(current) <= budgetTokens) break;
        if (m.role == L"tool" && costOf(m) > 40) {
            const std::wstring& text = m.modelText.empty() ? m.content : m.modelText;
            const size_t lines = static_cast<size_t>(std::count(text.begin(), text.end(), L'\n')) + 1;
            m.modelText = L"[Earlier result of " + (m.toolName.empty() ? std::wstring(L"a tool") : m.toolName) + L" (" + std::to_wstring(lines) +
                          L" lines), hidden to save memory]";
        }
        m.images.clear();
    }

    // 2. This task's long results, oldest first, down to their start, end and the lines that stand out
    const std::wstring request = current.front().content;
    std::map<size_t, std::wstring> saved;   // index in `current` -> full text file
    for (size_t cap : { 6000u, 2400u, 1000u, 300u }) {
        if (total(current) <= budgetTokens) break;
        for (size_t k = 1; k < current.size() && total(current) > budgetTokens; ++k) {
            if (current[k].role != L"tool") continue;
            std::wstring& text = current[k].modelText.empty() ? current[k].content : current[k].modelText;
            if (text.size() <= cap) continue;
            if (saveFull && !saved.count(k)) saved[k] = SaveFullResult(text);
            text = Harness::DigestResult(text, cap, request, saveFull ? saved[k] : std::wstring());
        }
    }
    // Still too big (pictures, many rounds): drop this task's oldest rounds, keeping the request and the newest round
    while (total(current) > budgetTokens && current.size() > 2) {
        size_t end = 2;
        while (end < current.size() && (current[end].role == L"tool" || (current[end].role == L"user" && current[end].hidden))) ++end;
        if (end >= current.size()) break;
        if (dropped) *dropped += static_cast<int>(end - 1);
        current.erase(current.begin() + 1, current.begin() + static_cast<std::ptrdiff_t>(end));
    }

    // 3. One oversized earlier message (a pasted document) is shortened rather than taking the whole conversation with it
    const size_t room = total(current) < budgetTokens ? budgetTokens - total(current) : 0;
    for (auto& m : earlier) {
        if (costOf(m) <= room / 3 + 50 || room < 300) continue;
        std::wstring& text = m.modelText.empty() ? m.content : m.modelText;
        if (!m.modelText.empty() || m.context.empty()) text = Harness::DigestResult(text, room, request, {});
        else { m.modelText = Harness::DigestResult(m.content + L"\n\n" + m.context, room, request, {}); }
    }

    // 4. Earlier conversation, newest first, while it fits; it is cut only before a message the user typed. A summary of
    //    the chat (written when it moved from a cloud model) stands for everything before it and is always kept.
    size_t summaryAt = earlier.size();
    for (size_t i = earlier.size(); i-- > 0;) {
        if (earlier[i].role == L"user" && earlier[i].hidden && earlier[i].content.rfind(kChatSummaryMark, 0) == 0) { summaryAt = i; break; }
    }
    const bool hasSummary = summaryAt < earlier.size();
    size_t used = total(current) + (hasSummary ? costOf(earlier[summaryAt]) : 0);
    std::vector<ChatMessage> older;
    for (size_t i = earlier.size(); i > (hasSummary ? summaryAt + 1 : 0);) {
        --i;
        const size_t cost = costOf(earlier[i]);
        if (used + cost > budgetTokens) break;
        used += cost;
        older.push_back(earlier[i]);
    }
    std::reverse(older.begin(), older.end());
    while (!older.empty() && !(older.front().role == L"user" && !older.front().hidden)) older.erase(older.begin());
    if (hasSummary) older.insert(older.begin(), earlier[summaryAt]);
    if (dropped) *dropped += static_cast<int>(earlier.size() - older.size());
    older.insert(older.end(), current.begin(), current.end());
    return older;
}

Util::JsonValue OllamaClient::BuildMessages(const std::wstring& systemPrompt, const std::vector<ChatMessage>& history) {
    Util::JsonValue::ArrayType arr;
    {
        Util::JsonValue::ObjectType sys;
        sys["role"] = "system";
        sys["content"] = Util::ToUtf8(systemPrompt);
        arr.push_back(sys);
    }
    for (const auto& msg : history) {
        if (msg.role == L"system") continue;
        Util::JsonValue::ObjectType m;
        m["role"] = Util::ToUtf8(msg.role);
        std::wstring content = msg.content;
        if (!msg.modelText.empty()) content = msg.modelText;
        else if (!msg.context.empty()) content += (content.empty() ? std::wstring() : std::wstring(L"\n\n")) + msg.context;
        m["content"] = Util::ToUtf8(content);
        if (msg.role == L"tool" && !msg.toolName.empty()) m["tool_name"] = Util::ToUtf8(msg.toolName);
        if (!msg.toolCallsJson.empty()) {
            if (auto calls = Util::JsonValue::parse(msg.toolCallsJson); calls && calls->is_array()) m["tool_calls"] = *calls;
        }
        if (!msg.images.empty()) {
            Util::JsonValue::ArrayType imgs;
            for (const auto& b64 : msg.images) imgs.emplace_back(b64);
            m["images"] = imgs;
        }
        arr.push_back(m);
    }
    return Util::JsonValue(arr);
}

std::string OllamaClient::KeepAliveString(int minutes) {
    return minutes <= 0 ? std::string("0") : std::to_string(minutes) + "m";
}

std::wstring OllamaClient::FormatStats(std::string_view finalChunkJson) {
    auto parsed = Util::JsonValue::parse(finalChunkJson);
    if (!parsed || !parsed->is_object()) return {};
    long long count = (*parsed)["eval_count"].as_int64(0);
    long long nanos = (*parsed)["eval_duration"].as_int64(0);
    if (count <= 0 || nanos <= 0) return {};
    wchar_t buf[64];
    swprintf_s(buf, L"%.1f tok/s · %lld tokens", static_cast<double>(count) / (static_cast<double>(nanos) / 1e9), count);
    return buf;
}

std::vector<OllamaModel> OllamaClient::ParseTags(std::string_view json) {
    std::vector<OllamaModel> models;
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed || !parsed->is_object() || !(*parsed)["models"].is_array()) return models;

    const auto& arr = (*parsed)["models"];
    for (size_t i = 0; i < arr.size(); ++i) {
        const auto& m = arr[i];
        OllamaModel model;
        const std::string& name = m["name"].is_string() ? m["name"].as_string() : m["model"].as_string();
        model.name = Util::ToWide(name);
        if (model.name.empty()) continue;
        model.sizeBytes = m["size"].as_int64(0);
        if (m["capabilities"].is_array()) {   // older Ollama versions don't list them: assume a chat model then
            const auto& caps = m["capabilities"];
            model.chat = false;
            for (size_t c = 0; c < caps.size(); ++c) {
                if (!caps[c].is_string()) continue;
                const std::string& cap = caps[c].as_string();
                if (cap == "thinking") model.thinking = true;
                else if (cap == "completion") model.chat = true;
                else if (cap == "tools") model.tools = true;
                else if (cap == "vision") model.vision = true;
            }
        }
        models.push_back(std::move(model));
    }
    return models;
}

// ---- State accessors ------------------------------------------------------------------------

std::wstring OllamaClient::ActiveModel() const {
    const std::wstring provider = ConfigManager::Instance().GetConfig().aiProvider;
    std::lock_guard lock(m_mutex);
    if (provider == L"claude_code") return L"Claude Code";
    if (CloudAi::Find(provider)) return m_cloudModel.empty() ? CloudAi::DisplayName(provider) : m_cloudModel;
    return m_activeModel;
}

std::vector<OllamaModel> OllamaClient::Models() const {
    std::lock_guard lock(m_mutex);
    return m_models;
}

std::wstring OllamaClient::CycleModel() {
    if (ConfigManager::Instance().GetConfig().aiProvider != L"ollama") return ActiveModel();   // cloud models are picked in Settings › AI
    std::wstring next;
    {
        std::lock_guard lock(m_mutex);
        std::vector<std::wstring> chatModels;   // embedding-only models can't answer, so Ctrl+M skips them
        for (const auto& m : m_models) {
            if (m.chat) chatModels.push_back(m.name);
        }
        if (chatModels.size() < 2) return m_activeModel;
        size_t idx = chatModels.size() - 1;     // unknown current model: start from the first one
        for (size_t i = 0; i < chatModels.size(); ++i) {
            if (chatModels[i] == m_activeModel) { idx = i; break; }
        }
        next = chatModels[(idx + 1) % chatModels.size()];
        m_activeModel = next;
    }
    ConfigManager::Instance().GetMutableConfig().ollamaModel = next;
    ConfigManager::Instance().Save();
    return next;
}

void OllamaClient::Cancel() {
    std::lock_guard lock(m_mutex);
    if (m_chatToken) m_chatToken->Cancel();
    m_busy = false;
}

void OllamaClient::CancelSide() {
    std::lock_guard lock(m_mutex);
    for (auto& w : m_sideTokens) if (auto t = w.lock()) t->Cancel();
    m_sideTokens.clear();
}

bool OllamaClient::InstalledLocally() { return !FindOllamaExe().empty(); }

bool OllamaClient::HasModelFilesOnDisk() {
    // Ollama keeps one manifest file per pulled model under <models>\manifests (OLLAMA_MODELS, else ~\.ollama\models).
    // Asked while the welcome page is drawn: looked up at most every 10 s.
    static std::mutex cacheMutex;
    static ULONGLONG checkedAt = 0;
    static bool cached = false;
    std::lock_guard lock(cacheMutex);
    if (checkedAt != 0 && GetTickCount64() - checkedAt < 10000) return cached;
    checkedAt = GetTickCount64();
    cached = false;
    wchar_t buf[MAX_PATH] = { 0 };
    std::wstring root;
    if (GetEnvironmentVariableW(L"OLLAMA_MODELS", buf, MAX_PATH) > 0) root = buf;
    else if (GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH) > 0) root = std::wstring(buf) + L"\\.ollama\\models";
    if (root.empty()) return false;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(root + L"\\manifests", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec)) return cached = true;
    }
    return false;
}

int OllamaClient::ContextSize() { return EffectiveNumCtx(ConfigManager::Instance().GetConfig().ollamaNumCtx); }

// ---- Server + model discovery ---------------------------------------------------------------

bool OllamaClient::EnsureServer(const Settings& s, Util::CancelToken& token,
                                const std::function<void(AiEvent::Kind, std::wstring)>& emit) {
    std::lock_guard serverLock(m_serverMutex); // one launcher at a time

    auto ping = [&](int timeoutMs) {
        auto r = Util::HttpGet(s.endpoint + L"/api/version", timeoutMs, &token);
        return r && r->statusCode == 200;
    };

    if (ping(1500)) return true;
    if (token.IsCancelled()) return false;

    if (!IsLocalEndpoint(s.endpoint)) {
        emit(AiEvent::Kind::Error, L"Can't reach Ollama at " + s.endpoint + L". Check that the server is running and the address in config.json (ollama_endpoint) is right.");
        return false;
    }
    if (!s.autoStart) {
        emit(AiEvent::Kind::Error, L"Ollama isn't running. Start it (or set \"ollama_autostart\": true in config.json) and try again.");
        return false;
    }

    std::wstring exe = FindOllamaExe();
    if (exe.empty()) {
        emit(AiEvent::Kind::Error, L"Ollama doesn't seem to be installed. Get it from https://ollama.com/download, then try again.");
        return false;
    }

    emit(AiEvent::Kind::Status, L"Starting Ollama");
    if (!LaunchOllamaServe(exe)) {
        emit(AiEvent::Kind::Error, L"Couldn't start Ollama (" + exe + L").");
        return false;
    }

    for (int attempt = 0; attempt < 100; ++attempt) { // ~30 s
        if (!SleepUnlessCancelled(token, 300)) return false;
        if (ping(800)) return true;
    }
    emit(AiEvent::Kind::Error, L"Ollama was started but didn't respond in time. Try again in a moment.");
    return false;
}

bool OllamaClient::RefreshModels(const Settings& s, Util::CancelToken& token) {
    auto r = Util::HttpGet(s.endpoint + L"/api/tags", 6000, &token);
    if (!r || r->statusCode != 200) return false;
    auto models = ParseTags(r->body);
    std::lock_guard lock(m_mutex);
    m_models = std::move(models);
    m_modelsFetchedAt = GetTickCount64();
    return true;
}

// Chat reuses the installed-model list for a while instead of asking Ollama before every message.
// Opening /ai (prewarm) and any "model not found" error force a fresh look.
bool OllamaClient::ModelsFresh() const {
    std::lock_guard lock(m_mutex);
    return m_modelsFetchedAt != 0 && !m_models.empty() && GetTickCount64() - m_modelsFetchedAt < 30ull * 60 * 1000;
}

// ---- Prewarm --------------------------------------------------------------------------------

void OllamaClient::Prewarm(EventCallback onEvent, std::string toolsJson, std::wstring toolSystemPrompt) {
    if (ConfigManager::Instance().GetConfig().aiProvider == L"claude_code") {
        if (onEvent) onEvent(0, AiEvent{ AiEvent::Kind::ModelChanged, L"Claude Code" });
        return;
    }
    if (CloudAi::Settings cloud; CloudAi::CurrentSettings(cloud)) {   // nothing to start or load for a cloud model
        const std::wstring model = CloudAi::EffectiveModel(cloud);
        { std::lock_guard lock(m_mutex); if (!model.empty()) m_cloudModel = model; }
        // ...but the connection can be opened now, so the first request doesn't wait for the handshakes
        if (!cloud.baseUrl.empty()) std::thread([url = cloud.baseUrl] { Util::WarmConnection(url); }).detach();
        if (onEvent) onEvent(0, AiEvent{ AiEvent::Kind::ModelChanged, model.empty() ? cloud.provider.name : model });
        return;
    }
    Settings s;
    {
        const auto& cfg = ConfigManager::Instance().GetConfig();
        s.endpoint = cfg.ollamaEndpoint;
        s.preferredModel = cfg.ollamaModel;
        s.autoStart = cfg.ollamaAutoStart;
        s.gpuOnly = cfg.ollamaGpuOnly;
        s.numCtx = EffectiveNumCtx(cfg.ollamaNumCtx);
        s.keepAliveMinutes = cfg.ollamaKeepAliveMinutes;
        s.toolsJson = std::move(toolsJson);
        s.toolSystemPrompt = std::move(toolSystemPrompt);
    }

    auto token = std::make_shared<Util::CancelToken>();
    {
        std::lock_guard lock(m_mutex);
        if (m_prewarmToken) m_prewarmToken->Cancel();
        m_prewarmToken = token;
    }
    std::thread([this, token, s, onEvent]() { RunPrewarm(token, s, onEvent); }).detach();
}

void OllamaClient::RunPrewarm(std::shared_ptr<Util::CancelToken> token, Settings s, EventCallback onEvent) {
    auto emit = [&](AiEvent::Kind k, std::wstring text) {
        if (!token->IsCancelled() && onEvent) onEvent(0, AiEvent{ k, std::move(text) });
    };

    // Prewarming is best-effort: stay quiet on failure, the real request reports errors.
    auto quiet = [&](AiEvent::Kind k, std::wstring text) {
        if (k != AiEvent::Kind::Error) emit(k, std::move(text));
    };
    if (!EnsureServer(s, *token, quiet)) return;
    if (!RefreshModels(s, *token)) return;

    std::wstring model;
    {
        std::lock_guard lock(m_mutex);
        model = PickModel(m_models, s.preferredModel, m_activeModel);
        if (!model.empty()) m_activeModel = model;
    }
    if (model.empty()) return;

    emit(AiEvent::Kind::ModelChanged, model);
    emit(AiEvent::Kind::Status, L"Loading " + DisplayName(model));

    Util::JsonValue req(Util::JsonValue::ObjectType{});
    req["model"] = Util::ToUtf8(model);
    req["keep_alive"] = KeepAliveString(s.keepAliveMinutes);
    req["stream"] = false;
    req["options"] = BuildOptions(s.gpuOnly, s.numCtx, 0.4, 0);
    Util::HttpPostStream(s.endpoint + L"/api/generate", req.serialize(false),
                         [](std::string_view) { return true; }, token.get(), 5000, 180000);

    // Tool mode: read the fixed system prompt and tool list once (~2-3k tokens, a couple of seconds) so the first
    // real question finds them in Ollama's prompt cache instead of paying for them
    bool supportsTools = false, thinks = false;
    {
        std::lock_guard lock(m_mutex);
        for (const auto& m : m_models) {
            if (m.name == model) { supportsTools = m.tools; thinks = m.thinking; }
        }
    }
    if (supportsTools && !s.toolsJson.empty() && !token->IsCancelled()) {
        if (auto tools = Util::JsonValue::parse(s.toolsJson); tools && tools->is_array()) {
            ChatMessage hello;
            hello.role = L"user";
            hello.content = L"hi";
            Util::JsonValue chat(Util::JsonValue::ObjectType{});
            chat["model"] = Util::ToUtf8(model);
            chat["keep_alive"] = KeepAliveString(s.keepAliveMinutes);
            chat["stream"] = false;
            if (thinks) chat["think"] = false;   // the same flag the real requests send, or the cache wouldn't match
            chat["tools"] = *tools;
            chat["messages"] = BuildMessages(s.toolSystemPrompt, { hello });
            chat["options"] = BuildOptions(s.gpuOnly, s.numCtx, 0.4, 1);
            Util::HttpPostStream(s.endpoint + L"/api/chat", chat.serialize(false),
                                 [](std::string_view) { return true; }, token.get(), 5000, 120000);
        }
    }

    // Tell the user if the model ended up (partly) on the CPU
    std::wstring warning;
    if (auto ps = Util::HttpGet(s.endpoint + L"/api/ps", 3000, token.get()); ps && ps->statusCode == 200) {
        if (auto parsed = Util::JsonValue::parse(ps->body); parsed && (*parsed)["models"].is_array()) {
            const auto& arr = (*parsed)["models"];
            for (size_t i = 0; i < arr.size(); ++i) {
                if (Util::ToWide(arr[i]["name"].as_string()) != model) continue;
                double total = static_cast<double>(arr[i]["size"].as_int64(0));
                double vram = static_cast<double>(arr[i]["size_vram"].as_int64(0));
                if (total > 0 && vram < total * 0.9) {
                    warning = L"⚠ " + DisplayName(model) + L" is running on the CPU (not enough GPU memory) — answers will be slow";
                }
            }
        }
    }
    emit(AiEvent::Kind::Status, warning);
}

// ---- Chat -----------------------------------------------------------------------------------

uint64_t OllamaClient::Chat(const std::vector<ChatMessage>& historyIn, EventCallback onEvent, ChatOptions options) {
    // Side questions and their answers are shown in the chat but belong to no request but their own
    std::vector<ChatMessage> history;
    history.reserve(historyIn.size());
    for (const auto& m : historyIn) if (!m.side || options.lane == ChatOptions::Lane::Side) history.push_back(m);
    for (auto& m : history) m.side = false;
    // Who answers: the chosen AI, the helper AI for a helper job when one is set, or the provider this request names
    std::wstring provider;
    std::wstring chosenProvider;
    {
        const auto& cfg = ConfigManager::Instance().GetConfig();
        chosenProvider = cfg.aiProvider;
        provider = cfg.aiProvider;
        if (!options.provider.empty()) {
            provider = options.provider;
        } else if (options.helperAi) {
            const auto [helperProvider, helperModel] = SplitHelper(cfg.aiHelper);
            if (!helperProvider.empty()) provider = helperProvider;
            if (options.model.empty() && !helperModel.empty()) options.model = helperModel;
        }
    }
    const bool helperJob = !options.systemPrompt.empty();
    Settings s;
    {
        const auto& cfg = ConfigManager::Instance().GetConfig();
        s.endpoint = cfg.ollamaEndpoint;
        s.preferredModel = cfg.ollamaModel;
        s.autoStart = cfg.ollamaAutoStart;
        s.think = cfg.ollamaThink;
        s.actions = cfg.enableAiActions && options.taskMode && options.systemPrompt.empty();
        s.toolsAllowed = cfg.enableAiActions;
        s.gpuOnly = cfg.ollamaGpuOnly;
        s.numCtx = EffectiveNumCtx(cfg.ollamaNumCtx);
        s.keepAliveMinutes = cfg.ollamaKeepAliveMinutes;
        if (!options.model.empty()) s.preferredModel = options.model;
        // Settings > AI > Personal / Answers: for the chat, not the writing tools (they set their own prompt)
        if (options.systemPrompt.empty()) {
            if (options.temperature < 0) options.temperature = Ai::CreativityTemperature(cfg.aiCreativity);
            options.personal = Ai::PersonalPrompt();
        }
    }

    const bool side = options.lane == ChatOptions::Lane::Side;
    auto token = side && options.cancel ? options.cancel : std::make_shared<Util::CancelToken>();
    uint64_t id;
    {
        std::lock_guard lock(m_mutex);
        if (side) {
            m_sideTokens.erase(std::remove_if(m_sideTokens.begin(), m_sideTokens.end(), [](const auto& w) { return w.expired(); }), m_sideTokens.end());
            m_sideTokens.push_back(token);
        } else {
            if (m_chatToken) m_chatToken->Cancel();
            m_chatToken = token;
            m_busy = true;
        }
        id = ++m_nextId;
    }

    // When the AI that should answer can't, the request says why (never a quiet switch to another AI)
    auto fail = [&](std::wstring text) {
        std::thread([this, id, token, onEvent, text = std::move(text)]() {
            if (!token->IsCancelled() && onEvent) onEvent(id, AiEvent{ AiEvent::Kind::Error, text });
            std::lock_guard lock(m_mutex);
            if (m_chatToken == token) m_busy = false;
        }).detach();
        return id;
    };

    // Claude Code: the user's own agent app, run hidden: the chat with Wincast's tools only, a helper job with none
    if (provider == L"claude_code") {
        if (!s.toolsAllowed || helperJob) options.toolsJson.clear();
        std::thread([this, id, token, history, options = std::move(options), onEvent, helperJob]() {
            RoundLog::Round round = StartRound(L"claude_code", options, history);
            RoundWatch watch;
            const auto start = std::chrono::steady_clock::now();
            auto emit = [&](AiEvent::Kind k, std::wstring text) {
                AiEvent ev{ k, std::move(text) };
                watch.See(ev);
                if (!token->IsCancelled() && onEvent) onEvent(id, ev);
            };
            if (helperJob) ClaudeCodeBridge::RunHelper(history, options, *token, emit);
            else ClaudeCodeBridge::RunChat(history, options, static_cast<HWND>(options.originWindow), *token, emit);
            watch.Finish(round, token->IsCancelled(), start);
            RoundLog::Append(round);
            std::lock_guard lock(m_mutex);
            if (m_chatToken == token) m_busy = false;
        }).detach();
        return id;
    }

    // A cloud provider (OpenAI, Anthropic, Gemini, OpenRouter, a custom server): same events, same tools
    if (provider != L"ollama") {
        CloudAi::Settings cloud;
        if (!CloudAi::Find(provider)) return fail(L"Wincast doesn't know the AI “" + provider + L"”. Pick one in Settings › AI.");
        if (provider == chosenProvider ? !CloudAi::CurrentSettings(cloud) : !CloudAi::SettingsFor(provider, cloud))
            return fail(L"No " + CloudAi::DisplayName(provider) + L" key: add it in Settings › AI, or pick another helper AI there.");
        if (!s.toolsAllowed) options.toolsJson.clear();
        if (!options.model.empty()) cloud.model = options.model;
        std::thread([this, id, token, history, cloud, options = std::move(options), onEvent]() {
            RoundLog::Round round = StartRound(cloud.provider.id, options, history);
            round.model = CloudAi::EffectiveModel(cloud);
            RoundWatch watch;
            const auto start = std::chrono::steady_clock::now();
            auto emit = [&](AiEvent::Kind k, std::wstring text) {
                if (k == AiEvent::Kind::ModelChanged) { std::lock_guard lock(m_mutex); m_cloudModel = text; }
                AiEvent ev{ k, std::move(text) };
                watch.See(ev);
                if (!token->IsCancelled() && onEvent) onEvent(id, ev);
            };
            CloudAi::RunChat(cloud, history, options, *token, emit, &round);
            if (!watch.model.empty()) round.model = watch.model;   // the model that actually answered (free routing, stand-ins)
            watch.Finish(round, token->IsCancelled(), start);
            RoundLog::Append(round);
            std::lock_guard lock(m_mutex);
            if (m_chatToken == token) m_busy = false;
        }).detach();
        return id;
    }

    std::thread([this, id, token, history, s, options = std::move(options), onEvent]() {
        RoundLog::Round round = StartRound(L"ollama", options, history);
        RoundWatch watch;
        const auto start = std::chrono::steady_clock::now();
        RunChat(id, token, history, s, options, [&](uint64_t rid, const AiEvent& ev) {
            watch.See(ev);
            if (onEvent) onEvent(rid, ev);
        }, &round);
        watch.Finish(round, token->IsCancelled(), start);
        RoundLog::Append(round);
        std::lock_guard lock(m_mutex);
        if (m_chatToken == token) m_busy = false;
    }).detach();
    return id;
}

std::wstring OllamaClient::Ask(const std::wstring& systemPrompt, const std::wstring& question, ChatOptions options, std::wstring& error,
                               int timeoutMs) {
    struct State {
        std::mutex m;
        std::condition_variable cv;
        std::wstring text, failure;
        bool done = false, ok = false;
    };
    auto st = std::make_shared<State>();
    ChatMessage q;
    q.role = L"user";
    q.content = question;
    options.systemPrompt = systemPrompt;
    options.taskMode = false;
    options.toolsJson.clear();
    options.lane = ChatOptions::Lane::Side;
    if (options.maxTokens == 0) options.maxTokens = 900;
    if (!options.cancel) options.cancel = std::make_shared<Util::CancelToken>();
    const auto cancel = options.cancel;
    Chat({ q }, [st](uint64_t, const AiEvent& ev) {
        std::lock_guard lock(st->m);
        if (ev.kind == AiEvent::Kind::Token) st->text += ev.text;
        else if (ev.kind == AiEvent::Kind::Done || ev.kind == AiEvent::Kind::Error) {
            st->ok = ev.kind == AiEvent::Kind::Done;
            if (!st->ok) st->failure = ev.text;
            st->done = true;
            st->cv.notify_all();
        }
    }, std::move(options));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1000));
    std::unique_lock lock(st->m);
    while (!st->done) {
        if (cancel->IsCancelled()) { error = L"Stopped."; return {}; }
        if (std::chrono::steady_clock::now() >= deadline) {
            cancel->Cancel();   // ends the request (and Claude Code's process) instead of leaving it running
            error = L"No answer in time.";
            return {};
        }
        st->cv.wait_for(lock, std::chrono::milliseconds(100));
    }
    if (!st->ok) { error = st->failure.empty() ? L"No answer." : st->failure; return {}; }
    std::wstring text = Util::TrimW(Ai::StripThinking(st->text));
    if (text.empty()) error = L"An empty answer.";
    return text;
}

std::pair<std::wstring, std::wstring> SplitHelper(const std::wstring& valueIn) {
    const std::wstring value = Util::TrimW(valueIn);
    const size_t colon = value.find(L':');
    if (colon == std::wstring::npos) return { Util::ToLowerW(value), std::wstring() };
    return { Util::ToLowerW(Util::TrimW(value.substr(0, colon))), Util::TrimW(value.substr(colon + 1)) };
}

bool SeparateHelper(const std::wstring& helper, const std::wstring& chatProvider, const std::wstring& chatModel) {
    const auto [provider, model] = SplitHelper(helper);
    if (provider.empty()) return false;
    if (provider != chatProvider) return true;
    return !model.empty() && Util::ToLowerW(model) != Util::ToLowerW(chatModel);
}

std::vector<std::pair<std::wstring, std::wstring>> OllamaClient::HelperChoices() {
    std::vector<std::pair<std::wstring, std::wstring>> out = { { L"", L"Same as chat" } };
    if (!ClaudeCodeBridge::ExecutablePath().empty()) {
        out.push_back({ L"claude_code:haiku", L"Claude Code · Haiku" });
        out.push_back({ L"claude_code:sonnet", L"Claude Code · Sonnet" });
    }
    for (const auto& p : CloudAi::Providers()) {
        CloudAi::Settings s;
        if (CloudAi::SettingsFor(p.id, s)) out.push_back({ p.id, p.name });
    }
    for (const auto& m : Instance().Models())
        if (m.chat) out.push_back({ L"ollama:" + m.name, L"Ollama · " + DisplayName(m.name) });
    // what's saved stays choosable even when it can't answer right now (no key yet, Ollama not started)
    const std::wstring current = ConfigManager::Instance().GetConfig().aiHelper;
    if (!current.empty() && std::none_of(out.begin(), out.end(), [&](const auto& o) { return o.first == current; }))
        out.push_back({ current, current });
    return out;
}

std::wstring OllamaClient::HelperName() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    const auto [provider, model] = SplitHelper(cfg.aiHelper);
    return CloudAi::DisplayName(provider.empty() ? cfg.aiProvider : provider);
}

void OllamaClient::RunChat(uint64_t id, std::shared_ptr<Util::CancelToken> token, std::vector<ChatMessage> history,
                           Settings s, ChatOptions opts, EventCallback onEvent, RoundLog::Round* round) {
    auto emit = [&](AiEvent::Kind k, std::wstring text) {
        if (!token->IsCancelled() && onEvent) onEvent(id, AiEvent{ k, std::move(text) });
    };

    // 1. Make sure the server is up (starting it when allowed)
    if (!EnsureServer(s, *token, emit)) return;

    // 2. Find an installed model
    if (!ModelsFresh() && !RefreshModels(s, *token)) {
        if (!token->IsCancelled()) emit(AiEvent::Kind::Error, L"Ollama is running but didn't list its models. Try again in a moment.");
        return;
    }

    OllamaModel chosen;
    bool fellBack = false;
    {
        std::lock_guard lock(m_mutex);
        std::wstring name = PickModel(m_models, s.preferredModel, m_activeModel, &fellBack);
        if (!name.empty()) {
            if (opts.model.empty()) m_activeModel = name;   // a one-request model doesn't become the chat's
            for (const auto& m : m_models) {
                if (m.name == name) { chosen = m; break; }
            }
        }
    }
    if (chosen.name.empty()) {
        emit(AiEvent::Kind::Error, L"No chat models are installed in Ollama yet. Open a terminal and run:  ollama pull qwen3.5:4b");
        return;
    }
    emit(AiEvent::Kind::ModelChanged, chosen.name);
    if (fellBack) {
        emit(AiEvent::Kind::Status, L"“" + s.preferredModel + L"” isn't installed — using " + DisplayName(chosen.name));
    }

    // 3. One request on the GPU at a time (a side question waits for the current step, and the other way round)
    Harness::LocalTurn turn;
    if (!Harness::TakeLocalTurn(turn, *token, [&] { emit(AiEvent::Kind::Status, L"Waiting for the other answer to finish"); })) return;

    // 4. Build the request
    Util::JsonValue req(Util::JsonValue::ObjectType{});
    req["model"] = Util::ToUtf8(chosen.name);
    req["stream"] = true;
    req["keep_alive"] = KeepAliveString(s.keepAliveMinutes);
    if (chosen.thinking) req["think"] = opts.forceNoThink ? false : s.think; // only reasoning models understand this flag

    req["options"] = BuildOptions(s.gpuOnly, s.numCtx, opts.temperature >= 0 ? opts.temperature : 0.4, opts.maxTokens);

    // Native tool calling when the model supports it: plain answers stream as text and actions come back as tool
    // calls. Other models keep the older JSON {"reply", "actions"} format.
    std::optional<Util::JsonValue> tools;
    if (s.toolsAllowed && chosen.tools && !opts.toolsJson.empty() && opts.systemPrompt.empty()) {
        tools = Util::JsonValue::parse(opts.toolsJson);
        if (tools && !tools->is_array()) tools.reset();
    }
    const bool toolMode = tools.has_value();
    if (toolMode) {
        s.actions = false;
        req["tools"] = *tools;
    }
    if (s.actions) req["format"] = Ai::BuildReplySchema(); // {"reply": ..., "actions": [...]}

    std::wstring systemPrompt = (toolMode && !opts.toolSystemPrompt.empty() ? opts.toolSystemPrompt
                              : opts.systemPrompt.empty() ? Ai::BuildSystemPrompt(s.actions) : opts.systemPrompt) + opts.personal + opts.extraSystem;
    if (opts.finalRound) systemPrompt += L"\n- This is the task's last step: don't call any tools now. Answer with what you found and what is left to do.";
    {
        // Keep the instructions plus the newest messages inside the context window. Wincast's estimate errs high; once
        // Ollama has said what a prompt really cost, the budget uses that ratio (still with room to spare).
        const double ratio = Harness::TokenRatio(chosen.name);
        const size_t reserve = 600; // room for the answer
        const size_t fixedEst = EstimateTokens(systemPrompt) + (toolMode ? opts.toolsJson.size() / 3 : 0);
        const size_t usable = static_cast<size_t>(static_cast<double>(s.numCtx - static_cast<int>(reserve)) / ratio);
        const size_t budget = usable > fixedEst + 256 ? usable - fixedEst : 256;
        // A local model reads a long listing badly even when it fits (the 12B lost the request beside a 400-line folder
        // listing in a 16K window): one result never takes more than about 1.5K tokens. Project tools keep theirs (code
        // needs the exact lines and has its own limits). Deterministic, so the prompt cache still matches.
        constexpr size_t kLocalResultCap = 6000;
        std::wstring request;
        for (auto it = history.rbegin(); it != history.rend() && request.empty(); ++it)
            if (it->role == L"user" && !it->hidden) request = it->content;
        for (auto& m : history) {
            if (m.role != L"tool" || Harness::PackOf(m.toolName) == Harness::kCode) continue;
            std::wstring& text = m.modelText.empty() ? m.content : m.modelText;
            if (text.size() > kLocalResultCap) text = Harness::DigestResult(text, kLocalResultCap, request, SaveFullResult(text));
        }
        int dropped = 0;
        history = TrimHistory(history, budget, true, &dropped);
        if (dropped > 0) systemPrompt += L"\n- Older messages of this chat were left out to fit your memory; if the user refers to them, say so.";
    }
    req["messages"] = BuildMessages(systemPrompt, history);
    if (round) {
        round->model = chosen.name;
        round->numCtx = s.numCtx;
        if (!toolMode) { round->kind = opts.systemPrompt.empty() ? "chat" : "text"; round->toolsOffered = 0; round->toolsBytes = 0; }
        round->systemTokens = EstimateTokens(systemPrompt);
        round->messagesSent = static_cast<int>(history.size());
        std::wstring toolText;
        size_t messages = 0;
        for (const auto& m : history) {
            messages += EstimateTokens(m.modelText.empty() ? m.content + m.context : m.modelText) + 4 + m.toolCallsJson.size() / 3;
            if (m.role == L"tool") toolText += m.modelText.empty() ? m.content : m.modelText;
        }
        round->toolResultsCut = RoundLog::CountCutResults(toolText);
        round->estPromptTokens = round->systemTokens + round->toolsBytes / 3 + messages;
        for (const auto& m : history) {
            round->pictures += static_cast<int>(m.images.size());
            for (const auto& img : m.images) round->pictureBytes += img.size();
        }
    }

    emit(AiEvent::Kind::Status, L"Loading " + DisplayName(chosen.name));

    // 4. Stream the answer
    std::string lineBuffer;
    bool gotContent = false;
    bool gotAnything = false;
    bool finished = false;
    bool failed = false;
    std::string doneReason;     // "length": the answer reached the length limit (cut off)
    std::string rawReply;       // structured mode: the JSON text accumulated so far
    size_t emittedLength = 0;   // how much of the decoded reply was already sent to the UI
    Util::JsonValue::ArrayType toolCalls; // tool mode: every call the model made in this answer
    const ULONGLONG sentAt = GetTickCount64();
    auto noteOutput = [&](bool call) {   // the round log's timings: the first thing back, the first tool call
        if (!round) return;
        const double secs = static_cast<double>(GetTickCount64() - sentAt) / 1000.0;
        if (round->firstOutputSeconds < 0) round->firstOutputSeconds = secs;
        if (call && round->toolCallSeconds < 0) round->toolCallSeconds = secs;
    };

    auto handleLine = [&](const std::string& line) -> bool {
        auto parsed = Util::JsonValue::parse(line);
        if (!parsed || !parsed->is_object()) return true;

        if (parsed->contains("error")) {
            emit(AiEvent::Kind::Error, PlainError(Util::ToWide((*parsed)["error"].as_string())));
            failed = true;
            return false;
        }

        if ((*parsed)["message"].is_object()) {
            const auto& message = (*parsed)["message"];
            if (message["thinking"].is_string() && !message["thinking"].as_string().empty()) {
                gotAnything = true;
                noteOutput(false);
                emit(AiEvent::Kind::Thinking, Util::ToWide(message["thinking"].as_string()));
            }
            if (message["tool_calls"].is_array()) {   // usually one chunk with every call, but don't rely on it
                for (size_t i = 0; i < message["tool_calls"].size(); ++i) toolCalls.push_back(message["tool_calls"][i]);
                gotAnything = true;
                noteOutput(true);
            }
            if (message["content"].is_string() && !message["content"].as_string().empty()) {
                gotAnything = true;
                noteOutput(false);
                if (s.actions) {
                    // Structured mode: stream only the decoded "reply" text, not the raw JSON
                    rawReply += message["content"].as_string();
                    std::wstring decoded = Ai::ExtractReplyText(rawReply);
                    if (decoded.size() > emittedLength) {
                        emit(AiEvent::Kind::Token, decoded.substr(emittedLength));
                        emittedLength = decoded.size();
                        gotContent = true;
                    }
                } else {
                    gotContent = true;
                    emit(AiEvent::Kind::Token, Util::ToWide(message["content"].as_string()));
                }
            }
        }
        if ((*parsed)["done"].as_bool(false)) {
            finished = true;
            doneReason = (*parsed)["done_reason"].as_string();
            if (round) {   // Ollama's own counts: prompt tokens it processed (cached ones excluded), answer tokens, load time
                round->promptEvalTokens = (*parsed)["prompt_eval_count"].as_int64(-1);
                Harness::NoteMeasured(chosen.name, round->estPromptTokens, round->promptEvalTokens);
                round->outputTokens = (*parsed)["eval_count"].as_int64(-1);
                if (const long long load = (*parsed)["load_duration"].as_int64(-1); load >= 0) round->loadSeconds = static_cast<double>(load) / 1e9;
            }
            if (std::wstring stats = FormatStats(line); !stats.empty()) emit(AiEvent::Kind::Stats, std::move(stats));
            return false;
        }
        return true;
    };

    std::string payload = req.serialize(false);
    if (round) round->bytesSent = payload.size();
    auto result = Util::HttpPostStream(
        s.endpoint + L"/api/chat", std::move(payload),
        [&](std::string_view chunk) -> bool {
            lineBuffer.append(chunk);
            size_t nl;
            while ((nl = lineBuffer.find('\n')) != std::string::npos) {
                std::string line = lineBuffer.substr(0, nl);
                lineBuffer.erase(0, nl + 1);
                if (!handleLine(line)) return false;
            }
            return !token->IsCancelled();
        },
        token.get(), 5000, 300000);
    if (round) round->reused = result.reused;

    if (token->IsCancelled() || failed) return;

    if (!finished && !lineBuffer.empty()) handleLine(lineBuffer); // last line without trailing newline

    if (s.actions && !rawReply.empty() && result.ok()) {
        // Hand the model's tasks to the UI as ACTION lines; fall back to the raw text if it ignored the format.
        auto actionLines = Ai::ActionLinesFromJson(rawReply);
        if (emittedLength == 0 && actionLines.empty()) {
            emit(AiEvent::Kind::Token, Util::ToWide(rawReply));
            gotContent = true;
        }
        for (const auto& line : actionLines) {
            emit(AiEvent::Kind::Token, L"\n" + line);
            gotContent = true;
        }
    }
    if (!toolCalls.empty() && result.ok() && !finished) {
        // The stream ended before Ollama said it was done: the steps may be incomplete, so none of them run
        emit(AiEvent::Kind::Error, L"The answer was cut off before it finished, so none of its steps were run. Try again.");
        return;
    }
    if (!toolCalls.empty() && result.ok()) {
        emit(AiEvent::Kind::ToolCalls, Util::ToWide(Util::JsonValue(toolCalls).serialize(false)));
        gotContent = true;
    }

    if (!result.transportOk) {
        emit(AiEvent::Kind::Error, L"Lost the connection to Ollama at " + s.endpoint + L".");
    } else if (!result.ok()) {
        std::wstring detail = ErrorFromBody(result.errorBody);
        if (result.statusCode == 404) {
            { std::lock_guard lock(m_mutex); m_modelsFetchedAt = 0; } // the model list is out of date
            detail = L"Model “" + chosen.name + L"” isn't available (" + detail + L"). Run:  ollama pull " + chosen.name;
        } else if (detail.empty()) {
            detail = L"Ollama returned HTTP " + std::to_wstring(result.statusCode) + L".";
        }
        emit(AiEvent::Kind::Error, detail);
    } else if (!gotAnything && !finished) {
        emit(AiEvent::Kind::Error, L"Ollama closed the connection without answering.");
    } else if (!gotContent) {
        emit(AiEvent::Kind::Error, L"The model only produced reasoning and no answer. Try again, or switch model with Ctrl+M.");
    } else {
        emit(AiEvent::Kind::Done, doneReason == "length" || !finished ? L"length" : L"");   // "length": cut off
    }
}

} // namespace Wincast::Engine
