#include "engine/Sandbox.h"
#include "engine/ScreenCapture.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <algorithm>
#include <mutex>
#include <vector>

namespace Wincast::Engine::Sandbox {

namespace {

std::mutex g_rootMutex;
std::wstring g_testRoot;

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
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
};

std::wstring FullPath(const std::wstring& path) {
    if (path.empty()) return {};
    wchar_t buf[MAX_PATH * 4];
    const DWORD n = GetFullPathNameW(path.c_str(), ARRAYSIZE(buf), buf, nullptr);
    if (n == 0 || n >= ARRAYSIZE(buf)) return {};
    std::wstring out(buf, n);
    while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
    for (auto& c : out) if (c == L'/') c = L'\\';
    return out;
}

bool IsLinkOrMissing(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Folders under LocalLow inherit the low label; set it explicitly as well, so the sandbox can always write there.
void LabelLow(const std::wstring& folder) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"S:(ML;OICI;NW;;;LW)", SDDL_REVISION_1, &sd, nullptr)) return;
    PACL sacl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    if (GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted) && present) {
        SetNamedSecurityInfoW(const_cast<wchar_t*>(folder.c_str()), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, sacl);
    }
    LocalFree(sd);
}

bool MakeDirs(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    const size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos && slash > 2 && !MakeDirs(path.substr(0, slash))) return false;
    return CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring RootNoCreate() {
    {
        std::lock_guard lock(g_rootMutex);
        if (!g_testRoot.empty()) return g_testRoot;
    }
    PWSTR low = nullptr;
    std::wstring root;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppDataLow, KF_FLAG_DEFAULT, nullptr, &low)) && low) root = low;
    CoTaskMemFree(low);
    if (root.empty()) return {};
    return root + L"\\Wincast\\work";
}

// Environment for the sandbox: the user's, minus anything that looks like a secret, with TEMP inside the work folder.
std::vector<wchar_t> SandboxEnvironment(const std::wstring& tempFolder) {
    std::vector<wchar_t> env;
    LPWCH block = GetEnvironmentStringsW();
    static const wchar_t* secretWords[] = { L"KEY", L"TOKEN", L"SECRET", L"PASSWORD", L"PASSWD", L"CREDENTIAL", L"AUTH", L"COOKIE" };
    for (LPWCH p = block; p && *p; p += wcslen(p) + 1) {
        std::wstring entry = p;
        const size_t eq = entry.find(L'=', 1);
        const std::wstring name = Util::ToLowerW(entry.substr(0, eq));
        std::wstring upper = entry.substr(0, eq);
        for (auto& c : upper) c = static_cast<wchar_t>(towupper(c));
        bool secret = false;
        for (const wchar_t* w : secretWords) secret = secret || upper.find(w) != std::wstring::npos;
        if (secret || name == L"temp" || name == L"tmp") continue;
        env.insert(env.end(), entry.begin(), entry.end());
        env.push_back(L'\0');
    }
    if (block) FreeEnvironmentStringsW(block);
    for (const std::wstring extra : { L"TEMP=" + tempFolder, L"TMP=" + tempFolder, std::wstring(L"WINCAST_SANDBOX=1"),
                                      std::wstring(L"POWERSHELL_TELEMETRY_OPTOUT=1") }) {
        env.insert(env.end(), extra.begin(), extra.end());
        env.push_back(L'\0');
    }
    env.push_back(L'\0');
    return env;
}

// A copy of Wincast's own token with every privilege removed and the integrity level lowered to Low.
bool MakeLowToken(Handle& out, std::wstring& error) {
    Handle self;
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY, &raw)) {
        error = L"couldn't read Wincast's own token";
        return false;
    }
    self.reset(raw);
    HANDLE restricted = nullptr;
    if (!CreateRestrictedToken(self.h, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr, 0, nullptr, &restricted)) {
        error = L"couldn't make a restricted token";
        return false;
    }
    out.reset(restricted);
    PSID low = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-16-4096", &low)) {
        error = L"couldn't make the low-integrity label";
        return false;
    }
    TOKEN_MANDATORY_LABEL label = {};
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = low;
    const BOOL ok = SetTokenInformation(out.h, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(low));
    LocalFree(low);
    if (!ok) {
        error = L"couldn't lower the integrity level";
        return false;
    }
    return true;
}

std::wstring PowerShellPath() {
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    return std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
}

std::wstring EncodeCommand(const std::wstring& script) {
    std::vector<uint8_t> bytes(script.size() * 2);
    for (size_t i = 0; i < script.size(); ++i) {
        bytes[i * 2] = static_cast<uint8_t>(script[i] & 0xFF);
        bytes[i * 2 + 1] = static_cast<uint8_t>((script[i] >> 8) & 0xFF);
    }
    return Util::ToWide(ScreenCapture::Base64(bytes));
}

std::wstring SingleQuoted(const std::wstring& s) {
    std::wstring out = L"'";
    for (wchar_t c : s) {
        out += c;
        if (c == L'\'') out += L'\'';
    }
    return out + L"'";
}

