#include "App.h"
#include "ui/MainWindow.h"
#include "engine/WindowsSearch.h"
#include "engine/IconCache.h"
#include "engine/ShellIntegration.h"
#include "engine/McpServer.h"
#include "engine/RoundLog.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include "utils/Log.h"
#include "utils/CrashReport.h"
#include "engine/Actions.h"
#include "utils/AutoStart.h"
#include "Version.h"
#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <string_view>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR pCmdLine, int /*nCmdShow*/) {
    // Crisp rendering on every monitor: we scale our own layout by the monitor DPI.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    std::wstring_view cmdLine(pCmdLine ? pCmdLine : L"");

    // Helper mode: `Wincast.exe --crash-report ...` is started by a crashing Wincast to save a small crash report
    // and start Wincast again (see utils/CrashReport.h).
    if (cmdLine.rfind(L"--crash-report", 0) == 0) {
        return Wincast::Crash::ReporterMain(std::wstring(cmdLine.substr(14)));
    }

    // Helper mode: `Wincast.exe --autostart on|off|query` sets up "Start with Windows" (a Task Scheduler logon task) in a
    // short-lived process, so the Task Scheduler COM API never loads into the launcher.
    if (cmdLine.rfind(L"--autostart ", 0) == 0) {
        return Wincast::Util::AutoStart::HelperMain(Wincast::Util::TrimW(std::wstring(cmdLine.substr(12))));
    }

    // Helper mode: `Wincast.exe --brightness <delta>` changes the laptop screen brightness (the controller's Control
    // layer) through WMI in a short-lived process, so WMI never loads into the launcher.
    if (cmdLine.rfind(L"--brightness", 0) == 0) {
        return Wincast::Engine::Actions::BrightnessHelperMain(_wtoi(std::wstring(cmdLine.substr(12)).c_str()));
    }

    // Helper mode: `Wincast.exe --icon-batch` renders icons (sources on stdin, bitmaps on stdout) and exits, so the
    // shell code that icon extraction pulls in never stays in the launcher.
    if (cmdLine.rfind(L"--icon-batch", 0) == 0) {
        return Wincast::Engine::IconCache::HelperMain();
    }

    // `Wincast.exe --mcp`: Wincast's tools for other AI apps (Claude Code, Codex, Gemini CLI...) over stdin/stdout,
    // with the same safety rules. Its own process: no window, no keyboard hook, no single-instance lock.
    if (cmdLine.rfind(L"--mcp", 0) == 0) {
        return Wincast::Engine::McpServer::Main();
    }

    // Helper mode: `Wincast.exe --search-index <name|content> <max> <words...>` asks the Windows Search index
    // and prints the hits. The launcher starts it per query so its OLE DB memory is freed when it exits.
    if (cmdLine.rfind(L"--search-index", 0) == 0) {
        std::wstring rest = Wincast::Util::TrimW(cmdLine.substr(14));
        auto token = [&rest]() {
            size_t sp = rest.find(L' ');
            std::wstring t = rest.substr(0, sp);
            rest = sp == std::wstring::npos ? std::wstring() : Wincast::Util::TrimW(rest.substr(sp + 1));
            return t;
        };
        const std::wstring mode = token();
        const size_t maxResults = static_cast<size_t>(std::max(1, std::min(50, _wtoi(token().c_str()))));
        return Wincast::Engine::WindowsSearch::HelperMain(mode, maxResults, rest);
    }

    // `--install-shell` / `--uninstall-shell` add or remove the File Explorer right-click entries, then exit
    if (cmdLine.find(L"--install-shell") != std::wstring_view::npos) {
        std::wstring error;
        return Wincast::Engine::ShellIntegration::Install(Wincast::Util::GetExePath(), error) ? 0 : 1;
    }
    if (cmdLine.find(L"--uninstall-shell") != std::wstring_view::npos) {
        return Wincast::Engine::ShellIntegration::Uninstall() ? 0 : 1;
    }

    // The launcher itself: diagnostic log and crash capture first, so even a failed start leaves a trace
    const std::wstring localDir = Wincast::Util::GetLocalDataDir();
    Wincast::Log::Init(localDir + L"\\logs");
    Wincast::Engine::RoundLog::SetFile(localDir + L"\\logs\\ai_rounds.jsonl");   // one line of numbers per AI request
    Wincast::Crash::Install(localDir + L"\\crashes");
    Wincast::Log::Info("startup", L"Wincast " WINCAST_VERSION_STRING L" starting" +
                                  std::wstring(cmdLine.find(L"--after-crash") != std::wstring_view::npos ? L" again after a crash" : L"") +
                                  std::wstring(cmdLine.find(L"--hidden") != std::wstring_view::npos ? L" (hidden)" : L""));
    // Test switch for the crash-report drill (never set in normal use)
    if (wchar_t t[4] = {}; GetEnvironmentVariableW(L"WINCAST_TEST_CRASH", t, 4) == 1 && t[0] == L'1' && cmdLine.find(L"--after-crash") == std::wstring_view::npos) {
        Wincast::Log::Warn("startup", L"WINCAST_TEST_CRASH=1: crashing on purpose to test crash reports");
        volatile int* nothing = nullptr;
        *nothing = 1;
    }

    Wincast::AppOptions options;
    options.startHidden = cmdLine.find(L"--hidden") != std::wstring_view::npos;
    options.noHook = cmdLine.find(L"--no-hook") != std::wstring_view::npos;

    // `--ai-file "<path>" <summarize|ask>`
    if (size_t at = cmdLine.find(L"--ai-file"); at != std::wstring_view::npos) {
        std::wstring_view rest = cmdLine.substr(at + 9);
        while (!rest.empty() && rest.front() == L' ') rest.remove_prefix(1);
        if (!rest.empty() && rest.front() == L'"') {
            size_t close = rest.find(L'"', 1);
            options.aiFile = std::wstring(rest.substr(1, close == std::wstring_view::npos ? std::wstring_view::npos : close - 1));
            rest = close == std::wstring_view::npos ? std::wstring_view() : rest.substr(close + 1);
        } else {
            size_t sp = rest.find(L' ');
            options.aiFile = std::wstring(rest.substr(0, sp));
            rest = sp == std::wstring_view::npos ? std::wstring_view() : rest.substr(sp);
        }
        std::wstring mode = Wincast::Util::ToLowerW(Wincast::Util::TrimW(std::wstring(rest)));
        if (mode.rfind(L"ask", 0) == 0) options.aiMode = L"ask";
    }

    if (!Wincast::App::Instance().Initialize(hInstance, options)) {
        if (Wincast::App::Instance().AlreadyRunning()) return 0;
        // Started at sign-in (--hidden) but the window or graphics couldn't be set up yet, which can happen while the
        // desktop is still coming up: try again in a fresh process a little later instead of staying gone until the
        // next reboot. `--retry N` counts the attempts (about a minute in all).
        constexpr int kMaxRetries = 12;
        int retry = 0;
        if (size_t at = cmdLine.find(L"--retry "); at != std::wstring_view::npos) retry = _wtoi(std::wstring(cmdLine.substr(at + 8)).c_str());
        if (options.startHidden && retry < kMaxRetries) {
            Wincast::App::Instance().Shutdown();   // frees the single-instance lock for the next attempt
            Sleep(5000);
            const std::wstring exe = Wincast::Util::GetExePath();
            std::wstring next = L"\"" + exe + L"\" --hidden --retry " + std::to_wstring(retry + 1);
            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi = {};
            if (CreateProcessW(exe.c_str(), next.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
        return 1;
    }

    if (options.startHidden) {
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    } else {
        Wincast::UI::MainWindow::Instance().Show();
    }

    int result = Wincast::App::Instance().Run();
    Wincast::App::Instance().Shutdown();
    return result;
}

int main(int /*argc*/, char* /*argv*/[]) {
    return wWinMain(GetModuleHandleW(nullptr), nullptr, GetCommandLineW(), SW_SHOW);
}
