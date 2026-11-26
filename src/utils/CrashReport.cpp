#include "utils/CrashReport.h"
#include "utils/JsonUtil.h"
#include "utils/Log.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include "Version.h"

#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Wincast::Crash {
namespace {

constexpr DWORD kTerminateCode = 0xE0574301; // 'W' 'C' 01: std::terminate / abort / pure call / bad CRT parameter
constexpr int64_t kRestartGapSeconds = 10 * 60;

wchar_t g_exe[MAX_PATH * 2] = {};
wchar_t g_dir[MAX_PATH * 2] = {};
volatile LONG g_inHandler = 0;

std::wstring TimeStamp(bool forFolder) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[40];
    if (forFolder) swprintf_s(buf, L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    else swprintf_s(buf, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring OsBuild() {
    // RtlGetVersion reports the real build (GetVersionEx lies to unmanifested callers)
    using Fn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW v = { sizeof(v) };
    if (auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) fn(&v);
    return std::to_wstring(v.dwMajorVersion) + L"." + std::to_wstring(v.dwMinorVersion) + L"." + std::to_wstring(v.dwBuildNumber);
}

int64_t NowUnix() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return static_cast<int64_t>(u.QuadPart / 10000000ULL) - 11644473600LL;
}

// "Wincast.exe+0x1A2B3" for an address, without allocating
void DescribeAddress(void* address, wchar_t* out, size_t outLen) {
    HMODULE mod = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &mod) && mod) {
        wchar_t full[MAX_PATH] = {};
        if (GetModuleFileNameW(mod, full, MAX_PATH)) {
            const wchar_t* slash = wcsrchr(full, L'\\');
            wcsncpy_s(name, slash ? slash + 1 : full, _TRUNCATE);
        }
        swprintf_s(out, outLen, L"%s+0x%llX", name,
                   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(mod)));
    } else {
        swprintf_s(out, outLen, L"0x%llX", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address)));
    }
}

LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* info) {
    if (InterlockedExchange(&g_inHandler, 1) != 0) return EXCEPTION_EXECUTE_HANDLER; // crashed while reporting
    DWORD code = info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0;
    wchar_t where[MAX_PATH + 32] = L"?";
    if (info && info->ExceptionRecord) DescribeAddress(info->ExceptionRecord->ExceptionAddress, where, ARRAYSIZE(where));

    // Starting a process from a crashed one is the usual trade-off of small crash reporters: it nearly always
    // works, and the alternative (a helper waiting all day) would cost memory every minute Wincast runs.
    static wchar_t cmd[MAX_PATH * 6];
    swprintf_s(cmd, L"\"%s\" --crash-report %lu %lu %llu %lu %s \"%s\"", g_exe, GetCurrentProcessId(), GetCurrentThreadId(),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info)), code, where, g_dir);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(g_exe, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 20000); // the helper reads our memory while we wait
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

[[noreturn]] void RaiseFatal() {
    RaiseException(kTerminateCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    std::_Exit(3);
}

void OnTerminate() { RaiseFatal(); }
void OnPureCall() { RaiseFatal(); }
void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) { RaiseFatal(); }
void OnAbort(int) { RaiseFatal(); }

} // namespace

// ---------------------------------------------------------------- pure helpers

std::wstring Summary(uint32_t code, const std::wstring& where) {
    wchar_t buf[64];
    swprintf_s(buf, L"0x%08X", code);
    std::wstring kind = code == 0xC0000005 ? L"Access violation" : code == 0xC00000FD ? L"Stack overflow"
                      : code == 0xC0000409 ? L"Security check failure" : code == kTerminateCode ? L"Unexpected stop"
                      : code == 0xE06D7363 ? L"Unhandled C++ exception" : L"Exception";
    return kind + L" (" + buf + L") in " + (where.empty() ? std::wstring(L"?") : where);
}

bool ShouldRestart(int64_t lastRestartUnix, int64_t nowUnix) {
    return lastRestartUnix <= 0 || nowUnix - lastRestartUnix >= kRestartGapSeconds;
}

std::string BuildJson(const Info& info) {
    Util::JsonValue::ObjectType o;
    o["schema"] = 1;
    o["version"] = Util::ToUtf8(info.version);
    o["os_build"] = Util::ToUtf8(info.osBuild);
    char code[16];
    sprintf_s(code, "0x%08X", info.code);
    o["code"] = std::string(code);
    o["where"] = Util::ToUtf8(info.where);
    o["when"] = Util::ToUtf8(info.when);
    Util::JsonValue::ArrayType tail;
    for (const auto& l : info.logTail) tail.emplace_back(Util::ToUtf8(Log::Redact(l)));
    o["log_tail"] = Util::JsonValue(std::move(tail));
    return Util::JsonValue(std::move(o)).serialize(true);
}

bool ParseJson(const std::string& json, Info& out) {
    auto v = Util::JsonValue::parse(json);
    if (!v || !v->is_object()) return false;
    const auto& j = *v;
    out.version = Util::ToWide(j["version"].as_string());
    out.osBuild = Util::ToWide(j["os_build"].as_string());
    out.code = static_cast<uint32_t>(std::wcstoul(Util::ToWide(j["code"].as_string()).c_str(), nullptr, 16));
    out.where = Util::ToWide(j["where"].as_string());
    out.when = Util::ToWide(j["when"].as_string());
    out.logTail.clear();
    if (j["log_tail"].is_array())
        for (const auto& l : j["log_tail"].as_array()) out.logTail.push_back(Util::ToWide(l.as_string()));
    return !out.version.empty();
}

