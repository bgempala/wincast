#include "engine/RoundLog.h"

#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace Wincast::Engine::RoundLog {

namespace {

std::mutex g_mutex;
std::wstring g_file;
std::function<void(const Round&)> g_sink;
constexpr long long kMaxBytes = 512 * 1024;

double Rounded(double v, double step) { return std::round(v / step) * step; }

std::string NowUtc() {
    SYSTEMTIME t;
    GetSystemTime(&t);
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

} // namespace

std::string ToJsonLine(const Round& r, std::string_view timestampUtc) {
    Util::JsonValue::ObjectType o;
    o["t"] = std::string(timestampUtc);
    o["provider"] = Util::ToUtf8(r.provider);
    o["model"] = Util::ToUtf8(r.model);
    o["kind"] = r.kind;
    if (r.numCtx > 0) o["num_ctx"] = r.numCtx;
    o["tools"] = r.toolsOffered;
    o["tools_bytes"] = static_cast<long long>(r.toolsBytes);
    o["system_tokens"] = static_cast<long long>(r.systemTokens);
    o["est_prompt_tokens"] = static_cast<long long>(r.estPromptTokens);
    o["messages_in"] = r.messagesIn;
    o["messages_sent"] = r.messagesSent;
    o["results_cut"] = r.toolResultsCut;
    if (r.promptTokens >= 0) o["prompt_tokens"] = r.promptTokens;
    if (r.promptEvalTokens >= 0) o["prompt_eval_tokens"] = r.promptEvalTokens;
    if (r.outputTokens >= 0) o["output_tokens"] = r.outputTokens;
    if (r.loadSeconds >= 0) o["load_s"] = Rounded(r.loadSeconds, 0.01);
    o["tool_calls"] = r.toolCalls;
    o["stop"] = r.stop;
    o["s"] = Rounded(r.seconds, 0.01);
    if (r.bytesSent > 0) o["bytes_sent"] = static_cast<long long>(r.bytesSent);
    if (r.pictures > 0) {
        o["pictures"] = r.pictures;
        o["picture_bytes"] = static_cast<long long>(r.pictureBytes);
    }
    if (r.cachedTokens >= 0) o["cached_tokens"] = r.cachedTokens;
    if (r.thinkingTokens >= 0) o["thinking_tokens"] = r.thinkingTokens;
    if (r.firstOutputSeconds >= 0) o["first_output_s"] = Rounded(r.firstOutputSeconds, 0.01);
    if (r.toolCallSeconds >= 0) o["tool_calls_s"] = Rounded(r.toolCallSeconds, 0.01);
    if (r.reused >= 0) o["reused"] = r.reused == 1;
    return Util::JsonValue(std::move(o)).serialize(false);
}

void TaskMeter::Begin(unsigned long long nowMs) {
    m_running = true;
    m_start = m_since = nowMs;
    m_phase = Phase::Idle;
    for (double& ms : m_ms) ms = 0;
    rounds = steps = 0;
}

void TaskMeter::To(Phase p, unsigned long long nowMs) {
    if (!m_running) return;
    m_ms[static_cast<int>(m_phase)] += static_cast<double>(nowMs >= m_since ? nowMs - m_since : 0);
    m_phase = p;
    m_since = nowMs;
}

Task TaskMeter::End(const std::string& how, unsigned long long nowMs) {
    To(Phase::Idle, nowMs);
    m_running = false;
    Task t;
    t.rounds = rounds;
    t.steps = steps;
    t.seconds = static_cast<double>(nowMs >= m_start ? nowMs - m_start : 0) / 1000.0;
    t.overheadSeconds = m_ms[static_cast<int>(Phase::Idle)] / 1000.0;
    t.modelSeconds = m_ms[static_cast<int>(Phase::Model)] / 1000.0;
    t.stepSeconds = m_ms[static_cast<int>(Phase::Steps)] / 1000.0;
    t.helperSeconds = m_ms[static_cast<int>(Phase::Helper)] / 1000.0;
    t.waitSeconds = m_ms[static_cast<int>(Phase::Wait)] / 1000.0;
    t.end = how;
    return t;
}

std::string TaskJsonLine(const Task& t, std::string_view timestampUtc) {
    Util::JsonValue::ObjectType o;
    o["t"] = std::string(timestampUtc);
    o["provider"] = Util::ToUtf8(t.provider);
    o["model"] = Util::ToUtf8(t.model);
    o["rounds"] = t.rounds;
    o["steps"] = t.steps;
    o["s"] = Rounded(t.seconds, 0.01);
    o["model_s"] = Rounded(t.modelSeconds, 0.01);
    o["steps_s"] = Rounded(t.stepSeconds, 0.01);
    if (t.helperSeconds > 0) o["helper_s"] = Rounded(t.helperSeconds, 0.01);
    if (t.waitSeconds > 0) o["wait_s"] = Rounded(t.waitSeconds, 0.01);
    o["overhead_s"] = Rounded(t.overheadSeconds, 0.01);
    o["end"] = t.end;
    return Util::JsonValue(std::move(o)).serialize(false);
}

std::string StopReason(bool cancelled, bool error, int toolCalls, bool gotText) {
    if (cancelled) return "cancelled";
    if (error) return "error";
    if (toolCalls > 0) return "tools";
    return gotText ? "answer" : "empty";
}

int CountCutResults(const std::wstring& joinedToolText) {
    static const std::wstring marker = L"[… cut to fit the model's memory …]";
    int n = 0;
    for (size_t at = joinedToolText.find(marker); at != std::wstring::npos; at = joinedToolText.find(marker, at + marker.size())) ++n;
    return n;
}

void Append(const Round& r) {
    std::function<void(const Round&)> sink;
    std::wstring file;
    {
        std::lock_guard lock(g_mutex);
        sink = g_sink;
        file = g_file;
    }
    if (sink) sink(r);
    if (file.empty()) return;

    const std::string line = ToJsonLine(r, NowUtc()) + "\n";
    std::lock_guard lock(g_mutex);
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &info)) {
        const long long size = (static_cast<long long>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        if (size > kMaxBytes) MoveFileExW(file.c_str(), (file + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(h);
}

namespace {
void AppendLine(const std::wstring& file, const std::string& line, long long maxBytes) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &info)) {
        const long long size = (static_cast<long long>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        if (size > maxBytes) MoveFileExW(file.c_str(), (file + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(h);
}
} // namespace

std::string StepJsonLine(const std::wstring& tool, const std::string& args, bool ok, int outcome, const std::wstring& display, int ms,
                         std::string_view timestampUtc) {
    Util::JsonValue::ObjectType o;
    o["t"] = std::string(timestampUtc);
    o["tool"] = Util::ToUtf8(tool);
    std::wstring a = Util::ToWide(args);   // cut by characters, not bytes (never half a letter)
    if (a.size() > 400) a = a.substr(0, 400) + L"…";
    o["args"] = Util::ToUtf8(a);
    o["ok"] = ok;
    o["outcome"] = outcome;
    std::wstring d = display;
    if (d.size() > 200) d = d.substr(0, 200) + L"…";
    o["display"] = Util::ToUtf8(d);
    o["ms"] = ms;
    return Util::JsonValue(std::move(o)).serialize(false);
}

void AppendStep(const std::wstring& tool, const std::string& args, bool ok, int outcome, const std::wstring& display, int ms) {
    std::wstring file;
    {
        std::lock_guard lock(g_mutex);
        file = g_file;
    }
    if (file.empty()) return;
    const size_t slash = file.find_last_of(L"\\/");
    file = (slash == std::wstring::npos ? std::wstring() : file.substr(0, slash + 1)) + L"ai_steps.jsonl";
    const std::string line = StepJsonLine(tool, args, ok, outcome, display, ms, NowUtc()) + "\n";
    std::lock_guard lock(g_mutex);
    AppendLine(file, line, 1024 * 1024);
}

void AppendTask(const Task& t) {
    std::wstring file;
    {
        std::lock_guard lock(g_mutex);
        file = g_file;
    }
    if (file.empty()) return;
    const size_t slash = file.find_last_of(L"\\/");
    file = (slash == std::wstring::npos ? std::wstring() : file.substr(0, slash + 1)) + L"ai_tasks.jsonl";
    const std::string line = TaskJsonLine(t, NowUtc()) + "\n";
    std::lock_guard lock(g_mutex);
    AppendLine(file, line, kMaxBytes);
}

void SetSink(std::function<void(const Round&)> sink) {
    std::lock_guard lock(g_mutex);
    g_sink = std::move(sink);
}

void SetFile(const std::wstring& path) {
    std::lock_guard lock(g_mutex);
    g_file = path;
}

std::wstring File() {
    std::lock_guard lock(g_mutex);
    return g_file;
}

} // namespace Wincast::Engine::RoundLog
