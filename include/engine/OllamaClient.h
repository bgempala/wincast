#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "utils/HttpUtil.h"
#include "utils/JsonUtil.h"

namespace Wincast::Engine {

namespace RoundLog { struct Round; }

// An actionLog line starting with this is the detail of the step above it (a diff, command output), drawn as a block
constexpr wchar_t kStepDetailMark = L'\x1D';
// How a hidden summary of the chat begins (MainWindow writes it, TrimHistory always keeps it)
constexpr const wchar_t* kChatSummaryMark = L"(Summary of this chat so far";

struct ChatMessage {
    std::wstring role;      // "user", "assistant", "system"
    std::wstring content;   // What the chat view shows
    std::wstring context;   // Extra text sent to the model only (e.g. clipboard contents)

    // UI-only state for assistant messages
    bool isError = false;
    bool answer = false;                   // Writing tools: a reply about the text (an explanation, an answer), not a version to paste
    std::wstring stats;                    // "12.4 tok/s · 87 tokens" once the answer is complete
    std::vector<std::pair<int, std::wstring>> diff;  // Writing tools: word-level changes (0 same, 1 added, 2 removed); empty = plain text
    std::wstring modelText;                // When set, this exact text is sent to the model instead of content + context
    bool isAction = false;                 // Reply is (still) an action block: show "Working..." instead
    bool hidden = false;                   // Internal message (e.g. what the AI saw on screen): sent to the model, never drawn
    bool outside = false;                  // Carries text the user didn't write (clipboard, a file, the screen, a page title)
    std::vector<std::wstring> actionLog;   // "✓ Opened Chrome" style lines
    std::wstring thinking;                 // the model's reasoning, shown folded under "Thinking" (never sent back to it)

    // Native tool calling (models with the "tools" capability)
    std::string toolCallsJson;             // assistant: the tool calls the model made, as Ollama returned them (a JSON array)
    std::wstring toolName;                 // role "tool": which tool this result belongs to
    std::vector<std::string> images;       // base64 JPEG/PNG pictures for vision models (a screenshot)
    bool side = false;                     // a side question (/btw) and its answer: shown, never sent with the main task
    std::wstring provider;                 // assistant: who answered ("ollama", "gemini"...), to notice a chat moving to a local model
};

struct OllamaModel {
    std::wstring name;
    bool thinking = false;      // Reasoning model (emits a separate "thinking" stream)
    long long sizeBytes = 0;
    bool chat = true;           // Can hold a conversation (false for embedding-only models such as nomic-embed-text)
    bool tools = false;         // Understands Ollama's native tool calling
    bool vision = false;        // Accepts pictures
};

struct AiEvent {
    enum class Kind {
        Status,        // "Starting Ollama...", "Loading model..."
        Token,         // Piece of the answer
        Thinking,      // Piece of hidden reasoning (not shown, only signals progress)
        Error,         // Fatal problem; the request is over
        Done,          // Answer finished
        ModelChanged,  // text = model that will be / is being used
        Stats,         // text = "12.4 tok/s · 87 tokens", sent just before Done
        ToolCalls,     // text = the tool calls of this answer (JSON array, UTF-16), sent just before Done
        Step           // text = a step an external agent took ("• open_app WhatsApp", "✓ Opened WhatsApp"): shown in the step log
    };
    Kind kind = Kind::Status;
    std::wstring text;
};

// Per-request knobs. The defaults are the normal AI chat.
struct ChatOptions {
    bool taskMode = true;               // false: plain chat (short prompt, no JSON action format)
    std::wstring systemPrompt;          // non-empty: used instead of the built-in assistant prompt (text tools)
    double temperature = -1.0;          // < 0: default
    bool forceNoThink = false;          // text tools never want a reasoning detour
    int maxTokens = 0;                  // 0: model default
    std::wstring model;                 // non-empty: this model for this request only (Settings > Writing tools > Model)
    std::wstring personal;              // filled by Chat: About you, memory and answer length, added to the system prompt

    // Native tool calling: used instead of the JSON action format when the model supports tools. When it doesn't,
    // the request falls back to taskMode above.
    std::string toolsJson;              // JSON array of {"type":"function","function":{...}} definitions
    std::wstring toolSystemPrompt;      // system prompt for tool mode
    void* originWindow = nullptr;       // HWND the user was in (Claude Code: passed on to Wincast's tool server)

    // Main: the chat's request (a new one replaces the one before). Side: a side question, a planner or a web helper:
    // runs beside the main request (on the GPU it waits its turn), never cancels it, and Cancel() leaves it alone.
    enum class Lane { Main, Side };
    Lane lane = Lane::Main;
    bool finalRound = false;            // the task's last allowed round: the model is told to answer now, without tools
    std::wstring extraSystem;           // added to the end of the system prompt for this request (planner, last round)
};

class OllamaClient {
public:
    using EventCallback = std::function<void(uint64_t requestId, const AiEvent& event)>;

