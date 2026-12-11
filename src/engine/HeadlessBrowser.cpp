#include "engine/HeadlessBrowser.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

namespace Wincast::Engine::HeadlessBrowser {

using Util::JsonValue;

namespace {
std::string LowerA(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string TrimA(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
} // namespace

bool NeedsRendering(const std::string& html, const std::wstring& text) {
    const std::string low = LowerA(html.substr(0, 600000));
    if (low.find("<script") == std::string::npos) return false;   // nothing would change once scripts ran
    if (text.size() < 400) return true;                           // an empty shell the scripts fill in
    if (text.size() > 3000) return false;                         // a real page (its footer may still mention JavaScript)
    std::wstring t = text;
    for (auto& c : t) c = static_cast<wchar_t>(std::towlower(c));
    for (const wchar_t* ask : { L"enable javascript", L"javascript is required", L"requires javascript", L"turn on javascript",
                                L"javascript is disabled", L"javascript to run this app", L"needs javascript" }) {
        if (t.find(ask) != std::wstring::npos) return true;
    }
    return false;
}

bool ParseActivePort(const std::string& file, int& port, std::wstring& path) {
    const size_t nl = file.find('\n');
    if (nl == std::string::npos) return false;
    const std::string first = TrimA(file.substr(0, nl));
    std::string second = file.substr(nl + 1);
    if (const size_t end = second.find('\n'); end != std::string::npos) second = second.substr(0, end);
    second = TrimA(second);
    if (first.empty() || first.size() > 5 || !std::all_of(first.begin(), first.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    const int p = std::atoi(first.c_str());
    if (p <= 0 || p > 65535 || second.rfind("/devtools/browser/", 0) != 0 || second.find_first_of(" \t?#") != std::string::npos) return false;
    port = p;
    path = Util::ToWide(second);
    return true;
}

namespace {

constexpr ULONGLONG kIdleMs = 120000;          // closed after two minutes unused
constexpr size_t kMaxHtml = 4 * 1024 * 1024;

// Never destroyed: the idle watcher may still be asleep while Wincast exits
struct Browser {
    std::mutex m;
    HANDLE job = nullptr;
    HANDLE process = nullptr;
    int port = 0;
    std::wstring path;
    int active = 0;
    ULONGLONG lastUse = 0;
    bool watching = false;
    bool looked = false;
    std::wstring exe;
};
Browser& B() {
    static Browser* b = new Browser;
    return *b;
}

std::wstring FindExe() {
    for (const wchar_t* name : { L"msedge.exe", L"chrome.exe" }) {
        const std::wstring key = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + name;
        for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) {
            wchar_t value[MAX_PATH] = {};
            DWORD size = sizeof(value);
            if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) {
                std::wstring p = value;
                if (p.size() > 1 && p.front() == L'"') p = p.substr(1, p.find(L'"', 1) - 1);
                if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
            }
        }
    }
    for (const wchar_t* var : { L"ProgramFiles(x86)", L"ProgramFiles" }) {
        wchar_t base[MAX_PATH] = {};
        if (!GetEnvironmentVariableW(var, base, MAX_PATH)) continue;
        const std::wstring p = std::wstring(base) + L"\\Microsoft\\Edge\\Application\\msedge.exe";
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
    }
    return {};
}

const std::wstring& ExeLocked() {
    Browser& b = B();
    if (!b.looked) {
        b.exe = FindExe();
        b.looked = true;
    }
    return b.exe;
}

std::wstring ProfileDir() { return Util::GetLocalDataDir() + L"\\Browser"; }

void StopLocked() {
    Browser& b = B();
    if (b.job) {
        TerminateJobObject(b.job, 0);
        CloseHandle(b.job);
        b.job = nullptr;
    }
    if (b.process) {
        CloseHandle(b.process);
        b.process = nullptr;
    }
    b.port = 0;
    b.path.clear();
}

bool RunningLocked() {
    Browser& b = B();
    return b.process && b.port > 0 && WaitForSingleObject(b.process, 0) == WAIT_TIMEOUT;
}

void WatchIdleLocked() {
    Browser& b = B();
    if (b.watching) return;
    b.watching = true;
    std::thread([] {
        for (;;) {
            Sleep(2000);
            Browser& b = B();
            std::lock_guard<std::mutex> lock(b.m);
            if (!b.process) { b.watching = false; return; }
            if (b.active == 0 && GetTickCount64() - b.lastUse > kIdleMs) {
                StopLocked();
                b.watching = false;
                return;
            }
        }
    }).detach();
}

bool StartLocked(std::wstring& error) {
    StopLocked();
    Browser& b = B();
    const std::wstring exe = ExeLocked();
    if (exe.empty()) { error = L"There's no Edge or Chrome to read pages that need scripts with."; return false; }
    const std::wstring dir = ProfileDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::wstring portFile = dir + L"\\DevToolsActivePort";
    DeleteFileW(portFile.c_str());

    std::wstring cmd = L"\"" + exe + L"\" --headless=new --user-data-dir=\"" + dir + L"\" --remote-debugging-port=0 --no-first-run "
                       L"--no-default-browser-check --disable-extensions --disable-sync --disable-background-networking "
                       L"--disable-component-update --disable-default-apps --disable-features=Translate,MediaRouter "
                       L"--mute-audio --disable-gpu --hide-scrollbars --window-size=1280,900 about:blank";
    b.job = CreateJobObjectW(nullptr, nullptr);
    if (b.job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;   // never outlives Wincast
        SetInformationJobObject(b.job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        error = L"Couldn't start the headless browser.";
        StopLocked();
        return false;
    }
    if (b.job && !AssignProcessToJobObject(b.job, pi.hProcess)) {   // without the job it could outlive Wincast: don't run it
        TerminateProcess(pi.hProcess, 0);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        error = L"Couldn't start the headless browser safely.";
        StopLocked();
        return false;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    b.process = pi.hProcess;

    // Ready once it has written its port (a few hundred milliseconds; at most 10 s)
    for (int i = 0; i < 100; ++i) {
        std::ifstream f(portFile, std::ios::binary);
        if (f) {
            std::stringstream ss;
            ss << f.rdbuf();
            int port = 0;
            std::wstring path;
            if (ParseActivePort(ss.str(), port, path)) {
                b.port = port;
                b.path = path;
                b.lastUse = GetTickCount64();
                WatchIdleLocked();
                return true;
            }
        }
        if (WaitForSingleObject(b.process, 0) != WAIT_TIMEOUT) break;
        Sleep(100);
    }
    error = L"The headless browser didn't start.";
    StopLocked();
    return false;
}

// One WebSocket to the browser (DevTools protocol). Abort() from another thread ends a Receive that waits.
class Socket {
public:
    ~Socket() { Abort(); }
    bool Open(int port, const std::wstring& path) {
        session_ = WinHttpOpen(L"Wincast", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session_) return false;
        connect_ = WinHttpConnect(session_, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0);
        if (!connect_) return false;
        HINTERNET req = WinHttpOpenRequest(connect_, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!req) return false;
        bool ok = WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
                  WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                  WinHttpReceiveResponse(req, nullptr);
        DWORD status = 0, size = sizeof(status);
        if (ok) ok = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                         WINHTTP_NO_HEADER_INDEX) && status == 101;
        HINTERNET ws = ok ? WinHttpWebSocketCompleteUpgrade(req, 0) : nullptr;
        WinHttpCloseHandle(req);
        std::lock_guard<std::mutex> lock(m_);
        if (aborted_) {
            if (ws) WinHttpCloseHandle(ws);
            return false;
        }
        ws_ = ws;
        return ws_ != nullptr;
    }
    bool Send(const std::string& text) {
        HINTERNET ws = Handle();
        return ws && WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, const_cast<char*>(text.data()),
                                          static_cast<DWORD>(text.size())) == NO_ERROR;
    }
    bool Receive(std::string& message) {
        message.clear();
        std::string buf(64 * 1024, '\0');
        for (;;) {
            HINTERNET ws = Handle();
            if (!ws) return false;
            DWORD read = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
            if (WinHttpWebSocketReceive(ws, buf.data(), static_cast<DWORD>(buf.size()), &read, &type) != NO_ERROR) return false;
            if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
            message.append(buf.data(), read);
            if (message.size() > kMaxHtml * 2) return false;
            if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) return true;
        }
    }
    void Abort() {
        std::lock_guard<std::mutex> lock(m_);
        aborted_ = true;
        if (ws_) WinHttpCloseHandle(ws_);
        if (connect_) WinHttpCloseHandle(connect_);
        if (session_) WinHttpCloseHandle(session_);
        ws_ = connect_ = session_ = nullptr;
    }

private:
    HINTERNET Handle() {
        std::lock_guard<std::mutex> lock(m_);
        return aborted_ ? nullptr : ws_;
    }
    std::mutex m_;
    HINTERNET session_ = nullptr, connect_ = nullptr, ws_ = nullptr;
    bool aborted_ = false;
};

// The DevTools conversation on one socket: commands by id, the events it needs on the way
class DevTools {
public:
    explicit DevTools(Socket& s) : s_(s) {}
    std::optional<JsonValue> Call(const std::string& method, JsonValue::ObjectType params, const std::string& session, std::wstring& error) {
        const int id = ++id_;
        JsonValue::ObjectType msg;
        msg["id"] = JsonValue(id);
        msg["method"] = JsonValue(method);
        msg["params"] = JsonValue(std::move(params));
        if (!session.empty()) msg["sessionId"] = JsonValue(session);
        if (!s_.Send(JsonValue(std::move(msg)).serialize(false))) { error = L"The headless browser stopped answering."; return std::nullopt; }
        std::string raw;
        while (s_.Receive(raw)) {
            auto j = JsonValue::parse(raw);
            if (!j) continue;
            Note(*j);
            if ((*j)["id"].is_number() && (*j)["id"].as_int() == id) {
                if ((*j)["error"].is_object()) {
                    error = Util::ToWide((*j)["error"]["message"].as_string("The page couldn't be opened."));
                    return std::nullopt;
                }
                return (*j)["result"];
            }
        }
        error = L"The page took too long.";
        return std::nullopt;
    }
    // Until the page has loaded (or the socket is aborted at the deadline)
    bool WaitForLoad() {
        std::string raw;
        while (!loaded_) {
            if (!s_.Receive(raw)) return false;
            if (auto j = JsonValue::parse(raw)) Note(*j);
        }
        return true;
    }
    std::string page;   // the tab's session

private:
    void Note(const JsonValue& j) {
        const std::string& method = j["method"].as_string();
        if (method.empty()) return;
        if (method == "Page.loadEventFired" && j["sessionId"].as_string() == page) loaded_ = true;
        // A dialog would hold the page's scripts up: dismissed (nobody is there to answer it)
        if (method == "Page.javascriptDialogOpening" && !page.empty()) {
            JsonValue::ObjectType p;
            p["accept"] = JsonValue(false);
            JsonValue::ObjectType msg;
            msg["id"] = JsonValue(++id_);
            msg["method"] = JsonValue("Page.handleJavaScriptDialog");
            msg["params"] = JsonValue(std::move(p));
            msg["sessionId"] = JsonValue(page);
            s_.Send(JsonValue(std::move(msg)).serialize(false));
        }
    }
    Socket& s_;
    int id_ = 0;
    bool loaded_ = false;
};

std::optional<JsonValue> Evaluate(DevTools& dt, const std::string& expression, std::wstring& error) {
    JsonValue::ObjectType p;
    p["expression"] = JsonValue(expression);
    p["returnByValue"] = JsonValue(true);
    auto r = dt.Call("Runtime.evaluate", std::move(p), dt.page, error);
    if (!r) return std::nullopt;
    return (*r)["result"]["value"];
}

} // namespace

bool Available() {
    std::lock_guard<std::mutex> lock(B().m);
    return !ExeLocked().empty();
}

bool Running() {
    std::lock_guard<std::mutex> lock(B().m);
    return RunningLocked();
}

void Shutdown() {
    std::lock_guard<std::mutex> lock(B().m);
    StopLocked();
}

Rendered Render(const std::wstring& url, int timeoutMs, Util::CancelToken* token) {
    Rendered out;
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(std::max(1000, timeoutMs));
    // The browser: started if it isn't running (or died); counted as busy, so the idle watcher leaves it alone
    std::unique_ptr<Socket> holder;
    int port = 0;
    std::wstring path;
    for (int attempt = 0; attempt < 2 && !holder; ++attempt) {
        {
            std::lock_guard<std::mutex> lock(B().m);
            if (attempt > 0 || !RunningLocked()) {
                if (!StartLocked(out.error)) return out;
            }
            port = B().port;
            path = B().path;
        }
        auto s = std::make_unique<Socket>();
        if (s->Open(port, path)) holder = std::move(s);
    }
    if (!holder) { out.error = L"Couldn't talk to the headless browser."; return out; }
    Socket& socket = *holder;
    {
        std::lock_guard<std::mutex> lock(B().m);
        ++B().active;
    }
    struct Busy {
        ~Busy() {
            std::lock_guard<std::mutex> lock(B().m);
            --B().active;
            B().lastUse = GetTickCount64();
        }
    } busy;

    // The deadline and the user's Stop end any wait on the socket
    std::atomic<bool> finished{false};
    std::thread watch([&] {
        while (!finished) {
            if (GetTickCount64() > deadline || (token && token->IsCancelled())) {
                socket.Abort();
                return;
            }
            Sleep(50);
        }
    });
    struct Join {
        std::atomic<bool>& finished;
        std::thread& t;
        ~Join() { finished = true; if (t.joinable()) t.join(); }
    } join{ finished, watch };

    DevTools dt(socket);
    std::wstring error;
    {
        JsonValue::ObjectType p;
        p["behavior"] = JsonValue("deny");   // a page never saves files through it
        dt.Call("Browser.setDownloadBehavior", std::move(p), "", error);
        error.clear();
    }
    std::string target;
    {
        JsonValue::ObjectType p;
        p["url"] = JsonValue("about:blank");
        auto r = dt.Call("Target.createTarget", std::move(p), "", error);
        if (!r) { out.error = error; return out; }
        target = (*r)["targetId"].as_string();
    }
    struct CloseTab {   // the tab goes, however this ends (on a fresh socket if this one was aborted at the deadline)
        DevTools& dt;
        std::string& target;
        int port;
        const std::wstring& path;
        ~CloseTab() {
            if (target.empty()) return;
            JsonValue::ObjectType p;
            p["targetId"] = JsonValue(target);
            std::wstring failed;
            if (dt.Call("Target.closeTarget", p, "", failed)) return;
            Socket fresh;   // sent without waiting for the answer: a stuck browser can't hold this up
            JsonValue::ObjectType msg;
            msg["id"] = JsonValue(1);
            msg["method"] = JsonValue("Target.closeTarget");
            msg["params"] = JsonValue(std::move(p));
            if (fresh.Open(port, path)) fresh.Send(JsonValue(std::move(msg)).serialize(false));
        }
    } closeTab{ dt, target, port, path };
    {
        JsonValue::ObjectType p;
        p["targetId"] = JsonValue(target);
        p["flatten"] = JsonValue(true);
        auto r = dt.Call("Target.attachToTarget", std::move(p), "", error);
        if (!r) { out.error = error; return out; }
        dt.page = (*r)["sessionId"].as_string();
    }
    if (!dt.Call("Page.enable", {}, dt.page, error)) { out.error = error; return out; }
    {
        JsonValue::ObjectType p;
        p["url"] = JsonValue(Util::ToUtf8(url));
        auto r = dt.Call("Page.navigate", std::move(p), dt.page, error);
        if (!r) { out.error = error; return out; }
        if (const std::string& failed = (*r)["errorText"].as_string(); !failed.empty()) {
            out.error = L"The page couldn't be opened (" + Util::ToWide(failed) + L").";
            return out;
        }
    }
    if (!dt.WaitForLoad()) { out.error = L"The page took too long to load."; return out; }
    // Its scripts fill the page in after it loads: read once the text has stopped growing (or after 4 s)
    long long lastLength = -1;
    int same = 0;
    const ULONGLONG settleUntil = std::min(deadline - 500, GetTickCount64() + 4000);
    while (GetTickCount64() < settleUntil) {
        auto len = Evaluate(dt, "document.body ? document.body.innerText.length : 0", error);
        if (!len) break;
        const long long n = len->as_int64();
        same = n > 0 && n == lastLength ? same + 1 : 0;
        if (same >= 2) break;
        lastLength = n;
        Sleep(300);
    }
    auto html = Evaluate(dt, "document.documentElement ? document.documentElement.outerHTML : ''", error);
    if (!html || !html->is_string()) { out.error = error.empty() ? L"The page had nothing to read." : error; return out; }
    out.html = html->as_string();
    if (out.html.size() > kMaxHtml) out.html.resize(kMaxHtml);
    if (auto title = Evaluate(dt, "document.title", error); title && title->is_string()) out.title = Util::ToWide(title->as_string());
    out.ok = true;
    return out;
}

} // namespace Wincast::Engine::HeadlessBrowser
