#include "engine/ProjectRun.h"
#include "engine/ScreenCapture.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace Wincast::Engine::ProjectRun {

namespace {

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE v) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset(HANDLE v = nullptr) {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = v;
    }
    HANDLE release() { HANDLE v = h; h = nullptr; return v; }
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
};

// The user's environment minus secrets (keys, tokens, passwords, cookies)
std::vector<wchar_t> SafeEnvironment() {
    std::vector<wchar_t> env;
    LPWCH block = GetEnvironmentStringsW();
    static const wchar_t* secretWords[] = { L"KEY", L"TOKEN", L"SECRET", L"PASSWORD", L"PASSWD", L"CREDENTIAL", L"AUTH", L"COOKIE" };
    for (LPWCH p = block; p && *p; p += wcslen(p) + 1) {
        std::wstring entry = p;
        const size_t eq = entry.find(L'=', 1);
        std::wstring upper = entry.substr(0, eq);
        for (auto& c : upper) c = static_cast<wchar_t>(towupper(c));
        bool secret = false;
        for (const wchar_t* w : secretWords) secret = secret || upper.find(w) != std::wstring::npos;
        if (secret) continue;
        env.insert(env.end(), entry.begin(), entry.end());
        env.push_back(L'\0');
    }
    if (block) FreeEnvironmentStringsW(block);
    for (const std::wstring extra : { std::wstring(L"WINCAST_AI=1"), std::wstring(L"POWERSHELL_TELEMETRY_OPTOUT=1"), std::wstring(L"GIT_TERMINAL_PROMPT=0") }) {
        env.insert(env.end(), extra.begin(), extra.end());
        env.push_back(L'\0');
    }
    env.push_back(L'\0');
    return env;
}

std::wstring PowerShellPath() {
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    return std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
}

std::wstring CmdPath() {
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    return std::wstring(sys) + L"\\cmd.exe";
}

std::wstring Encode(const std::wstring& script) {
    std::vector<uint8_t> bytes(script.size() * 2);
    for (size_t i = 0; i < script.size(); ++i) {
        bytes[i * 2] = static_cast<uint8_t>(script[i] & 0xFF);
        bytes[i * 2 + 1] = static_cast<uint8_t>((script[i] >> 8) & 0xFF);
    }
    return Util::ToWide(ScreenCapture::Base64(bytes));
}

std::wstring SingleQuoted(const std::wstring& s) {
    std::wstring out = L"'";
    for (wchar_t c : s) { out += c; if (c == L'\'') out += L'\''; }
    return out + L"'";
}

std::wstring CommandLineFor(const std::wstring& command, const std::wstring& cwd, Shell shell, std::wstring& error) {
    switch (shell) {
        case Shell::PowerShell: {
            const std::wstring script =
                L"$ProgressPreference='SilentlyContinue'; [Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
                L"$OutputEncoding=[System.Text.Encoding]::UTF8; Set-Location -LiteralPath " + SingleQuoted(cwd) + L"\n"
                L"$global:LASTEXITCODE = 0\n" + command +
                L"\nif (-not $?) { exit 1 }\nif ($LASTEXITCODE) { exit $LASTEXITCODE }\n";
            return L"\"" + PowerShellPath() + L"\" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + Encode(script);
        }
        case Shell::Cmd:
            return L"\"" + CmdPath() + L"\" /d /s /c \"chcp 65001>nul & " + command + L"\"";
        case Shell::Bash: {
            const std::wstring bash = BashPath();
            if (bash.empty()) { error = L"Git Bash isn't installed; use PowerShell or cmd"; return {}; }
            return QuoteArg(bash) + L" -lc " + QuoteArg(command);
        }
    }
    return {};
}

// Creates the process suspended inside a job and starts it; the read end of its output pipe is returned
bool Launch(const std::wstring& commandLine, const std::wstring& cwd, Handle& process, Handle& job, Handle& readEnd, std::wstring& error) {
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE outRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) { error = L"couldn't make a pipe"; return false; }
    readEnd.reset(outRead);
    Handle writeEnd(outWrite);
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    Handle nul(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
    std::vector<wchar_t> env = SafeEnvironment();
    std::wstring cmd = commandLine;

    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul.h;
    si.hStdOutput = outWrite;
    si.hStdError = outWrite;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                        env.data(), cwd.c_str(), &si, &pi)) {
        error = L"Windows wouldn't start it (error " + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    process.reset(pi.hProcess);
    Handle thread(pi.hThread);
    job.reset(CreateJobObjectW(nullptr, nullptr));
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_JOB_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit = 256;   // builds start many compilers
        limits.JobMemoryLimit = 16ull * 1024 * 1024 * 1024;
        SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        JOBOBJECT_BASIC_UI_RESTRICTIONS ui = {};
        ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_EXITWINDOWS |
                                 JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_DESKTOP;
        SetInformationJobObject(job.h, JobObjectBasicUIRestrictions, &ui, sizeof(ui));
    }
    if (!job || !AssignProcessToJobObject(job.h, process.h)) {
        TerminateProcess(process.h, 1);
        error = L"couldn't put it in a job, so nothing was run";
        return false;
    }
    ResumeThread(thread.h);
    return true;
}