bool ParseReporterArgs(const std::wstring& args, ReporterArgs& out) {
    std::wistringstream in(args);
    std::wstring pid, tid, ptr, code, where;
    if (!(in >> pid >> tid >> ptr >> code >> where)) return false;
    std::wstring rest;
    std::getline(in, rest);
    rest = Util::TrimW(rest);
    if (rest.size() < 2 || rest.front() != L'"' || rest.back() != L'"') return false;
    out.dir = rest.substr(1, rest.size() - 2);
    wchar_t* end = nullptr;
    out.pid = static_cast<uint32_t>(std::wcstoul(pid.c_str(), &end, 10));
    if (*end || out.pid == 0) return false;
    out.tid = static_cast<uint32_t>(std::wcstoul(tid.c_str(), &end, 10));
    if (*end) return false;
    out.pointers = std::wcstoull(ptr.c_str(), &end, 10);
    if (*end) return false;
    out.code = static_cast<uint32_t>(std::wcstoul(code.c_str(), &end, 10));
    if (*end) return false;
    out.where = where;
    return !out.dir.empty();
}

// ---------------------------------------------------------------- in the main process

void Install(const std::wstring& crashDir) {
    wcsncpy_s(g_exe, Util::GetExePath().c_str(), _TRUNCATE);
    wcsncpy_s(g_dir, crashDir.c_str(), _TRUNCATE);
    SetUnhandledExceptionFilter(OnUnhandled);
    std::set_terminate(OnTerminate);
    _set_purecall_handler(OnPureCall);
    _set_invalid_parameter_handler(OnInvalidParameter);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, OnAbort);
}

// ---------------------------------------------------------------- the helper process

int ReporterMain(const std::wstring& args) {
    ReporterArgs a;
    if (!ParseReporterArgs(args, a)) return 2;

    const std::wstring folder = a.dir + L"\\" + TimeStamp(true);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) return 3;

    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, a.pid);
    if (proc) {
        HANDLE file = CreateFileW((folder + L"\\wincast.dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei = {};
            mei.ThreadId = a.tid;
            mei.ExceptionPointers = reinterpret_cast<EXCEPTION_POINTERS*>(static_cast<uintptr_t>(a.pointers));
            mei.ClientPointers = TRUE; // the pointer is in the crashed process
            // Small on purpose: threads, their stacks and the module list. No heap, no full memory.
            const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
            // Loaded here, never linked: the launcher itself must not carry dbghelp.dll
            using WriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                              PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
            if (HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
                if (auto writeDump = reinterpret_cast<WriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump")))
                    writeDump(proc, a.pid, file, type, a.pointers ? &mei : nullptr, nullptr, nullptr);
            }
            CloseHandle(file);
        }
    }

    Info info;
    info.version = Util::ToWide(WINCAST_VERSION_STRING);
    info.osBuild = OsBuild();
    info.code = a.code;
    info.where = a.where;
    info.when = TimeStamp(false);
    // The crashed process wrote its last lines to the log file before starting us
    std::wstring logFile = std::filesystem::path(a.dir).parent_path().wstring() + L"\\logs\\wincast.log";
    {
        std::ifstream in{std::filesystem::path(logFile), std::ios::binary};
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
            if (lines.size() > 100) lines.erase(lines.begin());
        }
        for (const auto& l : lines) info.logTail.push_back(Util::ToWide(l));
    }
    {
        std::ofstream out(std::filesystem::path(folder + L"\\crash.json"), std::ios::binary);
        out << BuildJson(info);
    }

    // Start Wincast again once the crashed copy has gone, unless it already restarted itself in the last 10 minutes
    if (proc) {
        WaitForSingleObject(proc, 30000);
        CloseHandle(proc);
    }
    const std::wstring stampFile = a.dir + L"\\last_restart.txt";
    int64_t last = 0;
    {
        std::ifstream in{std::filesystem::path(stampFile)};
        in >> last;
    }
    const int64_t now = NowUnix();
    if (ShouldRestart(last, now)) {
        { std::ofstream out{std::filesystem::path(stampFile)}; out << now; }
        const std::wstring exe = Util::GetExePath();
        std::wstring cmd = L"\"" + exe + L"\" --hidden --after-crash";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}

// ---------------------------------------------------------------- reports waiting on the next start

std::vector<Pending> ListPending(const std::wstring& crashDir) {
    std::vector<Pending> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(crashDir, ec)) {
        if (!entry.is_directory(ec)) continue;
        const auto folder = entry.path();
        if (std::filesystem::exists(folder / L"handled", ec)) continue;
        std::ifstream in(folder / L"crash.json", std::ios::binary);
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        Info info;
        if (!ParseJson(ss.str(), info)) continue;
        Pending p;
        p.folder = folder.wstring();
        p.when = info.when;
        p.summary = Summary(info.code, info.where);
        p.version = info.version;
        p.dumpBytes = std::filesystem::file_size(folder / L"wincast.dmp", ec);
        if (ec) p.dumpBytes = 0;
        out.push_back(std::move(p));
    }
    std::sort(out.begin(), out.end(), [](const Pending& x, const Pending& y) { return x.folder > y.folder; });
    return out;
}

void MarkHandled(const Pending& report) {
    std::error_code ec;
    { std::ofstream marker{std::filesystem::path(report.folder) / L"handled"}; }
    // Keep the newest five report folders; the dumps are only useful for a short while
    const auto parent = std::filesystem::path(report.folder).parent_path();
    std::vector<std::filesystem::path> folders;
    for (const auto& entry : std::filesystem::directory_iterator(parent, ec))
        if (entry.is_directory(ec)) folders.push_back(entry.path());
    std::sort(folders.begin(), folders.end(), std::greater<>());
    for (size_t i = 5; i < folders.size(); ++i) std::filesystem::remove_all(folders[i], ec);
}

} // namespace Wincast::Crash
