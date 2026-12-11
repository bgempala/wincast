#pragma once

#include "engine/OllamaClient.h"
#include "engine/RoundLog.h"
#include "utils/HttpUtil.h"
#include "utils/JsonUtil.h"
#include <functional>
#include <string>
#include <vector>

namespace Wincast::Engine::CloudAi {

// Chat with cloud models through their HTTP APIs (no SDKs): OpenAI-compatible Chat Completions (OpenAI, OpenRouter,
// Google Gemini's OpenAI endpoint, LM Studio and other local servers) and Anthropic's Messages API. Same events and
// the same tool calling as the Ollama path, so Wincast's tools and their safety rules work unchanged.

enum class Protocol { OpenAi, Anthropic, Gemini };   // Gemini = Google's own generateContent API (search grounding, URL context)

struct Provider {
    std::wstring id;            // "openai"
    std::wstring name;          // "OpenAI"
    std::wstring baseUrl;       // "https://api.openai.com/v1"
    Protocol protocol = Protocol::OpenAi;
    std::wstring defaultModel;  // empty = the first suitable model the provider lists
    bool needsKey = true;
};

const std::vector<Provider>& Providers();
const Provider* Find(const std::wstring& id);
std::wstring DisplayName(const std::wstring& id);   // "OpenAI", "Ollama (on this PC)", "Claude Code"

struct Settings {
    Provider provider;
    std::wstring apiKey;
    std::wstring model;
    std::wstring baseUrl;       // overrides provider.baseUrl (custom servers)
};

// Settings for the configured provider (key from SecretStore). False when the provider is Ollama or Claude Code.
bool CurrentSettings(Settings& out);
// Settings for one provider whether or not it is the chat's (a planner, a web helper). False when it has no key.
bool SettingsFor(const std::wstring& providerId, Settings& out);
// Gemini through Google's own API: the base URL without "/openai"
std::wstring GeminiNativeBase(const std::wstring& openAiBase);

// A question answered by Gemini with Google Search (the web helper): a short answer and its sources, in a fresh context
// of its own. Uses one request of the Gemini key's allowance. Empty with `error` set when it can't.
struct Grounded {
    std::wstring answer;
    std::vector<std::pair<std::wstring, std::wstring>> sources;   // title, address
};
Grounded GroundedAnswer(const std::wstring& question, Util::CancelToken& token, std::wstring& error);
// A one-off answer from a provider with no tools (the planner): the whole text, or empty with `error` set
std::wstring AskOnce(const Settings& s, const std::wstring& systemPrompt, const std::wstring& question, Util::CancelToken& token, std::wstring& error);

// The model that will be used ("claude-sonnet-5-5"); empty when it will be picked from the list.
std::wstring EffectiveModel(const Settings& s);

using Emit = std::function<void(AiEvent::Kind, std::wstring)>;

// Streams one answer. Text arrives as Token events, tool calls as one ToolCalls event (a JSON array in Wincast's
// format: [{"id","type":"function","function":{"name","arguments":{...}}}]) before Done.
// `round`, when given, gets what the round log measures (bytes and pictures sent, token counts, timings).
void RunChat(const Settings& s, const std::vector<ChatMessage>& history, const ChatOptions& options,
             Util::CancelToken& token, const Emit& emit, RoundLog::Round* round = nullptr);

// Model ids the provider offers (GET /models). Empty with `error` set on failure.
std::vector<std::wstring> ListModels(const Settings& s, std::wstring& error, Util::CancelToken* token = nullptr);

// Requests sent today to a provider (counted on this PC, by the provider's own day), and its free tier's daily
// limit for the chosen model (0 = no free limit known). Settings > AI shows what is left.
void NoteRequest(const std::wstring& provider);
int RequestsToday(const std::wstring& provider);
int FreeDailyLimit(const std::wstring& provider);

// ---- Pure helpers (unit tested) ------------------------------------------------------------------------------------
Util::JsonValue BuildOpenAiBody(const std::wstring& model, const std::wstring& systemPrompt, const std::vector<ChatMessage>& history,
                                const std::string& toolsJson, double temperature, int maxTokens);
Util::JsonValue BuildAnthropicBody(const std::wstring& model, const std::wstring& systemPrompt, const std::vector<ChatMessage>& history,
                                   const std::string& toolsJson, double temperature, int maxTokens);
// Gemini's generateContent body. `grounding` adds Google Search and URL context (only without function tools).
Util::JsonValue BuildGeminiBody(const std::wstring& systemPrompt, const std::vector<ChatMessage>& history, const std::string& toolsJson,
                                double temperature, int maxTokens, bool grounding);
// A generateContent answer's text and its grounding sources (title, address)
Grounded ParseGrounded(const std::string& responseJson);
std::wstring Headers(const Settings& s);
std::wstring ErrorMessage(const Settings& s, int status, const std::string& body);
// The longest reply asked of OpenRouter (it reserves credit for it up front)
constexpr int kOpenRouterMaxTokens = 8192;
// OpenRouter's 402 "You requested up to 8192 tokens, but can only afford 1500": 1500 (0 when the body says no such thing)
int AffordableTokens(const std::string& body);
// How long a 429 asks to wait, from the body (Google's "retryDelay":"33s", "Please retry in 33.6s"), rounded up; -1 if it doesn't say
int RetryDelaySeconds(const std::string& body);
// A quota that only resets tomorrow (retrying today won't help)
bool IsDailyQuota(const std::string& body);
// Gemini models that take thinkingLevel "minimal" (the Flash-Lite ones, where it is their own default; the bigger Flash
// models refuse it with a 400), less any that refused it this session. Unit tested.
bool TakesMinimalThinking(const std::wstring& model);
// A request is a round of a task in progress when its newest message is a step's result or a hidden note (the
// screenshot, the answer check), not something the user typed. Pure, unit tested.
bool IsToolRound(const std::vector<ChatMessage>& history);
// Gemini: another Flash-Lite to carry on with when `current` used up its daily free requests (each model has its own); "" if none
std::wstring DailyStandIn(const std::wstring& current, const std::vector<std::wstring>& models);
// OpenRouter's free models that take tools, from its /models list (ids ending in ":free" whose supported_parameters has "tools")
std::vector<std::wstring> ParseFreeToolModels(const std::string& modelsJson);
// A Gemini model id that can hold a chat (not a speech, picture, video, embedding or live-audio model). Pure, unit tested.
bool IsGeminiChatModel(const std::string& id);
// The models a free request goes to, in order: [the model, then free fallbacks], never a paid one. "openrouter/free" (a random
// free model per request, some of which ignore tools) becomes the strongest listed free tool model, kept for the whole task.
// Empty for a paid model: the request is sent as it is.
std::vector<std::wstring> FreeRoute(const std::wstring& model, const std::vector<std::wstring>& freeToolModels);
std::wstring PickDefaultModel(const std::wstring& providerId, const std::vector<std::wstring>& models);

// Server-sent events of one streamed answer, fed line by line.
class StreamParser {
public:
    explicit StreamParser(Protocol protocol) : m_protocol(protocol) {}
    // Returns false when the stream reported an error (see Error()).
    bool FeedLine(const std::string& line);
    // Text / reasoning that arrived since the last call.
    std::string TakeText() { std::string t; t.swap(m_text); return t; }
    bool TakeThinking() { bool t = m_thinking; m_thinking = false; return t; }
    std::string TakeThinkingText() { std::string t; t.swap(m_thinkText); return t; }   // the reasoning words, when the provider sends them
    // The finished tool calls, Wincast format (empty array when there were none).
    std::string ToolCallsJson() const;
    bool Done() const { return m_done; }
    const std::wstring& Error() const { return m_error; }
    long long OutputTokens() const { return m_outputTokens; }
    // What the provider reports about the request (-1 = not reported): tokens read, of those taken from its cache,
    // and tokens spent thinking
    long long PromptTokens() const { return m_promptTokens; }
    long long CachedTokens() const { return m_cachedTokens; }
    long long ThinkingTokens() const { return m_thinkingTokens; }
    size_t CallCount() const { return m_calls.size(); }   // tool calls begun so far
    std::string StopReason() const { return m_stopReason; }

private:
    void Handle(const Util::JsonValue& data);
    Protocol m_protocol;
    std::string m_text;
    bool m_thinking = false;
    std::string m_thinkText;
    bool m_done = false;
    std::wstring m_error;
    long long m_outputTokens = 0;
    long long m_promptTokens = -1, m_cachedTokens = -1, m_thinkingTokens = -1;
    std::string m_stopReason;
    struct Pending { std::string id, name, args; Util::JsonValue extra; };
    std::vector<Pending> m_calls;             // OpenAI: by "index"; Anthropic: by content block
    std::vector<int> m_blockToCall;           // Anthropic: content block index -> m_calls index (-1 = text)
};

} // namespace Wincast::Engine::CloudAi
