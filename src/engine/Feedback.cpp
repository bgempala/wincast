#include "engine/Feedback.h"
#include "Types.h"
#include "Config.h"
#include "Version.h"
#include "utils/HttpUtil.h"
#include "utils/JsonUtil.h"
#include "utils/Log.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"

#include <windows.h>
#include <appmodel.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace Wincast::Engine::Feedback {
namespace {

std::mutex g_outboxLock;
std::wstring g_outboxOverride;

std::string Utf8(const std::wstring& s) { return Util::ToUtf8(s); }

std::wstring SizeText(size_t bytes) {
    if (bytes < 1024) return std::to_wstring(bytes) + L" bytes";
    if (bytes < 1024 * 1024) return std::to_wstring((bytes + 512) / 1024) + L" KB";
    wchar_t buf[32];
    swprintf_s(buf, L"%.1f MB", bytes / (1024.0 * 1024.0));
    return buf;
}

std::string JoinLog(const std::vector<std::wstring>& lines) {
    // Newest lines win when the log is longer than the endpoint accepts
    std::string out;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        std::string line = Utf8(*it) + "\n";
        if (out.size() + line.size() > kMaxLogBytes) break;
        out.insert(0, line);
    }
    return out;
}

} // namespace

const wchar_t* KindLabel(Kind kind) {
    switch (kind) {
        case Kind::Bug: return L"Bug";
        case Kind::Idea: return L"Idea";
        case Kind::Question: return L"Question";
        case Kind::AiAnswer: return L"AI answer problem";
        case Kind::Crash: return L"Crash";
        case Kind::Controller: return L"Controller";
    }
    return L"Bug";
}

const char* KindId(Kind kind) {
    switch (kind) {
        case Kind::Bug: return "bug";
        case Kind::Idea: return "idea";
        case Kind::Question: return "question";
        case Kind::AiAnswer: return "ai_answer";
        case Kind::Crash: return "crash";
        case Kind::Controller: return "controller";
    }
    return "bug";
}