// Head and tail of long output, so both the start and the final error lines reach the model.
std::wstring Shorten(const std::wstring& text, size_t maxChars) {
    if (text.size() <= maxChars) return text;
    const size_t head = maxChars * 3 / 10, tail = maxChars - head;
    return text.substr(0, head) + L"\n[… " + std::to_wstring(text.size() - head - tail) + L" characters cut …]\n" + text.substr(text.size() - tail);
}

bool RemoveTreeInner(const std::wstring& folder, int depth) {
    if (depth > 64) return false;
    bool ok = true;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring path = folder + L"\\" + name;
            const bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const bool link = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path.c_str(), fd.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
            if (dir && link) ok = RemoveDirectoryW(path.c_str()) && ok;          // the junction itself, never its target
            else if (dir) ok = RemoveTreeInner(path, depth + 1) && ok;
            else ok = DeleteFileW(path.c_str()) && ok;                           // a file or a file symlink (the link only)
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    return RemoveDirectoryW(folder.c_str()) && ok;
}

} // namespace

std::wstring WorkRoot() {
    const std::wstring root = RootNoCreate();
    if (!root.empty() && MakeDirs(root)) LabelLow(root);
    return root;
}

void SetRootForTests(const std::wstring& root) {
    std::lock_guard lock(g_rootMutex);
    g_testRoot = root;
}

std::wstring NewWorkFolder() {
    const std::wstring root = WorkRoot();
    if (root.empty() || IsLinkOrMissing(root)) return {};
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf_s(name, L"%04d%02d%02d-%02d%02d%02d-%04x", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               static_cast<unsigned>((GetTickCount64() ^ GetCurrentThreadId()) & 0xFFFF));
    const std::wstring folder = root + L"\\" + name;
    if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
    LabelLow(folder);
    return folder;
}

bool IsInsideWorkRoot(const std::wstring& path) {
    const std::wstring root = FullPath(RootNoCreate());
    const std::wstring full = FullPath(path);
    if (root.empty() || full.size() <= root.size() + 1) return false;
    if (Util::ToLowerW(full.substr(0, root.size() + 1)) != Util::ToLowerW(root + L"\\")) return false;
    if (IsLinkOrMissing(root)) return false;
    // No link on the way down (the last part may be missing: a file about to be made)
    for (size_t pos = root.size() + 1; pos < full.size();) {
        const size_t next = full.find(L'\\', pos);
        if (next == std::wstring::npos) break;
        if (IsLinkOrMissing(full.substr(0, next))) return false;
        pos = next + 1;
    }
    const DWORD a = GetFileAttributesW(full.c_str());
    return a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

DWORD IntegrityOf(HANDLE process) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return 0;
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    std::vector<uint8_t> buf(size ? size : 1);
    DWORD rid = 0;
    if (size && GetTokenInformation(token, TokenIntegrityLevel, buf.data(), size, &size)) {
        auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf.data());
        rid = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    }
    CloseHandle(token);
    return rid;
}

