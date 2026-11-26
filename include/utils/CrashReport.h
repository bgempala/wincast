#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Crash capture that costs nothing while Wincast runs normally.
//
// When Wincast crashes, the handler starts `Wincast.exe --crash-report ...`, a short-lived helper that writes a
// small minidump (threads, stacks and module list; no full memory) plus crash.json into
// %LOCALAPPDATA%\Wincast\crashes\<time>\, waits for the crashed process to end and starts Wincast again (at most
// once every 10 minutes) so the Win key never stays broken. dbghelp.dll is only ever loaded by that helper.
// Nothing is sent anywhere: on the next start Wincast offers to send the report, showing what's included.
namespace Wincast::Crash {

// Installs the handlers (unhandled exceptions, std::terminate, pure calls, invalid CRT parameters, abort).
void Install(const std::wstring& crashDir);

// `--crash-report <pid> <tid> <exception-pointers> <code> <module+offset> "<crashDir>"`: the helper process.
int ReporterMain(const std::wstring& args);

struct Pending {
    std::wstring folder;      // ...\crashes\20261124-140307
    std::wstring when;        // "2026-11-24 14:03:07"
    std::wstring summary;     // "Exception 0xC0000005 in Wincast.exe+0x1A2B3"
    std::wstring version;
    uint64_t dumpBytes = 0;
};

// Reports not yet sent or dismissed, newest first.
std::vector<Pending> ListPending(const std::wstring& crashDir);
// Marks a report as handled (sent or dismissed) so it isn't offered again; old ones are pruned (keeps 5).
void MarkHandled(const Pending& report);

// ---- pure helpers (unit tested) ----
struct Info {
    std::wstring version;
    std::wstring osBuild;     // "10.0.26300"
    uint32_t code = 0;
    std::wstring where;       // "Wincast.exe+0x1A2B3"
    std::wstring when;        // local time, "2026-11-24 14:03:07"
    std::vector<std::wstring> logTail;
};
std::string BuildJson(const Info& info);
bool ParseJson(const std::string& json, Info& out);
std::wstring Summary(uint32_t code, const std::wstring& where);
// True when Wincast may restart itself: the previous automatic restart (unix seconds, 0 = never) was over 10 min ago.
bool ShouldRestart(int64_t lastRestartUnix, int64_t nowUnix);
// Parses the helper's arguments. Returns false on anything malformed.
struct ReporterArgs { uint32_t pid = 0; uint32_t tid = 0; uint64_t pointers = 0; uint32_t code = 0; std::wstring where; std::wstring dir; };
bool ParseReporterArgs(const std::wstring& args, ReporterArgs& out);

} // namespace Wincast::Crash
