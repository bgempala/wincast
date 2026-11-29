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
