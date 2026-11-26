#include "engine/McpClient.h"
#include "Config.h"
#include "Version.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace Wincast::Engine::McpClient {

using Json = Util::JsonValue;

namespace {

// ---- Small helpers ------------------------------------------------------------------------------------------------

std::wstring EnvVar(const wchar_t* name) {
    wchar_t buf[32768];
    const DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
    return n && n < ARRAYSIZE(buf) ? std::wstring(buf, n) : std::wstring();
}

std::wstring Expand(const std::wstring& s) {
    if (s.find(L'%') == std::wstring::npos) return s;
    wchar_t buf[32768];
    const DWORD n = ExpandEnvironmentStringsW(s.c_str(), buf, ARRAYSIZE(buf));
    return n && n <= ARRAYSIZE(buf) ? std::wstring(buf) : s;
}

bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring Ext(const std::wstring& p) {
    const size_t dot = p.find_last_of(L'.');
    const size_t slash = p.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return {};
    return Util::ToLowerW(p.substr(dot));
}

// Finds the program like a shell would: a path as given, else each PATH folder with .exe/.cmd/.bat/.com
// (never the current folder).
std::wstring ResolveProgram(const std::wstring& commandIn) {
    const std::wstring command = Expand(Util::TrimW(commandIn));
    if (command.empty()) return {};
    static const wchar_t* exts[] = { L".exe", L".cmd", L".bat", L".com" };
    const bool hasPath = command.find_first_of(L"\\/:") != std::wstring::npos;
    auto tryBase = [&](const std::wstring& base) -> std::wstring {
        if (!Ext(base).empty() && FileExists(base)) return base;
        for (const wchar_t* e : exts) if (FileExists(base + e)) return base + e;
        return {};
    };
    if (hasPath) return tryBase(command);
    for (const auto& dir : Util::SplitW(EnvVar(L"PATH"), L';')) {
        std::wstring d = Util::TrimW(dir);
        if (d.size() >= 2 && d.front() == L'"' && d.back() == L'"') d = d.substr(1, d.size() - 2);
        if (d.empty()) continue;
        if (d.back() == L'\\') d.pop_back();
        if (std::wstring found = tryBase(Expand(d) + L"\\" + command); !found.empty()) return found;
    }
    return {};
}

std::wstring QuoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    for (size_t i = 0;; ++i) {
        size_t backslashes = 0;
        while (i < a.size() && a[i] == L'\\') { ++i; ++backslashes; }
        if (i == a.size()) { out.append(backslashes * 2, L'\\'); break; }
        if (a[i] == L'"') { out.append(backslashes * 2 + 1, L'\\'); out += L'"'; }
        else { out.append(backslashes, L'\\'); out += a[i]; }
    }
    return out + L"\"";
}

std::wstring BuildCommandLine(const ServerConfig& s, const std::wstring& program) {
    std::wstring line = QuoteArg(program);
    for (const auto& a : s.args) line += L" " + QuoteArg(Expand(a));
    const std::wstring ext = Ext(program);
    if (ext == L".cmd" || ext == L".bat") {
        wchar_t sys[MAX_PATH] = {};
        GetSystemDirectoryW(sys, MAX_PATH);
        return L"\"" + std::wstring(sys) + L"\\cmd.exe\" /d /s /c \"" + line + L"\"";
    }
    return line;
}

std::vector<wchar_t> BuildEnvironment(const ServerConfig& s) {
    std::map<std::wstring, std::wstring> vars;   // lower-case name -> "Name=value"
    LPWCH block = GetEnvironmentStringsW();
    for (LPWCH p = block; p && *p; p += wcslen(p) + 1) {
        const std::wstring entry = p;
        const size_t eq = entry.find(L'=', 1);
        if (eq == std::wstring::npos) continue;
        vars[Util::ToLowerW(entry.substr(0, eq))] = entry;
    }
    if (block) FreeEnvironmentStringsW(block);
    for (const auto& [k, v] : s.env) vars[Util::ToLowerW(k)] = k + L"=" + Expand(v);
    std::vector<wchar_t> env;
    for (const auto& [k, entry] : vars) {
        env.insert(env.end(), entry.begin(), entry.end());
        env.push_back(L'\0');
    }
    env.push_back(L'\0');
    return env;
}

std::string Fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    char buf[20];
    snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::string Signature(const ServerConfig& s) {
    std::string key = Util::ToUtf8(s.command) + "\x1f" + Util::ToUtf8(s.cwd);
    for (const auto& a : s.args) key += "\x1e" + Util::ToUtf8(a);
    for (const auto& [k, v] : s.env) key += "\x1d" + Util::ToUtf8(k) + "=" + Util::ToUtf8(v);
    return Fnv(key);
}