// "\r\n" and lone "\r" (progress bars) -> lines
std::wstring Tidy(const std::string& bytes) {
    const std::wstring text = Util::ToWide(bytes);
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') { if (i + 1 < text.size() && text[i + 1] == L'\n') continue; out += L'\n'; }
        else out += text[i];
    }
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ')) out.pop_back();
    return out;
}

// ---- Background commands ----
struct Background {
    std::wstring command;
    Handle process, job, readEnd;
    std::mutex m;
    std::string buffer;         // the last 4 MB
    size_t readUpTo = 0;        // how much of `buffer` the model has seen
    size_t dropped = 0;         // bytes dropped from the front
    std::thread pump;
    std::atomic<bool> done{ false };
    ~Background() {
        if (job) TerminateJobObject(job.h, 1);   // its output pipe closes, so the pump ends
        if (pump.joinable()) {
            if (pump.get_id() == std::this_thread::get_id()) pump.detach();
            else pump.join();
        }
    }
};
std::mutex g_bgMutex;
std::map<int, std::shared_ptr<Background>> g_bg;
int g_nextId = 1;
constexpr size_t kBgKeep = 4 * 1024 * 1024;

} // namespace

std::optional<Shell> ShellFromName(const std::wstring& name) {
    const std::wstring n = Util::ToLowerW(Util::TrimW(name));
    if (n.empty() || n == L"powershell" || n == L"pwsh" || n == L"ps") return Shell::PowerShell;
    if (n == L"cmd" || n == L"cmd.exe") return Shell::Cmd;
    if (n == L"bash" || n == L"sh" || n == L"git bash") return Shell::Bash;
    return std::nullopt;
}

std::wstring BashPath() {
    for (const wchar_t* var : { L"ProgramW6432", L"ProgramFiles", L"LOCALAPPDATA" }) {
        wchar_t buf[MAX_PATH] = {};
        const DWORD n = GetEnvironmentVariableW(var, buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) continue;
        std::wstring base(buf, n);
        for (const wchar_t* tail : { L"\\Git\\bin\\bash.exe", L"\\Programs\\Git\\bin\\bash.exe" }) {
            const std::wstring p = base + tail;
            if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
        }
    }
    return {};
}

std::wstring QuoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (size_t i = 0;; ++i) {
        size_t slashes = 0;
        while (i < arg.size() && arg[i] == L'\\') { ++slashes; ++i; }
        if (i == arg.size()) { out.append(slashes * 2, L'\\'); break; }
        if (arg[i] == L'"') { out.append(slashes * 2 + 1, L'\\'); out += L'"'; }
        else { out.append(slashes, L'\\'); out += arg[i]; }
    }
    return out + L"\"";
}

std::wstring HeadTail(const std::wstring& text, size_t maxChars) {
    if (text.size() <= maxChars) return text;
    const size_t head = maxChars * 3 / 10, tail = maxChars - head;
    return text.substr(0, head) + L"\n[… " + std::to_wstring(text.size() - head - tail) + L" characters cut …]\n" + text.substr(text.size() - tail);
}