std::string Base64(const std::string& bytes) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        unsigned v = (static_cast<unsigned char>(bytes[i]) << 16) | (static_cast<unsigned char>(bytes[i + 1]) << 8) |
                     static_cast<unsigned char>(bytes[i + 2]);
        out += table[(v >> 18) & 63]; out += table[(v >> 12) & 63]; out += table[(v >> 6) & 63]; out += table[v & 63];
    }
    if (i < bytes.size()) {
        unsigned v = static_cast<unsigned char>(bytes[i]) << 16;
        if (i + 1 < bytes.size()) v |= static_cast<unsigned char>(bytes[i + 1]) << 8;
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        out += i + 1 < bytes.size() ? table[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

bool LooksLikeEmail(const std::wstring& text) {
    const std::wstring t = Util::TrimW(text);
    if (t.empty() || t.size() > 254 || t.find(L' ') != std::wstring::npos) return false;
    size_t at = t.find(L'@');
    if (at == 0 || at == std::wstring::npos || t.find(L'@', at + 1) != std::wstring::npos) return false;
    size_t dot = t.find(L'.', at + 2);
    return dot != std::wstring::npos && dot + 1 < t.size();
}

Kind KindFromId(const std::wstring& rowId) {
    if (rowId == L"fb:idea") return Kind::Idea;
    if (rowId == L"fb:question") return Kind::Question;
    if (rowId == L"fb:controller") return Kind::Controller;
    return Kind::Bug;
}

void SplitEmail(std::wstring& text, std::wstring& email) {
    std::wistringstream in(text);
    std::wstring word, kept;
    while (in >> word) {
        std::wstring bare = word;
        while (!bare.empty() && (bare.back() == L'.' || bare.back() == L',' || bare.back() == L')')) bare.pop_back();
        if (email.empty() && LooksLikeEmail(bare)) { email = bare; continue; }
        if (!kept.empty()) kept += L' ';
        kept += word;
    }
    // "... reply to" / "... email:" left dangling after the address was taken out
    for (const wchar_t* tail : { L" reply to", L" reply to me at", L" email:", L" e-mail:", L" contact me at", L" contact:" }) {
        if (!email.empty() && Util::EndsWithW(Util::ToLowerW(kept), tail)) kept.resize(kept.size() - wcslen(tail));
    }
    text = Util::TrimW(kept);
}

std::vector<SearchResultItem> MatchQuery(const std::wstring& query) {
    const std::wstring q = Util::TrimW(query);
    const std::wstring lower = Util::ToLowerW(q);
    struct Trigger { const wchar_t* words; Kind first; };
    static const Trigger kTriggers[] = {
        { L"send feedback", Kind::Bug }, { L"feedback", Kind::Bug }, { L"report a bug", Kind::Bug }, { L"report bug", Kind::Bug },
        { L"bug report", Kind::Bug }, { L"feature request", Kind::Idea }, { L"suggestion", Kind::Idea }, { L"suggest", Kind::Idea },
    };
    const Trigger* hit = nullptr;
    for (const auto& t : kTriggers) {
        const size_t n = wcslen(t.words);
        if (lower.rfind(t.words, 0) == 0 && (lower.size() == n || lower[n] == L' ' || lower[n] == L':')) { hit = &t; break; }
    }
    if (!hit) return {};
    std::wstring text = Util::TrimW(q.substr(wcslen(hit->words)));
    while (!text.empty() && (text.front() == L':' || text.front() == L'-')) text = Util::TrimW(text.substr(1));

    std::wstring shown = text;
    if (shown.size() > 90) shown = shown.substr(0, 87) + L"…";
    std::vector<Kind> order = { Kind::Bug, Kind::Idea, Kind::Question };
    if (hit->first == Kind::Idea) std::swap(order[0], order[1]);

    std::vector<SearchResultItem> rows;
    int score = 2600;
    for (Kind k : order) {
        SearchResultItem item;
        item.id = k == Kind::Bug ? L"fb:bug" : k == Kind::Idea ? L"fb:idea" : L"fb:question";
        item.type = ItemType::SystemCommand;
        item.executionArg = text;
        const wchar_t* what = k == Kind::Bug ? L"bug report" : k == Kind::Idea ? L"idea" : L"question";
        if (text.empty()) {
            item.title = k == Kind::Bug ? L"Report a bug to Wincast" : k == Kind::Idea ? L"Suggest an idea for Wincast" : L"Ask the Wincast developer";
            item.subtitle = L"Type your message after “" + std::wstring(hit->words) + L"”; Enter shows what will be sent";
        } else {
            item.title = L"Send as " + std::wstring(what) + L": “" + shown + L"”";
            item.subtitle = L"Enter shows exactly what's included before anything is sent";
        }
        item.accessory = L"Wincast";
        item.iconGlyph = k == Kind::Bug ? L"🐞" : k == Kind::Idea ? L"💡" : L"❓";
        item.score = score--;
        rows.push_back(std::move(item));
    }
    return rows;
}

std::string SettingsForDiagnostics(const AppConfig& c) {
    Util::JsonValue::ObjectType o;
    o["activation_key"] = Utf8(c.activationKey);
    o["theme"] = Utf8(c.theme);
    o["gpu_rendering"] = c.gpuRendering;
    o["glass_background"] = c.glassBackground;
    o["window_width"] = c.windowWidth;
    o["ai_provider"] = Utf8(c.aiProvider);
    o["ai_model"] = Utf8(c.aiProvider == L"ollama" ? c.ollamaModel : c.cloudModel);
    o["ai_actions"] = c.enableAiActions;
    o["ai_permission"] = Utf8(c.aiPermission);
    o["ai_save_chats"] = c.aiSaveChats;
    o["ollama_autostart"] = c.ollamaAutoStart;
    o["ollama_gpu_only"] = c.ollamaGpuOnly;
    o["ollama_num_ctx"] = c.ollamaNumCtx;
    o["ollama_endpoint_is_local"] = Util::StartsWithW(c.ollamaEndpoint, L"http://127.0.0.1") ||
                                    Util::StartsWithW(c.ollamaEndpoint, L"http://localhost");
    o["clipboard_history"] = c.clipboardHistory;
    o["writing_hotkey"] = Utf8(c.writingHotkey);
    o["folder_jump_hotkey"] = Utf8(c.folderJumpHotkey);
    o["ocr_hotkey"] = Utf8(c.ocrHotkey);
    o["clipboard_hotkey"] = Utf8(c.clipboardHotkey);
    o["snippets_enabled"] = c.snippetsEnabled;
    o["everything_ipc"] = c.enableEverythingIPC;
    o["windows_search"] = c.enableWindowsSearch;
    o["window_hotkeys"] = c.enableWindowHotkeys;
    o["game_mode"] = c.gameMode;
    // Counts only: what's in these lists is the user's own business
    o["custom_shortcuts"] = static_cast<int>(c.hotkeys.size());
    o["text_commands"] = static_cast<int>(c.textCommands.size());
    o["snippets"] = static_cast<int>(c.snippets.size());
    o["extra_ai_folders"] = static_cast<int>(c.aiFolders.size());
    int connectors = 0;
    if (auto servers = Util::JsonValue::parse(c.mcpServersJson); servers && servers->is_object()) connectors = static_cast<int>(servers->size());
    o["connectors"] = connectors;
    return Util::JsonValue(std::move(o)).serialize(false);
}

std::string BuildPayload(const Report& report, const Context& context, std::wstring& error) {
    error.clear();
    const std::wstring text = Util::TrimW(report.text);
    if (text.empty() && report.kind != Kind::Crash) { error = L"Write a few words first."; return {}; }
    if (text.size() > kMaxText) { error = L"That's more than " + std::to_wstring(kMaxText) + L" characters; please shorten it."; return {}; }
    const std::wstring email = Util::TrimW(report.email);
    if (!email.empty() && !LooksLikeEmail(email)) { error = L"That e-mail address doesn't look right."; return {}; }
    if (report.attachments.size() > kMaxAttachments) { error = L"At most " + std::to_wstring(kMaxAttachments) + L" attachments."; return {}; }
    size_t total = 0;
    for (const auto& a : report.attachments) total += a.bytes.size();
    if (total > kMaxAttachmentBytes) { error = L"The attachments are larger than 2 MB."; return {}; }

    Util::JsonValue::ObjectType o;
    o["schema"] = 1;
    o["kind"] = std::string(KindId(report.kind));
    o["text"] = Utf8(text);
    if (!email.empty()) o["email"] = Utf8(email);
    Util::JsonValue::ObjectType app;
    app["version"] = Utf8(context.version);
    app["channel"] = Utf8(context.channel.empty() ? L"dev" : context.channel);
    app["arch"] = Utf8(context.arch.empty() ? L"x64" : context.arch);
    o["app"] = Util::JsonValue(std::move(app));
    Util::JsonValue::ObjectType os;
    os["build"] = Utf8(context.osBuild);
    o["os"] = Util::JsonValue(std::move(os));
    if (report.includeDiagnostics) {
        Util::JsonValue::ObjectType diag;
        diag["log"] = JoinLog(context.logLines);
        if (auto settings = Util::JsonValue::parse(context.settingsJson); settings && settings->is_object()) diag["settings"] = *settings;
        o["diagnostics"] = Util::JsonValue(std::move(diag));
    }
    if (!report.attachments.empty()) {
        Util::JsonValue::ArrayType list;
        for (const auto& a : report.attachments) {
            Util::JsonValue::ObjectType item;
            item["name"] = Utf8(a.name);
            item["type"] = a.type;
            item["data_base64"] = Base64(a.bytes);
            list.emplace_back(std::move(item));
        }
        o["attachments"] = Util::JsonValue(std::move(list));
    }
    return Util::JsonValue(std::move(o)).serialize(false);
}

std::wstring Preview(const Report& report, const Context& context) {
    std::wostringstream s;
    s << L"Kind: " << KindLabel(report.kind) << L"\n";
    s << L"Your message: " << Util::TrimW(report.text).size() << L" characters\n";
    if (!Util::TrimW(report.email).empty()) s << L"Your e-mail, so the developer can reply: " << Util::TrimW(report.email) << L"\n";
    s << L"Wincast " << context.version << L" (" << (context.channel.empty() ? L"dev" : context.channel) << L", "
      << (context.arch.empty() ? L"x64" : context.arch) << L") on Windows " << context.osBuild << L"\n";
    if (report.includeDiagnostics) {
        s << L"Diagnostics: the last " << context.logLines.size()
          << L" lines of Wincast's own log (events and error codes; no typed text, clipboard, AI text or file names) "
             L"and your settings without keys, folders, prompts or snippets (lists are sent as counts)\n";
    } else {
        s << L"No diagnostics\n";
    }
    for (const auto& a : report.attachments) s << L"Attachment: " << a.name << L" (" << SizeText(a.bytes.size()) << L")\n";
    s << L"Sent to Wincast's feedback service, which files it in the developer's private issue tracker. "
         L"Your IP address is not stored.";
    return s.str();
}

std::wstring WindowsBuild() {
    using Fn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW v = { sizeof(v) };
    if (auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) fn(&v);
    return std::to_wstring(v.dwMajorVersion) + L"." + std::to_wstring(v.dwMinorVersion) + L"." + std::to_wstring(v.dwBuildNumber);
}

Context CurrentContext() {
    Context c;
    c.version = Util::ToWide(WINCAST_VERSION_STRING);
    UINT32 len = 0;
    // A Store (MSIX) install has a package identity; a dev build doesn't
    c.channel = GetCurrentPackageFullName(&len, nullptr) == APPMODEL_ERROR_NO_PACKAGE ? L"dev" : L"store";
#if defined(_M_ARM64)
    c.arch = L"arm64";
#else
    c.arch = L"x64";
#endif
    c.osBuild = WindowsBuild();
    c.logLines = Log::Recent(200);
    c.settingsJson = SettingsForDiagnostics(ConfigManager::Instance().GetConfig());
    return c;
}

bool LoadCrashReport(const std::wstring& folder, Report& out, std::wstring& error) {
    auto readAll = [](const std::filesystem::path& p, std::string& bytes) {
        std::ifstream in(p, std::ios::binary);
        if (!in) return false;
        std::stringstream ss;
        ss << in.rdbuf();
        bytes = ss.str();
        return true;
    };
    out = Report{};
    out.kind = Kind::Crash;
    out.includeDiagnostics = false;   // crash.json already carries the log lines from before the crash
    Attachment json{ L"crash.json", "application/json", {} };
    if (!readAll(std::filesystem::path(folder) / L"crash.json", json.bytes)) { error = L"The crash report is missing."; return false; }
    Attachment dump{ L"wincast.dmp", "application/x-dmp", {} };
    if (readAll(std::filesystem::path(folder) / L"wincast.dmp", dump.bytes) && !dump.bytes.empty() &&
        dump.bytes.size() + json.bytes.size() <= kMaxAttachmentBytes) {
        out.attachments.push_back(std::move(dump));
    }
    out.attachments.push_back(std::move(json));
    return true;
}

// ---------------------------------------------------------------- sending and the outbox

std::wstring OutboxDir() {
    std::lock_guard<std::mutex> guard(g_outboxLock);
    return g_outboxOverride.empty() ? Util::GetLocalDataDir() + L"\\outbox" : g_outboxOverride;
}

void SetOutboxDirForTest(const std::wstring& dir) {
    std::lock_guard<std::mutex> guard(g_outboxLock);
    g_outboxOverride = dir;
}

namespace {
std::mutex g_endpointLock;
std::wstring g_endpointOverride;
} // namespace

void SetEndpointForTest(const std::wstring& url) {
    std::lock_guard<std::mutex> guard(g_endpointLock);
    g_endpointOverride = url;
}

namespace {

enum class Outcome { Delivered, Retry, Rejected };

std::wstring Endpoint() {
    std::lock_guard<std::mutex> guard(g_endpointLock);
    return g_endpointOverride.empty() ? std::wstring(WINCAST_FEEDBACK_URL) : g_endpointOverride;
}

Outcome Post(const std::string& payload, std::wstring& reportId, std::wstring& error) {
    const std::wstring url = Endpoint();
    if (url.empty()) {
        error = L"Feedback isn't connected in this build yet.";
        return Outcome::Retry;
    }
    std::string body;
    auto result = Util::HttpPostStream(url, payload, [&body](std::string_view chunk) {
        if (body.size() < 4096) body.append(chunk);
        return true;
    }, nullptr, 8000, 30000);
    if (result.ok()) {
        if (auto j = Util::JsonValue::parse(body); j && j->is_object()) reportId = Util::ToWide((*j)["id"].as_string());
        return Outcome::Delivered;
    }
    if (!result.transportOk || result.statusCode == 429 || result.statusCode >= 500) {
        error = !result.transportOk ? L"No connection to the feedback service." :
                result.statusCode == 429 ? L"Too many reports in a short time." : L"The feedback service had a problem.";
        return Outcome::Retry;
    }
    error = L"The feedback service didn't accept the report (" + std::to_wstring(result.statusCode) + L").";
    return Outcome::Rejected;
}

} // namespace

bool Send(const std::string& payload, std::wstring& reportId, bool& queued, std::wstring& error) {
    queued = false;
    Outcome outcome = Post(payload, reportId, error);
    if (outcome == Outcome::Delivered) {
        Log::Info("feedback", L"report delivered");
        return true;
    }
    if (outcome == Outcome::Retry) {
        const std::wstring dir = OutboxDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        SYSTEMTIME st;
        GetSystemTime(&st);
        wchar_t name[64];
        swprintf_s(name, L"%04d%02d%02d-%02d%02d%02d-%03d.json", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                   st.wMilliseconds);
        std::ofstream out(std::filesystem::path(dir) / name, std::ios::binary);
        out << payload;
        queued = static_cast<bool>(out);
        Log::Warn("feedback", L"report queued for later: " + error);
    } else {
        Log::Warn("feedback", L"report rejected: " + error);
    }
    return false;
}

size_t OutboxCount() {
    std::error_code ec;
    size_t n = 0;
    for (const auto& e : std::filesystem::directory_iterator(OutboxDir(), ec))
        if (e.path().extension() == L".json") ++n;
    return n;
}

int FlushOutbox() {
    int delivered = 0;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(OutboxDir(), ec))
        if (e.path().extension() == L".json") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        in.close();
        std::wstring id, error;
        Outcome outcome = Post(ss.str(), id, error);
        if (outcome == Outcome::Retry) break;          // still offline: keep the rest for next time
        std::filesystem::remove(f, ec);                // delivered, or refused for good
        if (outcome == Outcome::Delivered) ++delivered;
    }
    if (delivered) Log::Info("feedback", std::to_wstring(delivered) + L" queued report(s) delivered");
    return delivered;
}

} // namespace Wincast::Engine::Feedback