std::vector<std::wstring> Tokens(const std::wstring& name) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (size_t i = 0; i < name.size(); ++i) {
        const wchar_t c = name[i];
        if (!iswalnum(c)) { if (!cur.empty()) out.push_back(cur); cur.clear(); continue; }
        if (iswupper(c) && !cur.empty() && iswlower(cur.back())) { out.push_back(cur); cur.clear(); }   // camelCase
        cur += static_cast<wchar_t>(towlower(c));
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool WholeWord(const std::wstring& lower, const std::wstring& word) {
    for (size_t p = lower.find(word); p != std::wstring::npos; p = lower.find(word, p + 1)) {
        const size_t end = p + word.size();
        if ((p == 0 || !iswalnum(lower[p - 1])) && (end >= lower.size() || !iswalnum(lower[end]))) return true;
    }
    return false;
}

std::wstring CacheFile();

// ---- One server process -------------------------------------------------------------------------------------------

class Connection {
public:
    explicit Connection(ServerConfig cfg) : m_cfg(std::move(cfg)) {}
    ~Connection() { Stop(); }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    const ServerConfig& Config() const { return m_cfg; }
    std::atomic<ULONGLONG> lastUsed{ GetTickCount64() };

    bool Start(std::wstring& error, int timeoutMs) {
        const std::wstring program = ResolveProgram(m_cfg.command);
        if (program.empty()) { error = L"can't find the program “" + m_cfg.command + L"”"; return false; }
        std::wstring cmd = BuildCommandLine(m_cfg, program);
        std::vector<wchar_t> env = BuildEnvironment(m_cfg);

        SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
        HANDLE inRead = nullptr, outWrite = nullptr, errWrite = nullptr;
        if (!CreatePipe(&inRead, &m_in, &sa, 0) || !CreatePipe(&m_out, &outWrite, &sa, 0) || !CreatePipe(&m_err, &errWrite, &sa, 0)) {
            error = L"couldn't make pipes";
            return false;
        }
        SetHandleInformation(m_in, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(m_out, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(m_err, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inRead;
        si.hStdOutput = outWrite;
        si.hStdError = errWrite;
        PROCESS_INFORMATION pi = {};
        const std::wstring cwd = m_cfg.cwd.empty() ? std::wstring() : Expand(m_cfg.cwd);
        const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env.data(),
                                            cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
        CloseHandle(inRead);
        CloseHandle(outWrite);
        CloseHandle(errWrite);
        if (!started) { error = L"Windows couldn't start it (error " + std::to_wstring(GetLastError()) + L")"; return false; }
        m_process = pi.hProcess;
        m_job = CreateJobObjectW(nullptr, nullptr);   // the server and everything it starts end with Wincast
        if (m_job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
            AssignProcessToJobObject(m_job, pi.hProcess);
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        m_reader = std::thread([this] { ReadLoop(); });
        m_errReader = std::thread([this] { ErrLoop(); });

        Json::ObjectType caps;
        Json::ObjectType info;
        info["name"] = "wincast";
        info["title"] = "Wincast";
        info["version"] = WINCAST_VERSION_STRING;
        Json::ObjectType params;
        params["protocolVersion"] = "2025-06-18";
        params["capabilities"] = Json(caps);
        params["clientInfo"] = Json(info);
        auto reply = Request("initialize", Json(params), timeoutMs, nullptr, error);
        if (!reply) { if (error.empty()) error = L"it didn't answer"; return false; }
        Notify("notifications/initialized", Json(Json::ObjectType{}));
        return true;
    }

    std::optional<Json> Request(const std::string& method, Json params, int timeoutMs, const std::atomic<bool>* cancel, std::wstring& error) {
        long long id;
        {
            std::lock_guard lock(m_mutex);
            id = ++m_nextId;
        }
        Json::ObjectType msg;
        msg["jsonrpc"] = "2.0";
        msg["id"] = static_cast<double>(id);
        msg["method"] = method;
        msg["params"] = std::move(params);
        if (!Write(Json(msg))) { error = L"it stopped" + StderrHint(); return std::nullopt; }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1000, timeoutMs));
        std::unique_lock lock(m_mutex);
        for (;;) {
            auto it = m_replies.find(id);
            if (it != m_replies.end()) {
                Json reply = std::move(it->second);
                m_replies.erase(it);
                lock.unlock();
                lastUsed = GetTickCount64();
                if (reply.contains("error")) {
                    error = Util::ToWide(reply["error"]["message"].as_string());
                    if (error.empty()) error = L"it reported an error";
                    return std::nullopt;
                }
                return reply["result"];
            }
            if (m_closed) { error = L"it stopped" + StderrHint(); return std::nullopt; }
            if (cancel && *cancel) { error = L"cancelled"; break; }
            if (std::chrono::steady_clock::now() >= deadline) { error = L"it took too long"; break; }
            m_cv.wait_for(lock, std::chrono::milliseconds(100));
        }
        lock.unlock();
        Json::ObjectType p;
        p["requestId"] = static_cast<double>(id);
        p["reason"] = Util::ToUtf8(error);
        Notify("notifications/cancelled", Json(p));
        return std::nullopt;
    }

    void Notify(const std::string& method, Json params) {
        Json::ObjectType msg;
        msg["jsonrpc"] = "2.0";
        msg["method"] = method;
        msg["params"] = std::move(params);
        Write(Json(msg));
    }

    bool Alive() {
        std::lock_guard lock(m_mutex);
        return !m_closed && m_process && WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT;
    }

    void Stop() {
        {
            std::lock_guard lock(m_writeMutex);
            if (m_in) { CloseHandle(m_in); m_in = nullptr; }   // a well-behaved server exits when its input ends
        }
        if (m_process && WaitForSingleObject(m_process, 800) == WAIT_TIMEOUT && m_job) TerminateJobObject(m_job, 0);
        if (m_process && WaitForSingleObject(m_process, 2000) == WAIT_TIMEOUT) TerminateProcess(m_process, 0);
        if (m_job) { TerminateJobObject(m_job, 0); CloseHandle(m_job); m_job = nullptr; }   // anything it started
        // A grandchild outside the job could still hold the pipes open: never wait on it forever
        for (std::thread* t : { &m_reader, &m_errReader }) {
            if (!t->joinable()) continue;
            for (int i = 0; i < 20 && t->joinable(); ++i) {
                CancelSynchronousIo(t->native_handle());
                if (WaitForSingleObject(t->native_handle(), 100) == WAIT_OBJECT_0) break;
            }
            t->join();
        }
        if (m_out) { CloseHandle(m_out); m_out = nullptr; }
        if (m_err) { CloseHandle(m_err); m_err = nullptr; }
        if (m_process) { CloseHandle(m_process); m_process = nullptr; }
    }

    std::wstring StderrHint() {
        std::lock_guard lock(m_mutex);
        std::string tail = m_stderr;
        while (!tail.empty() && (tail.back() == '\n' || tail.back() == '\r' || tail.back() == ' ')) tail.pop_back();
        const size_t nl = tail.find_last_of('\n');
        if (nl != std::string::npos) tail = tail.substr(nl + 1);
        if (tail.size() > 200) tail = tail.substr(tail.size() - 200);
        return tail.empty() ? std::wstring() : L" (" + Util::ToWide(tail) + L")";
    }

private:
    bool Write(const Json& msg) {
        std::lock_guard lock(m_writeMutex);
        if (!m_in) return false;
        std::string line = msg.serialize(false) + "\n";
        DWORD written = 0;
        size_t off = 0;
        while (off < line.size()) {
            if (!WriteFile(m_in, line.data() + off, static_cast<DWORD>(line.size() - off), &written, nullptr) || written == 0) return false;
            off += written;
        }
        return true;
    }

    void Handle(const std::string& line) {
        auto parsed = Json::parse(line);
        if (!parsed || !parsed->is_object()) return;   // servers sometimes log to stdout: ignore
        Json& msg = *parsed;
        const bool hasId = msg.contains("id") && !msg["id"].is_null();
        if (msg.contains("method")) {
            if (!hasId) return;   // a notification (progress, logging, list changed)
            Json::ObjectType reply;
            reply["jsonrpc"] = "2.0";
            reply["id"] = msg["id"];
            const std::string method = msg["method"].as_string();
            if (method == "ping") reply["result"] = Json(Json::ObjectType{});
            else if (method == "roots/list") { Json::ObjectType r; r["roots"] = Json(Json::ArrayType{}); reply["result"] = Json(r); }
            else { Json::ObjectType e; e["code"] = -32601; e["message"] = "Wincast doesn't support " + method; reply["error"] = Json(e); }
            Write(Json(reply));
            return;
        }
        if (!hasId) return;
        const long long id = static_cast<long long>(msg["id"].as_double());
        {
            std::lock_guard lock(m_mutex);
            m_replies[id] = std::move(msg);
        }
        m_cv.notify_all();
    }

    void ReadLoop() {
        std::string buffer;
        char chunk[16384];
        DWORD got = 0;
        while (ReadFile(m_out, chunk, sizeof(chunk), &got, nullptr) && got > 0) {
            buffer.append(chunk, got);
            size_t nl;
            while ((nl = buffer.find('\n')) != std::string::npos) {
                std::string line = buffer.substr(0, nl);
                buffer.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty()) Handle(line);
            }
            if (buffer.size() > (64u << 20)) buffer.clear();   // a runaway line: drop it
        }
        {
            std::lock_guard lock(m_mutex);
            m_closed = true;
        }
        m_cv.notify_all();
    }

    void ErrLoop() {
        char chunk[4096];
        DWORD got = 0;
        while (ReadFile(m_err, chunk, sizeof(chunk), &got, nullptr) && got > 0) {
            std::lock_guard lock(m_mutex);
            m_stderr.append(chunk, got);
            if (m_stderr.size() > 8192) m_stderr.erase(0, m_stderr.size() - 4096);
        }
    }

    ServerConfig m_cfg;
    HANDLE m_in = nullptr, m_out = nullptr, m_err = nullptr, m_process = nullptr, m_job = nullptr;
    std::thread m_reader, m_errReader;
    std::mutex m_mutex, m_writeMutex;
    std::condition_variable m_cv;
    std::map<long long, Json> m_replies;
    long long m_nextId = 0;
    bool m_closed = false;
    std::string m_stderr;
};

// ---- Shared state -------------------------------------------------------------------------------------------------

std::mutex g_connMutex;
std::map<std::wstring, std::shared_ptr<Connection>> g_connections;   // by server name
std::mutex g_reaperMutex;
std::condition_variable g_reaperCv;
bool g_reaperRunning = false;

std::mutex g_cacheMutex;
std::wstring g_cacheFileOverride;
int g_cacheGeneration = 0;

std::mutex g_snapMutex;
struct Snapshot {
    std::string configJson;
    int generation = -1;
    std::vector<ToolInfo> tools;
    int version = 0;
    std::string definitions;
    int definitionsVersion = -1;
};
Snapshot g_snap;
bool g_testMode = false;
std::vector<ToolInfo> g_testTools;

// What each element reference on the connector's last pages really is ("e12" -> "button send"), read from the page
// snapshots the connector returned (Playwright: `- button "Send" [ref=e12]`). Assess() uses it so a click is judged by
// the element's real label, not by the description the model chose to write.
std::mutex g_pageMutex;
std::map<std::wstring, std::map<std::wstring, std::wstring>> g_pageLabels;   // server -> ref -> "role label" (lower case)
std::set<std::wstring> g_listingTried;   // servers EnsureListedAsync already tried this session

std::wstring CacheFile() {
    std::lock_guard lock(g_cacheMutex);
    if (!g_cacheFileOverride.empty()) return g_cacheFileOverride;
    std::wstring dir = EnvVar(L"LOCALAPPDATA");
    if (dir.empty()) dir = Util::GetDataDir();
    dir += L"\\Wincast";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\connectors.json";
}

Json ReadCache() {
    std::ifstream in(std::filesystem::path(CacheFile()), std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = Json::parse(body);
    if (parsed && parsed->is_object()) return *parsed;
    return Json(Json::ObjectType{});
}

void WriteCache(const Json& cache) {
    const std::wstring file = CacheFile();
    const std::wstring tmp = file + L".tmp";
    {
        std::ofstream out(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!out) return;
        const std::string body = cache.serialize(true);
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
    }
    MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
    std::lock_guard lock(g_cacheMutex);
    ++g_cacheGeneration;
}

std::string CurrentConfigJson() { return ConfigManager::Instance().GetConfig().mcpServersJson; }

ToolInfo ToolFromJson(const ServerConfig& s, const Json& t) {
    ToolInfo info;
    info.server = s.name;
    info.tool = Util::ToWide(t["name"].as_string());
    info.title = t["title"].as_string();
    if (info.title.empty() && t["annotations"].is_object()) info.title = t["annotations"]["title"].as_string();
    info.description = t["description"].as_string();
    info.inputSchema = t["inputSchema"].is_object() ? t["inputSchema"].serialize(false) : std::string("{\"type\":\"object\",\"properties\":{}}");
    if (t["annotations"].is_object()) {
        const Json& a = t["annotations"];
        if (a["readOnlyHint"].is_bool()) info.readOnlyHint = a["readOnlyHint"].as_bool();
        if (a["destructiveHint"].is_bool()) { info.destructiveHint = a["destructiveHint"].as_bool(); info.destructiveKnown = true; }
    }
    info.qualified = QualifiedName(s.name, info.tool);
    return info;
}

std::vector<ToolInfo> BuildTools(const std::string& configJson) {
    std::vector<ToolInfo> tools;
    const Json cache = ReadCache();
    std::set<std::wstring> used;
    for (const auto& s : ParseServers(configJson)) {
        if (!s.enabled) continue;
        const std::string key = Util::ToUtf8(s.name);
        if (!cache.contains(key)) continue;
        const Json& entry = cache[key];
        if (entry["signature"].as_string() != Signature(s) || !entry["tools"].is_array()) continue;
        const std::set<std::wstring> only(s.only.begin(), s.only.end());
        for (size_t i = 0; i < entry["tools"].size(); ++i) {
            ToolInfo info = ToolFromJson(s, entry["tools"][i]);
            if (info.tool.empty()) continue;
            if (!only.empty() && !only.count(info.tool)) continue;
            std::wstring q = info.qualified;
            for (int n = 2; used.count(q); ++n) q = info.qualified.substr(0, 60) + L"_" + std::to_wstring(n);
            info.qualified = q;
            used.insert(q);
            tools.push_back(std::move(info));
        }
    }
    return tools;
}

// Up to date snapshot (call with g_snapMutex held)
void Refreshed() {
    if (g_testMode) return;
    const std::string config = CurrentConfigJson();
    int generation;
    {
        std::lock_guard lock(g_cacheMutex);
        generation = g_cacheGeneration;
    }
    if (config == g_snap.configJson && generation == g_snap.generation) return;
    g_snap.configJson = config;
    g_snap.generation = generation;
    g_snap.tools = BuildTools(config);
    ++g_snap.version;
}

void StartReaper() {
    std::lock_guard lock(g_reaperMutex);
    if (g_reaperRunning) return;
    g_reaperRunning = true;
    std::thread([] {
        for (;;) {
            {
                std::unique_lock lock(g_reaperMutex);
                g_reaperCv.wait_for(lock, std::chrono::seconds(30));
            }
            StopIdle(600);
            std::lock_guard conn(g_connMutex);
            if (g_connections.empty()) {
                std::lock_guard lock(g_reaperMutex);
                g_reaperRunning = false;
                return;
            }
        }
    }).detach();
}

std::shared_ptr<Connection> Connect(const ServerConfig& s, std::wstring& error, int timeoutMs) {
    {
        std::lock_guard lock(g_connMutex);
        auto it = g_connections.find(s.name);
        if (it != g_connections.end()) {
            if (it->second->Alive() && Signature(it->second->Config()) == Signature(s)) return it->second;
            g_connections.erase(it);   // stopped, or its settings changed
        }
    }
    auto conn = std::make_shared<Connection>(s);
    if (!conn->Start(error, timeoutMs)) return nullptr;
    {
        std::lock_guard lock(g_connMutex);
        g_connections[s.name] = conn;
    }
    StartReaper();
    return conn;
}

std::optional<ServerConfig> ServerNamed(const std::wstring& name) {
    for (auto& s : Servers()) if (s.name == name) return s;
    return std::nullopt;
}

std::wstring Shorten(const std::wstring& text, size_t max) {
    if (text.size() <= max) return text;
    const size_t head = max * 2 / 3, tail = max - head;
    return text.substr(0, head) + L"\n[… " + std::to_wstring(text.size() - max) + L" characters cut …]\n" + text.substr(text.size() - tail);
}

} // namespace

// ---- Config -------------------------------------------------------------------------------------------------------

std::vector<ServerConfig> ParseServers(const std::string& mcpServersJson) {
    std::vector<ServerConfig> out;
    auto parsed = Json::parse(mcpServersJson);
    if (!parsed || !parsed->is_object()) return out;
    for (const auto& [name, v] : parsed->as_object()) {
        if (!v.is_object()) continue;
        ServerConfig s;
        s.name = Util::ToWide(name);
        s.command = Util::ToWide(v["command"].as_string());
        if (v["args"].is_array()) for (size_t i = 0; i < v["args"].size(); ++i) s.args.push_back(Util::ToWide(v["args"][i].as_string()));
        if (v["env"].is_object()) for (const auto& [k, val] : v["env"].as_object()) s.env.emplace_back(Util::ToWide(k), Util::ToWide(val.as_string()));
        s.cwd = Util::ToWide(v["cwd"].as_string());
        if (v["enabled"].is_bool()) s.enabled = v["enabled"].as_bool();
        if (v["disabled"].is_bool() && v["disabled"].as_bool()) s.enabled = false;   // Claude Desktop / OpenCode spelling
        const std::wstring trust = Util::ToLowerW(Util::ToWide(v["trust"].as_string()));
        if (trust == L"trusted") s.trust = L"trusted";
        if (v["allow"].is_array()) for (size_t i = 0; i < v["allow"].size(); ++i) s.allow.push_back(Util::ToWide(v["allow"][i].as_string()));
        if (v["only"].is_array()) for (size_t i = 0; i < v["only"].size(); ++i) s.only.push_back(Util::ToWide(v["only"][i].as_string()));
        if (v["timeout"].is_number()) s.timeoutSeconds = std::clamp(static_cast<int>(v["timeout"].as_double()), 5, 1800);
        const std::string type = v["type"].as_string();
        if (s.command.empty() || (!type.empty() && type != "stdio")) continue;   // only local (stdio) servers
        out.push_back(std::move(s));
    }
    return out;
}

std::string SerializeServers(const std::vector<ServerConfig>& servers) {
    Json::ObjectType root;
    for (const auto& s : servers) {
        Json::ObjectType o;
        o["command"] = Util::ToUtf8(s.command);
        Json::ArrayType args;
        for (const auto& a : s.args) args.emplace_back(Util::ToUtf8(a));
        o["args"] = Json(args);
        if (!s.env.empty()) {
            Json::ObjectType env;
            for (const auto& [k, v] : s.env) env[Util::ToUtf8(k)] = Util::ToUtf8(v);
            o["env"] = Json(env);
        }
        if (!s.cwd.empty()) o["cwd"] = Util::ToUtf8(s.cwd);
        o["enabled"] = s.enabled;
        o["trust"] = Util::ToUtf8(s.trust);
        if (!s.allow.empty()) { Json::ArrayType a; for (const auto& t : s.allow) a.emplace_back(Util::ToUtf8(t)); o["allow"] = Json(a); }
        if (!s.only.empty()) { Json::ArrayType a; for (const auto& t : s.only) a.emplace_back(Util::ToUtf8(t)); o["only"] = Json(a); }
        if (s.timeoutSeconds != 120) o["timeout"] = s.timeoutSeconds;
        root[Util::ToUtf8(s.name)] = Json(o);
    }
    return Json(root).serialize(false);
}

std::vector<ServerConfig> Servers() { return ParseServers(CurrentConfigJson()); }

std::wstring QualifiedName(const std::wstring& server, const std::wstring& tool) {
    auto clean = [](const std::wstring& s, bool keepDash) {
        std::wstring out;
        for (wchar_t c : s) {
            const wchar_t l = static_cast<wchar_t>(towlower(c));
            if ((l >= L'a' && l <= L'z') || (l >= L'0' && l <= L'9') || (keepDash && l == L'-')) out += l;
            else if (!out.empty() && out.back() != L'_') out += L'_';
        }
        while (!out.empty() && out.back() == L'_') out.pop_back();
        while (!out.empty() && out.front() == L'_') out.erase(0, 1);
        return out;
    };
    std::wstring s = clean(server, false), t = clean(tool, true);
    if (s.empty()) s = L"connector";
    if (t.empty()) t = L"tool";
    if (s.size() > 20) s = s.substr(0, 20);
    while (!s.empty() && s.back() == L'_') s.pop_back();
    if (s.size() + 2 + t.size() > 64) t = t.substr(0, 64 - 2 - s.size());
    return s + L"__" + t;
}

std::wstring ServerTitle(const std::wstring& server) {
    bool hasUpper = false;
    for (wchar_t c : server) hasUpper = hasUpper || iswupper(c);
    if (hasUpper) return server;   // "DaVinci Resolve" as written
    std::wstring out;
    bool start = true;
    for (wchar_t c : server) {
        if (c == L'_' || c == L'-' || c == L' ') { out += L' '; start = true; continue; }
        out += start ? static_cast<wchar_t>(towupper(c)) : c;
        start = false;
    }
    return out;
}

// ---- Tools --------------------------------------------------------------------------------------------------------

std::vector<ToolInfo> Tools() {
    std::lock_guard lock(g_snapMutex);
    if (g_testMode) return g_testTools;
    Refreshed();
    return g_snap.tools;
}

std::optional<ToolInfo> Find(const std::wstring& qualified) {
    if (qualified.find(L"__") == std::wstring::npos) return std::nullopt;   // built-in tool names never have "__"
    for (auto& t : Tools()) if (t.qualified == qualified) return t;
    return std::nullopt;
}

int Version() {
    std::lock_guard lock(g_snapMutex);
    if (!g_testMode) Refreshed();
    return g_snap.version;
}

std::string DefinitionsJson() {
    const std::vector<ToolInfo> tools = Tools();
    const int version = Version();
    {
        std::lock_guard lock(g_snapMutex);
        if (g_snap.definitionsVersion == version && !g_testMode) return g_snap.definitions;
    }
    Json::ArrayType arr;
    for (const auto& t : tools) {
        std::string desc = t.description;
        for (auto& c : desc) if (c == '\n' || c == '\r') c = ' ';
        if (desc.size() > 300) desc = desc.substr(0, 297) + "...";
        Json::ObjectType fn;
        fn["name"] = Util::ToUtf8(t.qualified);
        fn["description"] = "[" + Util::ToUtf8(ServerTitle(t.server)) + "] " + (desc.empty() ? t.title : desc);
        Json params(Json::ObjectType{});
        if (auto schema = Json::parse(t.inputSchema); schema && schema->is_object()) params = *schema;
        params.as_object().erase("$schema");
        params.as_object().erase("$id");
        params["type"] = "object";
        if (!params["properties"].is_object()) params["properties"] = Json(Json::ObjectType{});
        fn["parameters"] = params;
        Json::ObjectType tool;
        tool["type"] = "function";
        tool["function"] = Json(fn);
        arr.emplace_back(tool);
    }
    std::string json = Json(arr).serialize(false);
    std::lock_guard lock(g_snapMutex);
    g_snap.definitions = json;
    g_snap.definitionsVersion = version;
    return json;
}

// ---- Rules --------------------------------------------------------------------------------------------------------

void RememberPageText(const std::wstring& server, const std::wstring& text) {
    if (text.find(L"[ref=") == std::wstring::npos) return;
    std::vector<std::wstring> lines;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(start, end - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        lines.push_back(std::move(line));
        start = end + 1;
    }
    auto indentOf = [](const std::wstring& l) { return l.find_first_not_of(L' '); };
    std::map<std::wstring, std::wstring> found;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::wstring& l = lines[i];
        const size_t refPos = l.find(L"[ref=");
        if (refPos == std::wstring::npos) continue;
        const size_t refEnd = l.find(L']', refPos);
        if (refEnd == std::wstring::npos) continue;
        const std::wstring ref = l.substr(refPos + 5, refEnd - refPos - 5);
        // "- button "Send message" [ref=e12] [cursor=pointer]" / "- link [ref=e5]:" + child lines / "- generic [ref=e6]: Send"
        const size_t dash = l.find(L"- ");
        std::wstring head = l.substr(dash == std::wstring::npos ? 0 : dash + 2, refPos - (dash == std::wstring::npos ? 0 : dash + 2));
        std::wstring role = Util::TrimW(head.substr(0, head.find_first_of(L" \"")));
        std::wstring label;
        const size_t q1 = head.find(L'"'), q2 = head.rfind(L'"');
        if (q1 != std::wstring::npos && q2 > q1) label = head.substr(q1 + 1, q2 - q1 - 1);
        const size_t colon = l.find(L':', refEnd);
        if (colon != std::wstring::npos) label += L" " + Util::TrimW(l.substr(colon + 1));
        if (Util::TrimW(label).empty() && i + 1 < lines.size()) {   // the label is in the child lines
            const size_t base = indentOf(l);
            for (size_t k = i + 1; k < lines.size() && k <= i + 4; ++k) {
                const size_t ind = indentOf(lines[k]);
                if (ind == std::wstring::npos || base == std::wstring::npos || ind <= base) break;
                std::wstring child = lines[k];
                const size_t c1 = child.find(L'"'), c2 = child.rfind(L'"');
                if (c1 != std::wstring::npos && c2 > c1) child = child.substr(c1 + 1, c2 - c1 - 1);
                else if (const size_t cc = child.find(L':'); cc != std::wstring::npos) child = child.substr(cc + 1);
                label += L" " + Util::TrimW(child);
            }
        }
        found[ref] = Util::ToLowerW(role + L" " + Util::TrimW(label));
    }
    std::lock_guard lock(g_pageMutex);
    auto& labels = g_pageLabels[server];
    if (labels.size() + found.size() > 20000) labels.clear();
    for (auto& [ref, label] : found) labels[ref] = std::move(label);
}

namespace {
std::wstring LabelOfRef(const std::wstring& server, const std::wstring& ref) {
    std::lock_guard lock(g_pageMutex);
    auto s = g_pageLabels.find(server);
    if (s == g_pageLabels.end()) return {};
    auto r = s->second.find(ref);
    return r == s->second.end() ? std::wstring() : r->second;
}
} // namespace

Assessment Assess(const ToolInfo& tool, const std::string& argumentsJson) {
    const std::vector<std::wstring> tokens = Tokens(tool.tool);
    const std::set<std::wstring> tokenSet(tokens.begin(), tokens.end());
    const std::wstring lowerName = Util::ToLowerW(tool.tool);
    const std::wstring lowerDesc = Util::ToLowerW(Util::ToWide(tool.description));
    auto any = [&](std::initializer_list<const wchar_t*> words) {
        for (const wchar_t* w : words) if (tokenSet.count(w)) return true;
        return false;
    };

    // Full access to the PC: shells, terminals, "unsafe" code
    if (any({ L"shell", L"terminal", L"bash", L"powershell", L"pwsh", L"cmd", L"subprocess", L"unsafe", L"sudo" }) ||
        lowerName.find(L"run_command") != std::wstring::npos || lowerName.find(L"exec_command") != std::wstring::npos ||
        lowerName.find(L"execute_command") != std::wstring::npos || lowerName.find(L"run_process") != std::wstring::npos ||
        lowerDesc.find(L"full system access") != std::wstring::npos || lowerDesc.find(L"arbitrary command") != std::wstring::npos ||
        lowerDesc.find(L"shell command") != std::wstring::npos || lowerDesc.find(L"terminal command") != std::wstring::npos)
        return { Risk::FullAccess, L"it can run commands with full access to your PC" };

    static const std::set<std::wstring> readVerbs = { L"get", L"list", L"search", L"read", L"find", L"fetch", L"query", L"describe", L"show",
                                                      L"view", L"lookup", L"count", L"check", L"inspect", L"status", L"info", L"help" };
    const bool readName = !tokens.empty() && readVerbs.count(tokens.front());

    // Irreversible: the call clicks / submits something that does, the name says so, or (last) the connector says so
    auto args = Json::parse(argumentsJson.empty() ? std::string("{}") : argumentsJson);
    if (args && args->is_object()) {
        static const wchar_t* serious[] = { L"send", L"delete", L"remove", L"erase", L"trash", L"post", L"publish", L"pay", L"buy", L"purchase",
                                            L"order", L"checkout", L"submit", L"confirm", L"uninstall", L"reset", L"discard", L"sign out",
                                            L"log out", L"logout", L"transfer", L"accept", L"agree", L"share", L"upload", L"unsubscribe",
                                            L"empty", L"place order", L"book", L"subscribe", L"merge", L"deploy" };
        for (const auto& [k, v] : args->as_object()) {
            const std::wstring key = Util::ToLowerW(Util::ToWide(k));
            if ((key == L"submit" && ((v.is_bool() && v.as_bool()) || v.as_string() == "true")))
                return { Risk::Irreversible, L"it would press Enter to submit" };
            if ((key == L"key" || key == L"keys") && v.is_string()) {
                const std::wstring keyName = Util::ToLowerW(Util::ToWide(v.as_string()));
                if (keyName == L"enter" || keyName == L"return" || keyName.find(L"+enter") != std::wstring::npos)
                    return { Risk::Irreversible, L"Enter usually sends or confirms" };
            }
            if (key == L"accept" && ((v.is_bool() && v.as_bool()) || v.as_string() == "true"))
                return { Risk::Irreversible, L"it would confirm the page's dialog box (it may say “delete” or “pay”)" };
            if (!v.is_string()) continue;
            if (key == L"target" || key == L"ref") {
                // The element's real label from the page the connector showed, when the model gave a reference
                const std::wstring label = LabelOfRef(tool.server, Util::ToWide(v.as_string()));
                const std::wstring role = label.substr(0, label.find(L' '));
                const bool field = role == L"textbox" || role == L"searchbox" || role == L"combobox" || role == L"textarea";
                if (!label.empty() && !field) {
                    for (const wchar_t* w : serious) {
                        if (WholeWord(label, w)) {
                            std::wstring shown = label.substr(label.find(L' ') == std::wstring::npos ? 0 : label.find(L' ') + 1);
                            if (shown.size() > 40) shown = shown.substr(0, 40) + L"…";
                            return { Risk::Irreversible, L"it would click “" + shown + L"” (" + w + L")" };
                        }
                    }
                }
            }
            if (key != L"element" && key != L"target" && key != L"selector" && key != L"label" && key != L"button" && key != L"name" &&
                key != L"description" && key != L"title" && key != L"control")
                continue;
            const std::wstring value = Util::ToLowerW(Util::ToWide(v.as_string()));
            for (const wchar_t* w : serious) {
                if (WholeWord(value, w)) {
                    std::wstring shown = Util::ToWide(v.as_string());
                    if (shown.size() > 40) shown = shown.substr(0, 40) + L"…";
                    return { Risk::Irreversible, L"it would click “" + shown + L"” (" + w + L")" };
                }
            }
        }
    }
    if (!readName) {
        if (any({ L"upload", L"attach" }) || (any({ L"drop" }) && lowerDesc.find(L"file") != std::wstring::npos))
            return { Risk::Irreversible, L"it would upload your files" };   // "browser_drop": drops files onto the page
        if (any({ L"delete", L"remove", L"erase", L"destroy", L"drop", L"wipe", L"purge", L"uninstall", L"kill", L"terminate", L"revoke",
                  L"trash", L"unlink", L"rm", L"rmdir", L"overwrite", L"reset" }))
            return { Risk::Irreversible, L"it would delete or remove something" };
        if (any({ L"pay", L"purchase", L"buy", L"order", L"checkout", L"transfer", L"book", L"subscribe" }))
            return { Risk::Irreversible, L"it would buy, pay or sign up for something" };
        if (any({ L"send", L"post", L"publish", L"share", L"email", L"mail", L"message", L"reply", L"comment", L"invite", L"merge",
                  L"push", L"deploy", L"submit", L"tweet" }))
            return { Risk::Irreversible, L"it would send, post or share something" };
    }
    const bool code = !readName && any({ L"eval", L"evaluate", L"script", L"javascript", L"js", L"python", L"code", L"exec", L"execute", L"macro" });
    // Ordinary steps in an app's interface (browser: navigate, click, type, hover, tabs, resize...). Some connectors
    // (Playwright) flag every such step as destructive; what makes one irreversible is what it clicks or presses, which
    // the checks above already judged from the arguments and the element's real label.
    static const std::set<std::wstring> uiVerbs = { L"navigate", L"goto", L"go", L"back", L"forward", L"reload", L"click", L"tap", L"hover",
                                                    L"type", L"fill", L"form", L"select", L"press", L"key", L"scroll", L"drag", L"resize",
                                                    L"tabs", L"tab", L"close", L"wait", L"focus", L"dialog", L"emulate", L"mouse", L"zoom" };
    bool uiStep = false;
    for (const auto& t : tokens) uiStep = uiStep || uiVerbs.count(t);
    if (tool.destructiveKnown && tool.destructiveHint && !code && uiStep) return { Risk::Change, {} };
    if (tool.destructiveKnown && tool.destructiveHint) {
        // Only the connector's own flag says so: for a code tool that means "the script may change things in the app"
        Assessment a{ code ? Risk::Code : Risk::Irreversible,
                      code ? L"it runs code inside " + ServerTitle(tool.server) + L" that can change things there" : L"the connector marks it as destructive" };
        a.hintOnly = true;
        return a;
    }
    if (code) return { Risk::Code, L"it runs code inside " + ServerTitle(tool.server) };
    if (tool.readOnlyHint || readName || any({ L"snapshot", L"screenshot" }))
        return { Risk::Read, {} };
    return { Risk::Change, {} };
}

// ---- Listing and calling ------------------------------------------------------------------------------------------

RefreshResult Refresh(const std::wstring& server, int timeoutMs) {
    RefreshResult result;
    std::vector<ServerConfig> targets;
    for (auto& s : Servers()) if ((server.empty() && s.enabled) || s.name == server) targets.push_back(s);
    if (targets.empty()) { result.message = server.empty() ? L"No connectors are turned on." : L"There's no connector called " + server + L"."; return result; }
    Json cache = ReadCache();
    std::wstring messages;
    bool allOk = true;
    for (const auto& s : targets) {
        std::wstring error;
        auto conn = Connect(s, error, timeoutMs);
        std::wstring line = ServerTitle(s.name) + L": ";
        if (!conn) { line += error; allOk = false; }
        else {
            Json::ArrayType tools;
            std::string cursor;
            bool ok = true;
            for (int page = 0; page < 20; ++page) {
                Json::ObjectType params;
                if (!cursor.empty()) params["cursor"] = cursor;
                auto reply = conn->Request("tools/list", Json(params), timeoutMs, nullptr, error);
                if (!reply) { ok = false; break; }
                if ((*reply)["tools"].is_array()) for (size_t i = 0; i < (*reply)["tools"].size(); ++i) tools.push_back((*reply)["tools"][i]);
                cursor = (*reply)["nextCursor"].as_string();
                if (cursor.empty()) break;
            }
            if (!ok) { line += L"couldn't list its tools (" + error + L")"; allOk = false; }
            else {
                Json::ObjectType entry;
                entry["signature"] = Signature(s);
                entry["listed"] = static_cast<double>(std::time(nullptr));
                const size_t count = tools.size();
                entry["tools"] = Json(std::move(tools));
                cache[Util::ToUtf8(s.name)] = Json(entry);
                result.tools += static_cast<int>(count);
                line += std::to_wstring(count) + (count == 1 ? L" tool" : L" tools");
            }
        }
        messages += (messages.empty() ? L"" : L"; ") + line;
    }
    WriteCache(cache);
    result.ok = allOk;
    result.message = messages;
    return result;
}

void EnsureListed(int timeoutMs) {
    const Json cache = ReadCache();
    for (const auto& s : Servers()) {
        if (!s.enabled) continue;
        const std::string key = Util::ToUtf8(s.name);
        if (cache.contains(key) && cache[key]["signature"].as_string() == Signature(s)) continue;
        Refresh(s.name, timeoutMs);
    }
}

void EnsureListedAsync() {
    const Json cache = ReadCache();
    std::vector<std::wstring> missing;
    for (const auto& s : Servers()) {
        if (!s.enabled) continue;
        const std::string key = Util::ToUtf8(s.name);
        if (cache.contains(key) && cache[key]["signature"].as_string() == Signature(s)) continue;
        std::lock_guard lock(g_snapMutex);
        if (g_listingTried.insert(s.name + L"|" + Util::ToWide(Signature(s))).second) missing.push_back(s.name);
    }
    if (missing.empty()) return;
    std::thread([missing] { for (const auto& name : missing) Refresh(name, 60000); }).detach();
}

CallResult Call(const std::wstring& qualified, const std::string& argumentsJson, const std::atomic<bool>* cancel) {
    CallResult result;
    auto tool = Find(qualified);
    if (!tool) { result.text = L"There's no connector tool called " + qualified + L"."; return result; }
    auto server = ServerNamed(tool->server);
    if (!server) { result.text = L"The connector " + tool->server + L" was removed."; return result; }
    std::wstring error;
    auto conn = Connect(*server, error, 60000);
    if (!conn) { result.text = ServerTitle(server->name) + L" didn't start: " + error; return result; }

    Json::ObjectType params;
    params["name"] = Util::ToUtf8(tool->tool);
    auto args = Json::parse(argumentsJson.empty() ? std::string("{}") : argumentsJson);
    params["arguments"] = args && args->is_object() ? *args : Json(Json::ObjectType{});
    auto reply = conn->Request("tools/call", Json(params), server->timeoutSeconds * 1000, cancel, error);
    if (!reply) { result.text = ServerTitle(server->name) + L": " + error; return result; }

    std::wstring text;
    const Json& content = (*reply)["content"];
    for (size_t i = 0; content.is_array() && i < content.size(); ++i) {
        const Json& c = content[i];
        const std::string type = c["type"].as_string();
        if (type == "text") text += (text.empty() ? L"" : L"\n") + Util::ToWide(c["text"].as_string());
        else if (type == "image") {
            if (result.imageBase64.empty()) { result.imageBase64 = c["data"].as_string(); result.imageMime = c["mimeType"].as_string(); }
            text += (text.empty() ? L"" : L"\n") + std::wstring(L"[a picture]");
        } else if (type == "resource") {
            const Json& r = c["resource"];
            text += (text.empty() ? L"" : L"\n") + (r["text"].is_string() ? Util::ToWide(r["text"].as_string()) : L"[file " + Util::ToWide(r["uri"].as_string()) + L"]");
        } else if (type == "resource_link") {
            text += (text.empty() ? L"" : L"\n") + std::wstring(L"[link ") + Util::ToWide(c["uri"].as_string()) + L"]";
        }
    }
    if (text.empty() && (*reply)["structuredContent"].is_object()) text = Util::ToWide((*reply)["structuredContent"].serialize(false));
    if (text.empty()) text = L"(done, no output)";
    RememberPageText(server->name, text);   // before shortening: the model may use any reference it was shown
    result.text = Shorten(text, 12000);
    result.ok = !((*reply)["isError"].is_bool() && (*reply)["isError"].as_bool());
    return result;
}

int ListedToolCount(const std::wstring& server) {
    auto s = ServerNamed(server);
    if (!s) return -1;
    const Json cache = ReadCache();
    const std::string key = Util::ToUtf8(server);
    if (!cache.contains(key) || cache[key]["signature"].as_string() != Signature(*s) || !cache[key]["tools"].is_array()) return -1;
    return static_cast<int>(cache[key]["tools"].size());
}

bool ServerFromCommandLine(const std::wstring& commandLine, const std::vector<ServerConfig>& taken, ServerConfig& out) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(Util::TrimW(commandLine).c_str(), &argc);
    if (!argv || argc < 1 || Util::TrimW(commandLine).empty()) { if (argv) LocalFree(argv); return false; }
    ServerConfig s;
    s.command = argv[0];
    for (int i = 1; i < argc; ++i) s.args.push_back(argv[i]);
    LocalFree(argv);
    // A name from the package or program: "@playwright/mcp@latest" -> "playwright", "ResolveMCP.exe" -> "resolvemcp"
    std::wstring base = Util::ToLowerW(std::filesystem::path(s.command).stem().wstring());
    static const std::set<std::wstring> runners = { L"npx", L"uvx", L"node", L"python", L"python3", L"py", L"pnpm", L"bunx", L"deno", L"docker", L"cmd" };
    if (runners.count(base)) {
        for (const auto& a : s.args) {
            if (a.empty() || a[0] == L'-') continue;
            std::wstring pkg = Util::ToLowerW(a);
            std::replace(pkg.begin(), pkg.end(), L'\\', L'/');
            if (const size_t nm = pkg.rfind(L"node_modules/"); nm != std::wstring::npos) {
                // "...\node_modules\@playwright\mcp\cli.js" -> "@playwright/mcp", "...\node_modules\foo-mcp\dist\index.js" -> "foo-mcp"
                std::wstring rest = pkg.substr(nm + 13);
                const size_t first = rest.find(L'/');
                const size_t second = (rest[0] == L'@' && first != std::wstring::npos) ? rest.find(L'/', first + 1) : first;
                pkg = rest.substr(0, second);
            } else if (pkg[0] != L'@' && (pkg.find(L'/') != std::wstring::npos || pkg.find(L':') != std::wstring::npos)) {
                // A script path: its name, or its folder's when the file is a generic entry point ("server\index.js")
                std::filesystem::path p(pkg);
                std::wstring stem = p.stem().wstring();
                static const std::set<std::wstring> generic = { L"cli", L"index", L"main", L"server", L"app", L"run", L"start", L"__main__" };
                if (generic.count(stem)) {
                    p = p.parent_path();
                    while (!p.empty() && (p.filename() == L"dist" || p.filename() == L"build" || p.filename() == L"lib" || p.filename() == L"src" || p.filename() == L"bin"))
                        p = p.parent_path();
                    stem = p.filename().wstring();
                }
                pkg = stem;
            }
            if (pkg.empty()) break;   // a path we can't name: don't fall through to an option's value
            if (pkg[0] == L'@' && pkg.find(L'/') != std::wstring::npos) {   // "@scope/name@version"
                const std::wstring scope = pkg.substr(1, pkg.find(L'/') - 1);
                std::wstring name = pkg.substr(pkg.find(L'/') + 1);
                name = name.substr(0, name.find(L'@'));
                pkg = (name == L"mcp" || name == L"server" || name == L"cli" || name.empty()) ? scope : name;   // "@playwright/mcp" -> playwright
            } else {
                pkg = std::filesystem::path(pkg.substr(0, pkg.find(L'@'))).stem().wstring();
            }
            for (const wchar_t* cut : { L"-mcp-server", L"-mcp", L"mcp-server-", L"mcp-", L"server-" }) {
                const size_t p = pkg.find(cut);
                if (p != std::wstring::npos && pkg.size() > wcslen(cut)) pkg.erase(p, wcslen(cut));
            }
            if (!pkg.empty()) { base = pkg; break; }
        }
    }
    for (const wchar_t* suffix : { L"-mcp-server", L"_mcp_server", L"mcpserver", L"-mcp", L"_mcp", L"mcp" }) {   // "ResolveMCP" -> "resolve"
        const size_t n = wcslen(suffix);
        if (base.size() > n + 1 && base.compare(base.size() - n, n, suffix) == 0) { base.erase(base.size() - n); break; }
    }
    std::wstring name;
    for (wchar_t c : base) if (iswalnum(c) || c == L'-' || c == L'_') name += c;
    if (name.empty()) name = L"connector";
    std::wstring unique = name;
    for (int n = 2;; ++n) {
        bool clash = false;
        for (const auto& t : taken) clash = clash || Util::ToLowerW(t.name) == Util::ToLowerW(unique);
        if (!clash) break;
        unique = name + std::to_wstring(n);
    }
    s.name = unique;
    out = std::move(s);
    return true;
}

