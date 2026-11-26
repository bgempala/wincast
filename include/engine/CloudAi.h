#pragma once

#include "engine/OllamaClient.h"
#include "utils/HttpUtil.h"
#include "utils/JsonUtil.h"
#include <functional>
#include <string>
#include <vector>

namespace Wincast::Engine::CloudAi {

// Chat with cloud models through their HTTP APIs (no SDKs): OpenAI-compatible Chat Completions (OpenAI, OpenRouter,
// Google Gemini's OpenAI endpoint, LM Studio and other local servers) and Anthropic's Messages API. Same events and
// the same tool calling as the Ollama path, so Wincast's tools and their safety rules work unchanged.

enum class Protocol { OpenAi, Anthropic };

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

// The model that will be used ("claude-sonnet-5-5"); empty when it will be picked from the list.
std::wstring EffectiveModel(const Settings& s);

using Emit = std::function<void(AiEvent::Kind, std::wstring)>;

// Streams one answer. Text arrives as Token events, tool calls as one ToolCalls event (a JSON array in Wincast's
// format: [{"id","type":"function","function":{"name","arguments":{...}}}]) before Done.
void RunChat(const Settings& s, const std::vector<ChatMessage>& history, const ChatOptions& options,
             Util::CancelToken& token, const Emit& emit);

// Model ids the provider offers (GET /models). Empty with `error` set on failure.
std::vector<std::wstring> ListModels(const Settings& s, std::wstring& error, Util::CancelToken* token = nullptr);

// ---- Pure helpers (unit tested) ------------------------------------------------------------------------------------
Util::JsonValue BuildOpenAiBody(const std::wstring& model, const std::wstring& systemPrompt, const std::vector<ChatMessage>& history,
                                const std::string& toolsJson, double temperature, int maxTokens);
Util::JsonValue BuildAnthropicBody(const std::wstring& model, const std::wstring& systemPrompt, const std::vector<ChatMessage>& history,
                                   const std::string& toolsJson, double temperature, int maxTokens);
std::wstring Headers(const Settings& s);
std::wstring ErrorMessage(const Settings& s, int status, const std::string& body);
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
    // The finished tool calls, Wincast format (empty array when there were none).
    std::string ToolCallsJson() const;
    bool Done() const { return m_done; }
    const std::wstring& Error() const { return m_error; }
    long long OutputTokens() const { return m_outputTokens; }
    std::string StopReason() const { return m_stopReason; }

private:
    void Handle(const Util::JsonValue& data);
    Protocol m_protocol;
    std::string m_text;
    bool m_thinking = false;
    bool m_done = false;
    std::wstring m_error;
    long long m_outputTokens = 0;
    std::string m_stopReason;
    struct Pending { std::string id, name, args; Util::JsonValue extra; };
    std::vector<Pending> m_calls;             // OpenAI: by "index"; Anthropic: by content block
    std::vector<int> m_blockToCall;           // Anthropic: content block index -> m_calls index (-1 = text)
};

} // namespace Wincast::Engine::CloudAi
