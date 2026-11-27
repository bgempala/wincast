#pragma once

#include <string>
#include <vector>

#include "Types.h"

namespace Wincast { struct AppConfig; }

// "Send feedback" and crash reports: builds the report the user previews, sends it to Wincast's feedback endpoint
// (a Cloudflare Worker that files it into the developer's private issue tracker; contract in feedback/README.md)
// and keeps it in an outbox when the PC is offline. Nothing is ever sent without the user pressing Send.
namespace Wincast::Engine::Feedback {

// Where reports go: the Cloudflare Worker in feedback/ (deployed on 27 Nov 2026). A fork can point it elsewhere
// with -DWINCAST_FEEDBACK_URL=..., or set it to L"" to turn sending off (Send() then explains instead of sending).
#ifndef WINCAST_FEEDBACK_URL
#define WINCAST_FEEDBACK_URL L"https://feedback.wincast.workers.dev/v1/report"
#endif

// False while WINCAST_FEEDBACK_URL is empty: feedback then opens the website's support page instead, and crash
// reports stay on this PC (nothing offers to send them).
inline bool Available() { return WINCAST_FEEDBACK_URL[0] != 0; }

enum class Kind { Bug, Idea, Question, AiAnswer, Crash, Controller };
const wchar_t* KindLabel(Kind kind);     // "Bug", "Idea", "Question", "AI answer problem", "Crash", "Controller"
const char* KindId(Kind kind);           // "bug", "idea", "question", "ai_answer", "crash", "controller"

struct Attachment {
    std::wstring name;                   // "wincast.dmp", "wincast-window.png", "chat.json"
    std::string type;                    // "application/x-dmp", "image/png", "application/json", "text/plain"
    std::string bytes;
};

struct Report {
    Kind kind = Kind::Bug;
    std::wstring text;
    std::wstring email;                  // optional, only to reply
    bool includeDiagnostics = true;      // recent log lines + settings without keys
    std::vector<Attachment> attachments;
};

struct Context {
    std::wstring version;                // "1.3.0.0"
    std::wstring channel;                // "store" or "dev"
    std::wstring arch;                   // "x64" or "arm64"
    std::wstring osBuild;                // "10.0.26300"
    std::vector<std::wstring> logLines;  // already redacted by the logger
    std::string settingsJson;            // SettingsForDiagnostics()
};

// Limits from the endpoint's contract
constexpr size_t kMaxText = 8000;
constexpr size_t kMaxLogBytes = 64 * 1024;
constexpr size_t kMaxAttachments = 4;
constexpr size_t kMaxAttachmentBytes = 2 * 1024 * 1024;

// The JSON body for POST /v1/report. Returns an empty string and sets `error` when the report can't be sent as is
// (no text, text too long, attachments too big, bad e-mail address).
std::string BuildPayload(const Report& report, const Context& context, std::wstring& error);

// Plain-language list of exactly what the payload contains, for the "See what's included" view.
std::wstring Preview(const Report& report, const Context& context);

// A whitelist of settings that help with bugs (theme, shortcuts, AI provider name, feature switches...).
// Never API keys, endpoints with credentials, folders, prompts, snippets, skills or connector commands.
std::string SettingsForDiagnostics(const AppConfig& config);

std::string Base64(const std::string& bytes);
bool LooksLikeEmail(const std::wstring& text);

// Search rows for "feedback <text>", "report a bug <text>", "suggestion <text>"... (ids "fb:bug", "fb:idea",
// "fb:question"; executionArg = the text). Empty when the query isn't a feedback request.
std::vector<SearchResultItem> MatchQuery(const std::wstring& query);
// Moves an e-mail address written in the message ("... reply to me@x.com") into `email`.
void SplitEmail(std::wstring& text, std::wstring& email);
Kind KindFromId(const std::wstring& rowId);

// Version, channel (store / dev), architecture, Windows build, recent log lines and SettingsForDiagnostics.
Context CurrentContext();
std::wstring WindowsBuild();             // "10.0.26300"
// A saved crash report (folder from Crash::ListPending) as a report of kind Crash with its dump and crash.json.
bool LoadCrashReport(const std::wstring& folder, Report& out, std::wstring& error);

// Sends now; on a network failure the payload is saved to the outbox and false is returned with
// `queued` = true. On success `reportId` is the endpoint's id ("WC-4F2K9Q").
bool Send(const std::string& payload, std::wstring& reportId, bool& queued, std::wstring& error);

// Tries the outbox again (call from a worker thread now and then). Returns how many were delivered.
int FlushOutbox();
size_t OutboxCount();

// Folder of queued reports (%LOCALAPPDATA%\Wincast\outbox); tests may point it elsewhere.
std::wstring OutboxDir();
void SetOutboxDirForTest(const std::wstring& dir);
// Tests send to this address instead of the real service, so a test run never files a real report.
void SetEndpointForTest(const std::wstring& url);

} // namespace Wincast::Engine::Feedback