    static OllamaClient& Instance();

    // Starts Ollama if needed, picks an installed model and streams the reply.
    // Returns the request id attached to every event of this request.
    uint64_t Chat(const std::vector<ChatMessage>& history, EventCallback onEvent, ChatOptions options = {});

    // Starts Ollama and loads the model in the background so the first answer is quick. With tools it also has the
    // model read the tool-mode system prompt and tool list once, so later requests reuse them from Ollama's cache.
    // Events carry requestId 0.
    void Prewarm(EventCallback onEvent, std::string toolsJson = {}, std::wstring toolSystemPrompt = {});

    void Cancel();         // the main request
    void CancelSide();     // side questions, planners and helpers
    bool IsBusy() const { return m_busy; }
    // The local context size every request uses (num_ctx): the configured one, at least 16K with connectors or projects
    static int ContextSize();

    std::wstring ActiveModel() const;
    std::vector<OllamaModel> Models() const;

    // Switches to the next installed model (and remembers it in the config). Returns its name.
    std::wstring CycleModel();

    // ---- Pure helpers (unit tested) ----------------------------------------------------------
    // Chooses which installed model to use. `preferred` is the configured name (may be empty or
    // lack a tag), `current` the model used so far this session. Models that can't chat are never picked.
    static std::wstring PickModel(const std::vector<OllamaModel>& installed,
                                  const std::wstring& preferred,
                                  const std::wstring& current,
                                  bool* usedFallback = nullptr);
    static bool ModelMatches(const std::wstring& installedName, const std::wstring& wanted);
    static std::wstring ErrorFromBody(std::string_view body);
    // "someuser/Gemma-4-Very-Long-Custom-Model-Name:e2b" -> "Gemma-4-Very-Long-Cust…:e2b"
    static std::wstring DisplayName(const std::wstring& model, size_t maxChars = 30);
    static bool IsLocalEndpoint(const std::wstring& endpoint);
    static std::vector<OllamaModel> ParseTags(std::string_view json);
    // The "messages" array of a chat request: system prompt first, then the history with tool calls, tool results
    // (role "tool" + tool_name) and pictures in Ollama's format.
    static Util::JsonValue BuildMessages(const std::wstring& systemPrompt, const std::vector<ChatMessage>& history);

    // Rough token count (the model's tokenizer isn't available): errs on the high side.
    static size_t EstimateTokens(const std::wstring& text);
    // Fits the conversation into `budgetTokens`. The task in progress (from the newest message the user typed) is kept;
    // first older tool output is hidden, then this task's long results are shortened to their start, end and the lines
    // that stand out (full text saved to a file when `saveFull`), then older turns drop out, whole, from the oldest.
    // The newest message always stays, and the result never starts with an assistant reply. `dropped` = messages left out.
    static std::vector<ChatMessage> TrimHistory(const std::vector<ChatMessage>& history, size_t budgetTokens,
                                                bool saveFull = false, int* dropped = nullptr);
    // Ollama's keep_alive value for N minutes ("3m"; 0 unloads the model right after the answer).
    static std::string KeepAliveString(int minutes);
    // "12.4 tok/s · 87 tokens" from the last streamed chunk (empty when it has no timing data).
    static std::wstring FormatStats(std::string_view finalChunkJson);

private:
    OllamaClient() = default;
    ~OllamaClient() = default;

    struct Settings;
    struct Session;
    void RunChat(uint64_t id, std::shared_ptr<Util::CancelToken> token, std::vector<ChatMessage> history,
                 Settings settings, ChatOptions options, EventCallback onEvent, RoundLog::Round* round = nullptr);
    bool ModelsFresh() const;
    void RunPrewarm(std::shared_ptr<Util::CancelToken> token, Settings settings, EventCallback onEvent);

    bool EnsureServer(const Settings& s, Util::CancelToken& token, const std::function<void(AiEvent::Kind, std::wstring)>& emit);
    bool RefreshModels(const Settings& s, Util::CancelToken& token);

    mutable std::mutex m_mutex;
    std::mutex m_serverMutex;
    std::vector<OllamaModel> m_models;
    unsigned long long m_modelsFetchedAt = 0;   // GetTickCount64() of the last /api/tags; 0 = stale
    std::wstring m_activeModel;
    std::wstring m_cloudModel;                  // the model a cloud provider answered with last
    std::shared_ptr<Util::CancelToken> m_chatToken;
    std::shared_ptr<Util::CancelToken> m_prewarmToken;
    std::vector<std::weak_ptr<Util::CancelToken>> m_sideTokens;
    uint64_t m_nextId = 0;
    std::atomic<bool> m_busy{false};
};

} // namespace Wincast::Engine