RunResult Run(const std::wstring& command, const std::wstring& workFolder, int timeoutSeconds, const std::atomic<bool>* cancel) {
    RunResult result;
    if (Util::TrimW(command).empty()) { result.error = L"no command given"; return result; }
    if (command.size() > kMaxCommandChars) { result.error = L"the command is too long (over 8,000 characters); write a script file first"; return result; }
    if (!IsInsideWorkRoot(workFolder) || GetFileAttributesW(workFolder.c_str()) == INVALID_FILE_ATTRIBUTES) {
        result.error = L"the work folder is missing";
        return result;
    }
    timeoutSeconds = std::clamp(timeoutSeconds, 5, kMaxTimeoutSeconds);
    const std::wstring temp = workFolder + L"\\.tmp";
    CreateDirectoryW(temp.c_str(), nullptr);

    Handle token;
    if (!MakeLowToken(token, result.error)) return result;

    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE outRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) { result.error = L"couldn't make a pipe"; return result; }
    Handle readEnd(outRead), writeEnd(outWrite);
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    Handle nul(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));

    // (No wrapper functions around programs: PowerShell splits arguments such as ffmpeg's "-c:v" when they pass
    // through a function.)
    const std::wstring script =
        L"$ProgressPreference='SilentlyContinue'; [Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
        L"$OutputEncoding=[System.Text.Encoding]::UTF8; Set-Location -LiteralPath " + SingleQuoted(workFolder) + L"\n"
        L"$global:LASTEXITCODE = 0\n" + command +
        // A program that failed sets $LASTEXITCODE; PowerShell's own exit code would still be 0 after a function call
        L"\nif (-not $?) { exit 1 }\nif ($LASTEXITCODE) { exit $LASTEXITCODE }\n";
    std::wstring cmd = L"\"" + PowerShellPath() + L"\" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + EncodeCommand(script);
    std::vector<wchar_t> env = SandboxEnvironment(temp);

    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul.h;
    si.hStdOutput = outWrite;
    si.hStdError = outWrite;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessAsUserW(token.h, nullptr, cmd.data(), nullptr, nullptr, TRUE,
                              CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env.data(), workFolder.c_str(), &si, &pi)) {
        result.error = L"Windows wouldn't start the sandbox (error " + std::to_wstring(GetLastError()) + L")";
        return result;
    }
    Handle process(pi.hProcess), thread(pi.hThread);
    writeEnd.reset();

    // Fail closed: nothing runs unless the token really is low integrity
    const DWORD level = IntegrityOf(process.h);
    if (level == 0 || level > SECURITY_MANDATORY_LOW_RID) {
        TerminateProcess(process.h, 1);
        result.error = L"the sandbox didn't get a low-integrity token, so nothing was run";
        return result;
    }

    Handle job(CreateJobObjectW(nullptr, nullptr));
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                                  JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        limits.BasicLimitInformation.ActiveProcessLimit = 64;
        limits.JobMemoryLimit = 8ull * 1024 * 1024 * 1024;
        SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        JOBOBJECT_BASIC_UI_RESTRICTIONS ui = {};
        ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_EXITWINDOWS |
                                 JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_GLOBALATOMS |
                                 JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_HANDLES;
        SetInformationJobObject(job.h, JobObjectBasicUIRestrictions, &ui, sizeof(ui));
    }
    if (!job || !AssignProcessToJobObject(job.h, process.h)) {
        TerminateProcess(process.h, 1);
        result.error = L"couldn't put the sandbox in its job, so nothing was run";
        return result;
    }
    ResumeThread(thread.h);
    result.started = true;

    std::string head, tail;          // first 64 KB and a rolling last 64 KB
    size_t total = 0;
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutSeconds) * 1000;
    char chunk[8192];
    auto drain = [&]() {
        DWORD avail = 0;
        while (PeekNamedPipe(readEnd.h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (!ReadFile(readEnd.h, chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) return;
            total += got;
            if (head.size() < 65536) {
                const size_t take = std::min<size_t>(65536 - head.size(), got);
                head.append(chunk, take);
                if (take < got) tail.append(chunk + take, got - take);
            } else {
                tail.append(chunk, got);
            }
            if (tail.size() > 131072) tail.erase(0, tail.size() - 65536);
        }
    };
    for (;;) {
        drain();
        if (WaitForSingleObject(process.h, 50) == WAIT_OBJECT_0) { drain(); break; }
        if (cancel && *cancel) { result.cancelled = true; break; }
        if (GetTickCount64() > deadline) { result.timedOut = true; break; }
    }
    TerminateJobObject(job.h, 1);    // the command and anything it left running in the background
    GetExitCodeProcess(process.h, &result.exitCode);
    if (tail.size() > 65536) tail.erase(0, tail.size() - 65536);
    std::wstring text = Util::ToWide(head);
    if (!tail.empty()) {
        if (total > head.size() + tail.size()) text += L"\n[… output cut …]\n";
        text += Util::ToWide(tail);
    }
    // "\r\n" and progress bars that redraw with a lone "\r" -> lines; runs of progress lines (ffmpeg's "frame= ... time=")
    // keep only their last line. The model gets at most ~3,000 characters: small models have little room.
    std::wstring lines;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') { if (i + 1 < text.size() && text[i + 1] == L'\n') continue; lines += L'\n'; }
        else lines += text[i];
    }
    auto isProgress = [](const std::wstring& l) {
        return l.rfind(L"frame=", 0) == 0 || l.rfind(L"size=", 0) == 0 || (l.find(L"time=") != std::wstring::npos && l.find(L"bitrate=") != std::wstring::npos);
    };
    std::wstring tidy, pending;
    for (const auto& l : Util::SplitW(lines, L'\n')) {
        if (isProgress(l)) { pending = l; continue; }
        if (!pending.empty()) { tidy += pending + L"\n"; pending.clear(); }
        tidy += l + L"\n";
    }
    if (!pending.empty()) tidy += pending + L"\n";
    while (!tidy.empty() && (tidy.back() == L'\n' || tidy.back() == L' ')) tidy.pop_back();
    result.output = Shorten(tidy, 3000);
    return result;
}

bool RemoveTree(const std::wstring& folder) {
    if (!IsInsideWorkRoot(folder)) return false;
    const std::wstring full = FullPath(folder);
    if (IsLinkOrMissing(full)) {
        const DWORD a = GetFileAttributesW(full.c_str());
        if (a != INVALID_FILE_ATTRIBUTES) return RemoveDirectoryW(full.c_str()) != 0;   // a link: remove only the link
        return true;
    }
    return RemoveTreeInner(full, 0);
}

int CleanOld(int maxAgeDays) {
    const std::wstring root = RootNoCreate();
    if (root.empty() || IsLinkOrMissing(root)) return 0;
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    const ULONGLONG now = (static_cast<ULONGLONG>(nowFt.dwHighDateTime) << 32) | nowFt.dwLowDateTime;
    const ULONGLONG maxAge = static_cast<ULONGLONG>(std::max(1, maxAgeDays)) * 24ull * 3600ull * 10000000ull;
    int removed = 0;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((root + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const ULONGLONG written = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (now > written && now - written > maxAge && RemoveTree(root + L"\\" + name)) ++removed;
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return removed;
}

} // namespace Wincast::Engine::Sandbox