Result Run(const std::wstring& command, const std::wstring& cwd, Shell shell, int timeoutSeconds, const std::atomic<bool>* cancel, bool background) {
    Result result;
    if (Util::TrimW(command).empty()) { result.error = L"no command given"; return result; }
    if (command.size() > 16000) { result.error = L"the command is too long; write a script file first"; return result; }
    const DWORD a = GetFileAttributesW(cwd.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) { result.error = L"the folder is missing"; return result; }
    const std::wstring cmd = CommandLineFor(command, cwd, shell, result.error);
    if (cmd.empty()) return result;

    if (background) {
        auto bg = std::make_shared<Background>();
        bg->command = command;
        if (!Launch(cmd, cwd, bg->process, bg->job, bg->readEnd, result.error)) return result;
        result.started = true;
        std::weak_ptr<Background> weak = bg;
        HANDLE read = bg->readEnd.h;
        bg->pump = std::thread([weak, read]() {
            char chunk[8192];
            DWORD got = 0;
            while (ReadFile(read, chunk, sizeof(chunk), &got, nullptr) && got > 0) {
                auto b = weak.lock();
                if (!b) return;
                std::lock_guard lock(b->m);
                b->buffer.append(chunk, got);
                if (b->buffer.size() > kBgKeep + kBgKeep / 4) {
                    const size_t cut = b->buffer.size() - kBgKeep;
                    b->buffer.erase(0, cut);
                    b->dropped += cut;
                    b->readUpTo = b->readUpTo > cut ? b->readUpTo - cut : 0;
                }
            }
            if (auto b = weak.lock()) b->done = true;
        });
        std::lock_guard lock(g_bgMutex);
        result.backgroundId = g_nextId++;
        g_bg[result.backgroundId] = bg;
        return result;
    }

    Handle process, job, readEnd;
    if (!Launch(cmd, cwd, process, job, readEnd, result.error)) return result;
    result.started = true;
    timeoutSeconds = std::clamp(timeoutSeconds, 5, kMaxTimeoutSeconds);
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutSeconds) * 1000;
    std::string head, tail;
    size_t total = 0;
    char chunk[8192];
    auto drain = [&]() {
        DWORD avail = 0;
        while (PeekNamedPipe(readEnd.h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (!ReadFile(readEnd.h, chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) return;
            total += got;
            if (head.size() < 262144) {
                const size_t take = std::min<size_t>(262144 - head.size(), got);
                head.append(chunk, take);
                if (take < got) tail.append(chunk + take, got - take);
            } else {
                tail.append(chunk, got);
            }
            if (tail.size() > 524288) tail.erase(0, tail.size() - 262144);
        }
    };
    for (;;) {
        drain();
        if (WaitForSingleObject(process.h, 50) == WAIT_OBJECT_0) { drain(); break; }
        if (cancel && *cancel) { result.cancelled = true; break; }
        if (GetTickCount64() > deadline) { result.timedOut = true; break; }
    }
    TerminateJobObject(job.h, 1);   // anything it left running
    GetExitCodeProcess(process.h, &result.exitCode);
    if (tail.size() > 262144) tail.erase(0, tail.size() - 262144);
    std::string all = head;
    if (!tail.empty()) {
        if (total > head.size() + tail.size()) all += "\n[… output cut …]\n";
        all += tail;
    }
    result.output = HeadTail(Tidy(all), kModelChars);
    return result;
}

Status Output(int id) {
    Status s;
    std::shared_ptr<Background> bg;
    {
        std::lock_guard lock(g_bgMutex);
        auto it = g_bg.find(id);
        if (it == g_bg.end()) return s;
        bg = it->second;
    }
    s.found = true;
    s.command = bg->command;
    s.running = WaitForSingleObject(bg->process.h, 0) == WAIT_TIMEOUT;
    if (!s.running) GetExitCodeProcess(bg->process.h, &s.exitCode);
    std::lock_guard lock(bg->m);
    s.output = HeadTail(Tidy(bg->buffer.substr(bg->readUpTo)), kModelChars);
    bg->readUpTo = bg->buffer.size();
    return s;
}

bool Stop(int id) {
    std::shared_ptr<Background> bg;
    {
        std::lock_guard lock(g_bgMutex);
        auto it = g_bg.find(id);
        if (it == g_bg.end()) return false;
        bg = it->second;
        g_bg.erase(it);
    }
    TerminateJobObject(bg->job.h, 1);
    if (bg->pump.joinable()) bg->pump.join();   // the pipe closes with the processes
    return true;
}

void StopAll() {
    for (int id : Running()) Stop(id);
}

std::vector<int> Running() {
    std::vector<int> out;
    std::lock_guard lock(g_bgMutex);
    for (auto& [id, bg] : g_bg) out.push_back(id);
    return out;
}

bool Capture(const std::wstring& commandLine, const std::wstring& cwd, int timeoutMs, std::wstring& output, DWORD* exitCode) {
    Handle process, job, readEnd;
    std::wstring error;
    if (!Launch(commandLine, cwd, process, job, readEnd, error)) { output = error; return false; }
    std::string bytes;
    char chunk[8192];
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(std::max(timeoutMs, 100));
    bool finished = false;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(readEnd.h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (!ReadFile(readEnd.h, chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
            if (bytes.size() < 8 * 1024 * 1024) bytes.append(chunk, got);
        }
        if (finished) break;
        if (WaitForSingleObject(process.h, 20) == WAIT_OBJECT_0) { finished = true; continue; }   // one last read
        if (GetTickCount64() > deadline) break;
    }
    TerminateJobObject(job.h, 1);
    DWORD code = 1;
    GetExitCodeProcess(process.h, &code);
    if (exitCode) *exitCode = code;
    output = Util::ToWide(bytes);
    return finished;
}

} // namespace Wincast::Engine::ProjectRun
