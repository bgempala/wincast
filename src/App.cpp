#include "engine/ClipboardHistory.h"
#include "engine/McpClient.h"
#include "engine/Sandbox.h"
#include "App.h"
#include "Config.h"
#include "ui/MainWindow.h"
#include "engine/SearchEngine.h"
#include "hotkey/KeyboardHook.h"
#include "hotkey/HotkeyManager.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include "utils/Log.h"
#include <shlobj.h>
#include <functional>

namespace Wincast {

namespace {

// One instance per installed copy: the mutex name is derived from the executable's path.
std::wstring InstanceMutexName() {
    // A Store install moves to a new versioned folder on every update; its package family name stays the same
    const std::wstring family = Util::PackageFamilyName();
    if (!family.empty()) return L"WincastSingleInstance_" + family;
    std::wstring path = Util::ToLowerW(Util::GetExePath());
    size_t hash = std::hash<std::wstring>{}(path);
    return L"WincastSingleInstance_" + std::to_wstring(hash);
}

// Finds the Wincast window that belongs to the *same executable* as this process.
HWND FindExistingWindow() {
    const std::wstring me = Util::ToLowerW(Util::GetExePath());
    HWND hwnd = nullptr;
    while ((hwnd = FindWindowExW(nullptr, hwnd, L"WincastMainWindowClass", nullptr)) != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) continue;
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD len = ARRAYSIZE(buf);
        bool same = QueryFullProcessImageNameW(process, 0, buf, &len) && Util::ToLowerW(buf) == me;
        CloseHandle(process);
        if (same) return hwnd;
    }
    return nullptr;
}

} // namespace

App& App::Instance() {
    static App s_instance;
    return s_instance;
}

App::App() {}

App::~App() {
    Shutdown();
}

bool App::Initialize(HINSTANCE hInstance, const AppOptions& options) {
    m_hInstance = hInstance;

    // Single instance check: a second launch just toggles the running one
    m_hMutex = CreateMutexW(nullptr, TRUE, InstanceMutexName().c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        m_alreadyRunning = true;
        if (!options.aiFile.empty()) {
            // From the File Explorer menu: hand the file to the running Wincast and let it take the focus
            if (HWND existing = FindExistingWindow()) {
                DWORD pid = 0;
                GetWindowThreadProcessId(existing, &pid);
                AllowSetForegroundWindow(pid);
                const std::wstring payload = options.aiMode + L"\n" + options.aiFile;
                COPYDATASTRUCT cds = {};
                cds.dwData = UI::kCopyDataAiFile;
                cds.cbData = static_cast<DWORD>((payload.size() + 1) * sizeof(wchar_t));
                cds.lpData = const_cast<wchar_t*>(payload.c_str());
                DWORD_PTR result = 0;
                SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 3000, &result);
            }
            return false;
        }
        if (!options.startHidden) {
            if (HWND existing = FindExistingWindow()) {
                PostMessageW(existing, Hotkey::WM_WINCAST_TOGGLE, 0, 0);
            }
        }
        return false;
    }

    OleInitialize(nullptr); // COM (apartment) plus what dragging files out of the result list needs

    // Older versions kept config.json beside the exe; it now lives in %APPDATA%\Wincast (moved once)
    for (const auto& name : Util::MigrateFilesBesideExe()) Log::Info("startup", L"moved " + name + L" from the program folder to the settings folder");
    if (!ConfigManager::Instance().Load()) Log::Warn("startup", L"config.json could not be read; using defaults");
    Engine::SearchEngine::Instance().Initialize();

    if (!UI::MainWindow::Instance().Create()) {
        Log::Error("startup", L"main window could not be created, error " + std::to_wstring(GetLastError()));
        return false;
    }
    m_initialized = true;

    HWND hwnd = UI::MainWindow::Instance().GetHwnd();
    if (!options.noHook) {
        // Low-level hook for the clean Win-tap and Alt+Win snapping hotkeys
        Hotkey::KeyboardHook::Instance().Install(hwnd);
    }
    // Alt+Space / Ctrl+Space style activation keys
    Hotkey::HotkeyManager::Instance().RegisterGlobalHotkeys(hwnd);
    // Your own shortcuts (Ctrl+Shift+W -> WhatsApp...) work system-wide for as long as Wincast runs
    Hotkey::HotkeyManager::Instance().ApplyBindings(hwnd, ConfigManager::Instance().GetConfig().hotkeys);
    // Clipboard history: Windows tells the window about each copy (nothing is read until something is copied)
    Engine::ClipboardHistory::Enable(hwnd, ConfigManager::Instance().GetConfig().clipboardHistory);
    // The AI sandbox's unsaved work folders go after a week (a short-lived thread; links inside are never followed)
    std::thread([] {
        Sleep(30000);
        Engine::Sandbox::CleanOld(7);
    }).detach();

    // First run: show the welcome straight away, also when started hidden by a sign-in task (it was never finished).
    // Only then: a normal start (Start menu, the Store's Open button) shows the window in main.cpp already, and a toggle
    // arriving after that hid it again - a new user saw Wincast flash and vanish.
    if (!ConfigManager::Instance().GetConfig().welcomeDone && options.startHidden)
        PostMessageW(hwnd, Hotkey::WM_WINCAST_TOGGLE, 0, 0);

    // Launched from the File Explorer menu while Wincast wasn't running yet
    if (!options.aiFile.empty()) UI::MainWindow::Instance().AskAboutFile(options.aiFile, options.aiMode);

    return true;
}

int App::Run() {
    MSG msg = { 0 };
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void App::Shutdown() {
    if (m_initialized) {
        Hotkey::HotkeyManager::Instance().UnregisterGlobalHotkeys(UI::MainWindow::Instance().GetHwnd());
        Hotkey::KeyboardHook::Instance().Uninstall();
        Engine::ClipboardHistory::Save();
        Engine::McpClient::StopAll();   // connector processes end with Wincast (their job objects would end them anyway)
        m_initialized = false;
        OleUninitialize();
    }

    if (m_hMutex) {
        CloseHandle(m_hMutex);
        m_hMutex = nullptr;
    }
}

} // namespace Wincast