void StopIdle(int idleSeconds) {
    std::vector<std::shared_ptr<Connection>> stopping;
    {
        std::lock_guard lock(g_connMutex);
        const ULONGLONG now = GetTickCount64();
        for (auto it = g_connections.begin(); it != g_connections.end();) {
            if (!it->second->Alive() || now - it->second->lastUsed > static_cast<ULONGLONG>(idleSeconds) * 1000) {
                stopping.push_back(it->second);
                it = g_connections.erase(it);
            } else {
                ++it;
            }
        }
    }
    stopping.clear();   // destructors stop the processes (outside the lock)
}

void StopAll() {
    std::map<std::wstring, std::shared_ptr<Connection>> all;
    {
        std::lock_guard lock(g_connMutex);
        all.swap(g_connections);
    }
    all.clear();
    g_reaperCv.notify_all();
}

int RunningCount() {
    std::lock_guard lock(g_connMutex);
    return static_cast<int>(g_connections.size());
}

std::vector<ServerConfig> FindInOtherApps() {
    std::vector<ServerConfig> found;
    std::set<std::wstring> names;
    auto addFrom = [&](const Json& servers) {
        if (!servers.is_object()) return;
        for (const auto& s : ParseServers(servers.serialize(false))) {
            const std::wstring stem = Util::ToLowerW(std::filesystem::path(s.command).stem().wstring());
            if (stem == L"wincast") continue;   // Wincast itself
            if (names.insert(Util::ToLowerW(s.name)).second) found.push_back(s);
        }
    };
    auto readJson = [](const std::wstring& path) -> std::optional<Json> {
        std::ifstream in(std::filesystem::path(path), std::ios::binary);
        if (!in) return std::nullopt;
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return Json::parse(body);
    };
    if (auto j = readJson(EnvVar(L"USERPROFILE") + L"\\.claude.json"); j && j->is_object()) {
        addFrom((*j)["mcpServers"]);
        if ((*j)["projects"].is_object()) for (const auto& [k, p] : (*j)["projects"].as_object()) addFrom(p["mcpServers"]);
    }
    if (auto j = readJson(EnvVar(L"APPDATA") + L"\\Claude\\claude_desktop_config.json"); j && j->is_object()) addFrom((*j)["mcpServers"]);
    return found;
}

void SetToolsForTests(std::vector<ToolInfo> tools) {
    std::lock_guard lock(g_snapMutex);
    g_testMode = !tools.empty();
    g_testTools = std::move(tools);
    ++g_snap.version;
    g_snap.definitionsVersion = -1;
    g_snap.configJson = "\x01";   // rebuild from the real config when tests end
}

void SetCacheFileForTests(const std::wstring& path) {
    {
        std::lock_guard lock(g_cacheMutex);
        g_cacheFileOverride = path;
        ++g_cacheGeneration;
    }
}

std::string CommandLineForTests(const ServerConfig& server) {
    const std::wstring program = ResolveProgram(server.command);
    return Util::ToUtf8(BuildCommandLine(server, program.empty() ? server.command : program));
}

} // namespace Wincast::Engine::McpClient
