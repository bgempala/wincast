#include "ui/SettingsController.h"
#include "Version.h"
#include "Config.h"
#include "engine/AiTools.h"
#include "engine/AppScanner.h"
#include "engine/ChatStore.h"
#include "engine/ClaudeCodeBridge.h"
#include "engine/CloudAi.h"
#include "engine/Feedback.h"
#include "engine/FileOps.h"
#include "engine/McpClient.h"
#include "engine/Actions.h"
#include "engine/PadEngine.h"
#include "engine/OllamaClient.h"
#include "engine/SecretStore.h"
#include "engine/ShellIntegration.h"
#include "engine/Skills.h"
#include "engine/UsageStore.h"
#include "hotkey/HotkeyManager.h"
#include "hotkey/HotkeyRules.h"
#include "utils/ClipboardUtil.h"
#include "utils/PathUtil.h"
#include "utils/AutoStart.h"
#include "utils/StringUtil.h"
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace Wincast::UI {

namespace {

enum RowId {
    // General
    kTheme = 1, kActivation, kWidth, kHeight, kSnapKeys, kGpuRender, kWritingKey, kGameMode, kFolderJumpKey, kSnippets, kOcrKey, kGlass,
    // Search
    kMaxResults = 20, kDepth, kEverything, kDefaultEngine, kRebuild, kForget, kWinSearch,
    // AI
    kAiActions = 40, kAiConfirm, kModel, kGpu, kThink, kAutoStart, kEndpoint, kRefreshModels, kNumCtx, kKeepAlive, kShellMenu,
    kSaveChats, kClearChats, kCommandLine,
    kProvider = 140, kApiKey, kForgetKey, kCloudModel, kCloudModelText, kCloudBaseUrl, kFetchModels, kAiFolders, kUndoFiles, kClaudeCode,
    kClipboard, kMcpCopy, kMcpImport, kMcpAdd, kMcpRefresh,
    kMcpBase = 500,   // one row per connector (up to 100)
    // About
    kOpenConfig = 60, kOpenData, kReload, kSendFeedback, kWebsite, kPrivacy, kLicenses, kOpenLogs, kTrayIcon,
    // Controller
    kPadMode = 200, kPadGameAside, kPadNever, kPadPointer, kPadAccel, kPadScroll, kPadDeadzone, kPadHold, kPadHints, kPadRumble,
    kPadWake, kPadProfile, kPadLayer, kPadReset, kPadDpadLockout, kPadDeadzoneAuto, kPadKinetic, kPadBigScreen, kPadProfileDelete, kPadMakeLayout, kPadHaptics, kPadPractice, kPadIdle, kPadAlways,
    kPadBindBase = 300,   // one row per button binding (up to 60)
    kPadWedgeBase = 380,  // the 8 wheel wedges
    // First-run welcome
    kWelcomeKey = 400, kWelcomeOllama, kWelcomeStartup, kWelcomeNext,
    // Controller: paddles and macros
    kPadPaddleLeft = 410, kPadPaddleRight, kPadMacroNew,
    kPadMacroBase = 420,  // one row per macro (up to 30)
    kMacName = 460, kMacAddKeys, kMacAddText, kMacWaitLen, kMacAddWait, kMacAction, kMacAddAction, kMacSave, kMacDelete, kMacCancel,
    kMacStepBase = 600,   // one row per step (up to 40)
    kLayoutRowBase = 700, // the AI layout preview: one row per proposal (up to 24)
    kLayoutSave = 760, kLayoutCancel,
    // Shortcut editor
    kEdType = 80, kEdTarget, kEdCapture, kEdSave, kEdDelete, kEdCancel,
    // Hotkey list
    kAddHotkey = 99, kHotkeyBase = 1000
};

const wchar_t* const kTabNames[] = { L"General", L"Search", L"AI", L"Shortcuts", L"Controller", L"About" };
constexpr int kTabCount = 6;
constexpr int kTabController = 4;
constexpr int kTabAi = 2;
constexpr int kTabHotkeys = 3;

const wchar_t* const kWelcomeSteps[] = { L"Open", L"AI", L"Privacy", L"Finish" };
const wchar_t* const kWelcomePages[] = { L"How to open Wincast", L"AI, if you want it", L"What stays on this PC", L"Start with Windows" };
constexpr int kWelcomeCount = 4;
const wchar_t* const kWelcomeKeys[] = { L"Win", L"Alt+Space", L"Ctrl+Space" };
const wchar_t* const kWelcomeKeyNames[] = { L"Win key", L"Alt+Space", L"Ctrl+Space" };

struct ActionKind { const wchar_t* id; const wchar_t* label; const wchar_t* targetLabel; };
const ActionKind kActionKinds[] = {
    { L"open_app",    L"Open an app",                 L"App name" },
    { L"open_item",   L"Open a file, folder or link", L"Path or link" },
    { L"snap_window", L"Move the active window",      L"Position" },
    { L"ask_ai",      L"Ask the AI",                  L"Prompt" },
    { L"search",      L"Search in Wincast",           L"Search for" },
};
constexpr int kActionKindCount = 5;

const wchar_t* const kPositions[] = { L"left", L"right", L"top", L"bottom", L"maximize", L"minimize", L"center", L"restore" };
const wchar_t* const kActivationPresets[] = { L"Win", L"Alt+Space", L"Ctrl+Space", L"Ctrl+Alt+Space", L"Ctrl+Shift+Space" };
const wchar_t* const kWritingPresets[] = { L"Alt+Shift+W", L"Ctrl+Shift+Space", L"Alt+Shift+Space", L"Ctrl+Alt+W", L"" };
const wchar_t* const kFolderJumpPresets[] = { L"Ctrl+Alt+J", L"Alt+Shift+J", L"Ctrl+Alt+O", L"" };
const wchar_t* const kOcrPresets[] = { L"Alt+Shift+T", L"Ctrl+Alt+T", L"Alt+Shift+O", L"Ctrl+Alt+X", L"" };
const wchar_t* const kThemes[] = { L"system", L"dark", L"light" };
const wchar_t* const kAiPermissionNames[] = { L"Auto", L"Always ask" };
const wchar_t* const kProviderIds[] = { L"ollama", L"openai", L"anthropic", L"gemini", L"openrouter", L"custom", L"claude_code" };

// The cloud provider's model list, fetched in the background when the AI page opens
std::mutex g_cloudMutex;
std::vector<std::wstring> g_cloudModels;
std::wstring g_cloudModelsFor;          // provider|base url the list belongs to
std::wstring g_cloudModelsError;
std::atomic<bool> g_cloudModelsChanged{ false };
std::atomic<bool> g_cloudFetching{ false };

// Connectors being started and listed in the background, and what happened ("" = fine)
std::mutex g_connectorMutex;
std::map<std::wstring, std::wstring> g_connectorStatus;
std::atomic<bool> g_connectorsChanged{ false };
std::atomic<int> g_connectorsBusy{ 0 };

void RefreshConnectorsInBackground(std::vector<std::wstring> names, HWND hwnd) {
    if (names.empty()) return;
    ++g_connectorsBusy;
    std::thread([names, hwnd]() {
        for (const auto& name : names) {
            {
                std::lock_guard lock(g_connectorMutex);
                g_connectorStatus[name] = L"Starting it to read its tools…";
            }
            g_connectorsChanged = true;
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
            const auto r = Wincast::Engine::McpClient::Refresh(name, 60000);
            {
                std::lock_guard lock(g_connectorMutex);
                g_connectorStatus[name] = r.ok ? std::wstring() : r.message;
            }
        }
        --g_connectorsBusy;
        g_connectorsChanged = true;
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }).detach();
}

std::wstring ConnectorState(const Wincast::Engine::McpClient::ServerConfig& s) {
    if (!s.enabled) return L"Off";
    return s.trust == L"trusted" ? L"On, trusted" : L"On";
}

std::wstring JoinFolders(const std::vector<std::wstring>& folders) {
    std::wstring s;
    for (const auto& f : folders) s += (s.empty() ? L"" : L"; ") + f;
    return s;
}

template <size_t N>
int IndexOf(const wchar_t* const (&arr)[N], const std::wstring& value) {
    std::wstring v = Util::ToLowerW(value);
    for (size_t i = 0; i < N; ++i) {
        if (Util::ToLowerW(arr[i]) == v) return static_cast<int>(i);
    }
    return -1;
}

int Wrap(int v, int dir, int count) {
    if (count <= 0) return 0;
    return ((v + dir) % count + count) % count;
}

int StepValue(int value, int dir, int lo, int hi, int step) {
    int v = value + dir * step;
    if (v > hi) v = lo;
    if (v < lo) v = hi;
    return v;
}

int KindIndex(const std::wstring& id) {
    for (int i = 0; i < kActionKindCount; ++i) {
        if (id == kActionKinds[i].id) return i;
    }
    return 0;
}

std::wstring DescribeBinding(const HotkeyBinding& b) {
    if (!b.label.empty()) return b.label;
    if (b.type == L"open_app" || b.type == L"open_item") return L"Open " + b.target;
    if (b.type == L"snap_window") return L"Move window " + b.target;
    if (b.type == L"ask_ai") return b.target.empty() ? L"Open the AI chat" : L"Ask AI: " + b.target;
    if (b.type == L"search") return L"Search “" + b.target + L"”";
    return b.type + L" " + b.target;
}

SettingsRow Row(RowKind kind, int id, std::wstring label, std::wstring value = L"", std::wstring hint = L"") {
    SettingsRow r;
    r.kind = kind;
    r.id = id;
    r.label = std::move(label);
    r.value = std::move(value);
    r.hint = std::move(hint);
    return r;
}

SettingsRow ToggleRow(int id, std::wstring label, bool on, std::wstring hint = L"", bool enabled = true) {
    SettingsRow r = Row(RowKind::Toggle, id, std::move(label), L"", std::move(hint));
    r.on = on;
    r.enabled = enabled;
    return r;
}

std::wstring Capitalised(std::wstring s) {
    if (!s.empty()) s[0] = static_cast<wchar_t>(towupper(s[0]));
    return s;
}

} // namespace

// ---- Lifecycle --------------------------------------------------------------------------------

void SettingsController::OpenWelcome(Services services) {
    Open(std::move(services));
    m_welcome = true;
    m_autostart = -1;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

namespace {
int AutostartCode() {
    switch (Util::AutoStart::Query()) {
        case Util::AutoStart::State::On: return 1;
        case Util::AutoStart::State::Off: return 0;
        case Util::AutoStart::State::OtherCopy: return 2;
        case Util::AutoStart::State::OffByUser: return 4;
        default: return 3;
    }
}
std::wstring AutostartHint(int code, const wchar_t* normal) {
    if (code == 2) return L"Another copy of Wincast starts with Windows; turning this on uses this one";
    if (code == 4) return L"Turned off in Windows Settings > Apps > Startup; turn it back on there";
    if (code == 3) return L"Couldn't check; turning it on sets it up";
    return normal;
}
} // namespace

void SettingsController::FinishWelcome() {
    m_welcome = false;
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    cfg.welcomeDone = true;
    ConfigManager::Instance().Save();
    if (m_services.finishWelcome) m_services.finishWelcome();
}

int SettingsController::TabCount() const { return m_welcome ? kWelcomeCount : kTabCount; }

void SettingsController::Open(Services services) {
    m_services = std::move(services);
    m_welcome = false;
    m_tab = 0;
    m_selected = 0;
    m_scroll = 0.0f;
    m_inEditor = false;
    m_editingText = false;
    m_capturing = false;
    m_toast.clear();
    m_rows = BuildRows();
    NormalizeSelection(1);
}

void SettingsController::Close() {
    if (m_capturing) EndCapture(true);
    if (m_paddleCapture) Engine::PadEngine::SetRawCapture(false);
    m_paddleCapture = 0;
    m_macroEditing = false;
    m_layoutPreview = false;
    Engine::PadEngine::SetLiveUpdates(false);
    m_padLive = 0;
    m_editingText = false;
    m_inEditor = false;
}

void SettingsController::Toast(const std::wstring& text) {
    m_toast = text;
    m_toastUntil = GetTickCount64() + 3500;
}

void SettingsController::Commit(Change change) {
    ConfigManager::Instance().Save();
    if (m_services.changed) m_services.changed(change);
    m_rows = BuildRows();
}

void SettingsController::SetTab(int tab) {
    if (m_welcome) {
        m_tab = std::clamp(tab, 0, kWelcomeCount - 1);
        m_selected = 0;
        m_scroll = 0.0f;
        if (m_tab == kWelcomeCount - 1 && m_autostart < 0 && !Util::IsPortable()) m_autostart = AutostartCode();
        m_rows = BuildRows();
        NormalizeSelection(1);
        return;
    }
    m_tab = Wrap(tab, 0, kTabCount);
    Engine::PadEngine::SetLiveUpdates(m_tab == kTabController);   // the button test row follows the controller
    if (m_tab != kTabController) m_padLive = 0;
    m_selected = 0;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
    if (m_tab == kTabAi && Engine::OllamaClient::Instance().Models().empty() && m_services.refreshModels &&
        ConfigManager::Instance().GetConfig().aiProvider == L"ollama") {
        m_services.refreshModels();
    }
    if (m_tab == kTabAi) {
        Engine::CloudAi::Settings s;
        bool have = false;
        if (Engine::CloudAi::CurrentSettings(s)) {
            std::lock_guard lock(g_cloudMutex);
            have = g_cloudModelsFor == s.provider.id + L"|" + s.baseUrl;
        }
        if (!have) FetchCloudModels();
    }
}

void SettingsController::NormalizeSelection(int direction) {
    if (m_rows.empty()) {
        m_selected = 0;
        return;
    }
    m_selected = std::clamp(m_selected, 0, static_cast<int>(m_rows.size()) - 1);
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        int idx = m_selected + i * direction;
        if (idx < 0 || idx >= static_cast<int>(m_rows.size())) break;
        if (m_rows[idx].selectable()) { m_selected = idx; return; }
    }
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        if (m_rows[i].selectable()) { m_selected = i; return; }
    }
}

void SettingsController::EnsureVisible(float layoutHeight) {
    m_lastLayoutHeight = layoutHeight;
    float viewH = SettingsLayout::ViewHeight(layoutHeight);
    float top = 0;
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        float h = SettingsLayout::RowHeight(m_rows[i]);
        if (i == m_selected) {
            if (top < m_scroll) m_scroll = top - 6.0f;
            if (top + h > m_scroll + viewH) m_scroll = top + h - viewH + 6.0f;
            break;
        }
        top += h + 2.0f;
    }
    float maxScroll = std::max(0.0f, SettingsLayout::ContentHeight(m_rows) - viewH);
    m_scroll = std::clamp(m_scroll, 0.0f, maxScroll);
}

// ---- Rows -------------------------------------------------------------------------------------

std::vector<SettingsRow> SettingsController::BuildRows() {
    if (m_inEditor) return BuildEditor();
    if (m_macroEditing) return BuildMacroEditor();
    if (m_layoutPreview) return BuildLayoutPreview();
    if (m_welcome) return BuildWelcome();
    switch (m_tab) {
        case 0: return BuildGeneral();
        case 1: return BuildSearch();
        case 2: return BuildAi();
        case 3: return BuildHotkeys();
        case kTabController: return BuildController();
        default: return BuildAbout();
    }
}

std::vector<SettingsRow> SettingsController::BuildGeneral() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Header, 0, L"Appearance"));
    SettingsRow theme = Row(RowKind::Choice, kTheme, L"Theme", Capitalised(kThemes[std::max(0, IndexOf(kThemes, cfg.theme))]),
                            L"System follows your Windows light / dark setting");
    for (const wchar_t* t : kThemes) theme.options.push_back(Capitalised(t));
    theme.optionIndex = std::max(0, IndexOf(kThemes, cfg.theme));
    rows.push_back(std::move(theme));
    rows.push_back(ToggleRow(kGlass, L"Frosted glass", cfg.glassBackground,
                             L"Windows blurs what is behind the window"));
    rows.push_back(Row(RowKind::Number, kWidth, L"Window width", std::to_wstring(cfg.windowWidth)));
    rows.push_back(Row(RowKind::Number, kHeight, L"Largest window height", std::to_wstring(cfg.windowHeight), L"How tall the results list may grow"));

    rows.push_back(ToggleRow(kGpuRender, L"Draw with the GPU", cfg.gpuRendering,
                             L"Looks identical. Off keeps Wincast at about 12 MB; on adds ~45 MB for the graphics driver"));

    rows.push_back(Row(RowKind::Header, 0, L"Opening Wincast"));
    rows.push_back(Row(RowKind::Choice, kActivation, L"Open with", cfg.activationKey,
                       L"Win = tap the Windows key; the others are normal shortcuts"));
    if (!Util::IsPortable()) {
        if (m_autostart < 0) m_autostart = AutostartCode();   // asked once per session, in a helper process
        rows.push_back(ToggleRow(kWelcomeStartup, L"Start with Windows", m_autostart == 1,
                                 AutostartHint(m_autostart, L"Waits quietly in the background from when you sign in")));
    }
    rows.push_back(ToggleRow(kSnapKeys, L"Window snapping shortcuts", cfg.enableWindowHotkeys, L"Alt+Win+←  →  ↑  ↓ and Alt+Win+C"));
    rows.push_back(ToggleRow(kGameMode, L"Game mode", cfg.gameMode, L"Leaves the Windows key alone while a full-screen game or presentation is running"));
    rows.push_back(ToggleRow(kTrayIcon, L"Icon in the notification area", cfg.trayIcon,
                             L"Open Wincast, pause its shortcuts, send feedback or quit from the taskbar corner"));
    rows.push_back(ToggleRow(kSnippets, L"Text snippets", cfg.snippetsEnabled,
                             L"Type :date, :time or :now anywhere to expand it (add your own in the settings file). While on, Wincast watches for triggers: never stored, never in terminals or password boxes"));

    const auto& clipStatus = Hotkey::HotkeyManager::Instance().ClipboardStatus();
    rows.push_back(ToggleRow(kClipboard, L"Clipboard history", cfg.clipboardHistory,
                             !clipStatus.message.empty() ? clipStatus.message
                             : L"Type “clip” or press " + (cfg.clipboardHotkey.empty() ? std::wstring(L"your shortcut") : cfg.clipboardHotkey) +
                                   L". Text and files you copy, encrypted on this PC; password managers' copies are skipped"));

    rows.push_back(Row(RowKind::Header, 0, L"Writing tools"));
    const auto& writingStatus = Hotkey::HotkeyManager::Instance().WritingStatus();
    SettingsRow writing = Row(RowKind::Choice, kWritingKey, L"Writing tools shortcut", cfg.writingHotkey.empty() ? std::wstring(L"Off") : cfg.writingHotkey,
                              !writingStatus.message.empty() ? writingStatus.message
                                                             : std::wstring(L"Select text in any app, press it, then rewrite, summarize or translate it"));
    if (!writingStatus.message.empty()) writing.tone = writingStatus.registered ? 2 : 3;
    rows.push_back(std::move(writing));

    const auto& jumpStatus = Hotkey::HotkeyManager::Instance().FolderJumpStatus();
    SettingsRow jump = Row(RowKind::Choice, kFolderJumpKey, L"Folder jump shortcut", cfg.folderJumpHotkey.empty() ? std::wstring(L"Off") : cfg.folderJumpHotkey,
                           !jumpStatus.message.empty() ? jumpStatus.message
                                                       : std::wstring(L"In an Open or Save dialog: jump to a folder you have open in File Explorer"));
    if (!jumpStatus.message.empty()) jump.tone = jumpStatus.registered ? 2 : 3;
    rows.push_back(std::move(jump));

    const auto& ocrStatus = Hotkey::HotkeyManager::Instance().OcrStatus();
    SettingsRow ocr = Row(RowKind::Choice, kOcrKey, L"Read text on screen", cfg.ocrHotkey.empty() ? std::wstring(L"Off") : cfg.ocrHotkey,
                          !ocrStatus.message.empty() ? ocrStatus.message
                                                     : std::wstring(L"Drag a rectangle over any text (an image, a video, an app) and copy, translate or explain it"));
    if (!ocrStatus.message.empty()) ocr.tone = ocrStatus.registered ? 2 : 3;
    rows.push_back(std::move(ocr));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildSearch() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Header, 0, L"Results"));
    rows.push_back(Row(RowKind::Number, kMaxResults, L"Maximum results", std::to_wstring(cfg.maxResults)));

    std::wstring engineName = L"Custom";
    for (const auto& [prefix, e] : ConfigManager::Instance().GetWebEngines()) {
        if (e.urlTemplate == cfg.defaultSearchEngine) { engineName = e.name; break; }
    }
    rows.push_back(Row(RowKind::Choice, kDefaultEngine, L"Web search engine", engineName, L"Used by “Search the web” at the bottom of the results"));

    rows.push_back(Row(RowKind::Header, 0, L"File index"));
    rows.push_back(Row(RowKind::Number, kDepth, L"Folder depth", std::to_wstring(cfg.indexDepth), L"How deep to look inside Documents, Downloads, Desktop..."));
    rows.push_back(ToggleRow(kEverything, L"Search the whole drive with Everything", cfg.enableEverythingIPC,
                             L"Uses Everything (voidtools) when it is running; nothing else to install"));
    rows.push_back(ToggleRow(kWinSearch, L"Use Windows Search for files", cfg.enableWindowsSearch,
                             L"Whole-PC file names without Everything, plus “find <words>” to search inside documents"));
    rows.push_back(Row(RowKind::Button, kRebuild, L"Rebuild the index now", L"Rebuild"));

    rows.push_back(Row(RowKind::Header, 0, L"Learning"));
    SettingsRow forget = Row(RowKind::Button, kForget, L"Forget learned searches", L"Clear", L"Resets which results Wincast puts first for you");
    forget.tone = 3;
    rows.push_back(forget);
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAi() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    auto& ollama = Engine::OllamaClient::Instance();
    std::vector<SettingsRow> rows;

    // ---- Which AI answers
    rows.push_back(Row(RowKind::Header, 0, L"Provider"));
    const int providerIndex = std::max(0, IndexOf(kProviderIds, cfg.aiProvider));
    SettingsRow provider = Row(RowKind::Choice, kProvider, L"AI provider", Engine::CloudAi::DisplayName(cfg.aiProvider),
                               cfg.aiProvider == L"ollama" ? L"Runs on this PC: private, free, no internet needed"
                               : cfg.aiProvider == L"claude_code" ? L"Your Claude Code app does the work with Wincast's tools only (the same safety rules)"
                                                                  : L"Your messages, and what the AI reads on your PC, go to this provider");
    (void)providerIndex;   // seven choices: shown as a ‹ value › stepper, not segments
    rows.push_back(std::move(provider));

    if (const Engine::CloudAi::Provider* cloud = Engine::CloudAi::Find(cfg.aiProvider)) {
        SettingsRow key = Row(RowKind::Text, kApiKey, cloud->needsKey ? L"API key" : L"API key (optional)",
                              Engine::SecretStore::Describe(cloud->id),
                              L"Kept encrypted for your Windows account, never in config.json. Enter to paste a new one");
        if (Engine::SecretStore::Describe(cloud->id) == L"Not set" && cloud->needsKey) key.tone = 3;
        rows.push_back(std::move(key));
        if (Engine::SecretStore::HasStoredKey(cloud->id)) {
            SettingsRow forget = Row(RowKind::Button, kForgetKey, L"Remove the saved key", L"Remove");
            forget.tone = 3;
            rows.push_back(std::move(forget));
        }
        if (cloud->id == L"custom")
            rows.push_back(Row(RowKind::Text, kCloudBaseUrl, L"Server address", cfg.cloudBaseUrl.empty() ? cloud->baseUrl : cfg.cloudBaseUrl,
                               L"Any OpenAI-compatible server: LM Studio, llama.cpp, vLLM, Groq, Together…"));
        Engine::CloudAi::Settings cs;
        Engine::CloudAi::CurrentSettings(cs);
        std::vector<std::wstring> listed;
        std::wstring listError;
        {
            std::lock_guard lock(g_cloudMutex);
            if (g_cloudModelsFor == cs.provider.id + L"|" + cs.baseUrl) { listed = g_cloudModels; listError = g_cloudModelsError; }
        }
        const std::wstring effective = Engine::CloudAi::EffectiveModel(cs);
        SettingsRow model = Row(RowKind::Choice, kCloudModel, L"Model",
                                cfg.cloudModel.empty() ? (effective.empty() ? std::wstring(L"Automatic") : L"Automatic (" + effective + L")") : cfg.cloudModel,
                                !listError.empty() ? listError
                                : listed.empty() ? (g_cloudFetching ? std::wstring(L"Getting the model list…") : std::wstring(L"Press “List models” to choose from what the provider offers"))
                                                 : std::to_wstring(listed.size()) + L" models available: ← → to choose");
        if (!listError.empty()) model.tone = 3;
        rows.push_back(std::move(model));
        rows.push_back(Row(RowKind::Text, kCloudModelText, L"Type a model name", cfg.cloudModel, L"Exact id, e.g. claude-sonnet-5-5 or anthropic/claude-sonnet-5.5. Empty = automatic"));
        rows.push_back(Row(RowKind::Button, kFetchModels, L"List models", L"List", L"Asks the provider which models your key can use"));
    } else if (cfg.aiProvider == L"claude_code") {
        const std::wstring exe = Engine::ClaudeCodeBridge::ExecutablePath();
        SettingsRow cc = Row(RowKind::Button, kClaudeCode, L"Claude Code", exe.empty() ? L"Not found" : L"Found",
                             exe.empty() ? L"Install Claude Code (claude.exe), or set claude_code_path in the settings file"
                                         : exe + L" · uses your Claude sign-in; only Wincast's guarded tools are allowed");
        cc.tone = exe.empty() ? 3 : 1;
        rows.push_back(std::move(cc));
    }

    rows.push_back(Row(RowKind::Header, 0, L"Assistant"));
    rows.push_back(ToggleRow(kAiActions, L"Let the AI do things", cfg.enableAiActions,
                             L"Use your PC: apps, windows, screen, clipboard, music, timers, files, clicks and typing"));
    const int permIndex = cfg.aiPermission == L"always" ? 1 : 0;
    SettingsRow perm = Row(RowKind::Choice, kAiConfirm, L"When the AI does things", kAiPermissionNames[permIndex],
                           permIndex == 0 ? L"Asks only before sending, deleting or acting on text it read. Never deletes files or shuts down"
                                          : L"Every step that changes something waits for your Enter. Never deletes files or shuts down");
    for (const wchar_t* n : kAiPermissionNames) perm.options.push_back(n);
    perm.optionIndex = permIndex;
    perm.enabled = cfg.enableAiActions;
    rows.push_back(std::move(perm));
    rows.push_back(Row(RowKind::Text, kAiFolders, L"More folders the AI may organize",
                       cfg.aiFolders.empty() ? std::wstring(L"None") : JoinFolders(cfg.aiFolders),
                       L"Besides Desktop, Documents, Downloads, Pictures, Videos, Music and OneDrive. Separate with ; . System folders and code repositories stay off limits"));
    const std::wstring lastChange = Engine::FileOps::LastChangeLabel();
    SettingsRow undo = Row(RowKind::Button, kUndoFiles, L"Undo the AI's last file change", L"Undo",
                           lastChange.empty() ? std::wstring(L"Nothing to undo. The AI never deletes or overwrites files") : L"Last: " + lastChange);
    undo.enabled = !lastChange.empty();
    rows.push_back(std::move(undo));
    rows.push_back(Row(RowKind::Button, kMcpCopy, L"Use Wincast's tools in other AI apps", L"Copy setup",
                       L"Copies the MCP server entry for Claude Code, Claude Desktop, Codex, Gemini CLI, Cursor, Goose… The same safety rules apply"));

    // ---- Connectors: other apps' tools for Wincast's AI
    rows.push_back(Row(RowKind::Header, 0, L"Connectors"));
    const auto servers = Engine::McpClient::Servers();
    if (servers.empty())
        rows.push_back(Row(RowKind::Note, 0, L"Connectors give the AI other apps' tools (MCP servers): a browser, DaVinci Resolve, Blender, Figma… "
                                             L"Deleting, sending, buying and running code still ask first; full-access tools are refused."));
    for (size_t i = 0; i < servers.size() && i < 100; ++i) {
        const auto& s = servers[i];
        const int listed = Engine::McpClient::ListedToolCount(s.name);
        std::wstring status;
        {
            std::lock_guard lock(g_connectorMutex);
            if (auto it = g_connectorStatus.find(s.name); it != g_connectorStatus.end()) status = it->second;
        }
        std::wstring command = std::filesystem::path(s.command).filename().wstring();
        for (const auto& a : s.args) command += L" " + a;
        if (command.size() > 48) command = command.substr(0, 47) + L"…";
        std::wstring hint = !status.empty() ? status
                          : listed >= 0    ? std::to_wstring(listed) + (listed == 1 ? L" tool" : L" tools") + (s.trust == L"trusted" ? L", code runs without asking" : L", asks before code")
                                           : std::wstring(L"Tools not read yet: press Refresh");
        hint += L" · " + command;
        SettingsRow r = Row(RowKind::Choice, kMcpBase + static_cast<int>(i), Engine::McpClient::ServerTitle(s.name), ConnectorState(s), hint);
        r.enabled = cfg.enableAiActions;
        rows.push_back(std::move(r));
    }
    SettingsRow add = Row(RowKind::Text, kMcpAdd, L"Add a connector", L"", L"The command that starts it, e.g. npx @playwright/mcp@latest");
    add.enabled = cfg.enableAiActions;
    rows.push_back(std::move(add));
    SettingsRow import = Row(RowKind::Button, kMcpImport, L"Use connectors from Claude apps", L"Find",
                             L"Copies the local MCP servers set up in Claude Code or Claude Desktop");
    import.enabled = cfg.enableAiActions;
    rows.push_back(std::move(import));
    if (!servers.empty()) {
        SettingsRow refresh = Row(RowKind::Button, kMcpRefresh, L"Refresh connector tools", L"Refresh",
                                  g_connectorsBusy > 0 ? L"Reading their tools…" : L"Starts each connector that is on and reads its tools");
        refresh.enabled = cfg.enableAiActions && g_connectorsBusy == 0;
        rows.push_back(std::move(refresh));
    }

    rows.push_back(Row(RowKind::Header, 0, L"Command line"));
    SettingsRow cmd = ToggleRow(kCommandLine, L"Let the AI run commands", cfg.aiCommandLine,
                                cfg.aiCommandLine ? L"On: PowerShell in a locked-down work folder. It can read your files and use the internet, "
                                                    L"but Windows stops it changing anything outside that folder"
                                                  : L"Off. When on, the AI can run PowerShell (ffmpeg, python...) in a locked-down work folder: "
                                                    L"it can read your files and use the internet, but can't change anything outside that folder");
    cmd.enabled = cfg.enableAiActions;
    rows.push_back(std::move(cmd));

    rows.push_back(Row(RowKind::Header, 0, L"Chats"));
    rows.push_back(ToggleRow(kSaveChats, L"Save chats", cfg.aiSaveChats,
                             L"Kept on this PC so you can continue them later. Type /ai to see them"));
    const int saved = Engine::ChatStore::Count();
    const bool confirming = saved > 0 && GetTickCount64() < m_clearChatsUntil;
    SettingsRow clear = Row(RowKind::Button, kClearChats, L"Delete all saved chats", L"Delete",
                            confirming ? L"Press Enter again to delete " + std::to_wstring(saved) + (saved == 1 ? L" chat" : L" chats") + L" for good"
                                       : (saved == 0 ? std::wstring(L"No saved chats") : std::to_wstring(saved) + (saved == 1 ? L" chat saved" : L" chats saved")));
    clear.tone = confirming ? 3 : 0;
    clear.enabled = saved > 0;
    rows.push_back(std::move(clear));

    if (cfg.aiProvider == L"ollama") {
    rows.push_back(Row(RowKind::Header, 0, L"Model"));
    auto models = ollama.Models();
    std::wstring modelValue = cfg.ollamaModel.empty() ? L"Automatic" : Engine::OllamaClient::DisplayName(cfg.ollamaModel);
    std::wstring modelHint = models.empty() ? L"No models detected yet - use “Check Ollama” below"
                                            : std::to_wstring(models.size()) + (models.size() == 1 ? L" model installed" : L" models installed");
    rows.push_back(Row(RowKind::Choice, kModel, L"Model", modelValue, modelHint));
    rows.push_back(ToggleRow(kGpu, L"Use the GPU only", cfg.ollamaGpuOnly, L"Much faster than the CPU; the model must fit in video memory"));
    rows.push_back(ToggleRow(kThink, L"Let reasoning models think first", cfg.ollamaThink, L"Better answers from models that support it, but slower"));
    rows.push_back(Row(RowKind::Number, kNumCtx, L"Memory of the conversation", std::to_wstring(cfg.ollamaNumCtx) + L" tokens",
                       L"How much of the chat the model can see. Longer uses more memory; older messages are dropped to fit"));
    rows.push_back(Row(RowKind::Number, kKeepAlive, L"Keep the model loaded",
                       cfg.ollamaKeepAliveMinutes == 0 ? std::wstring(L"unload at once") : std::to_wstring(cfg.ollamaKeepAliveMinutes) + L" min",
                       L"After your last question Ollama frees the model's memory once this time has passed"));

    rows.push_back(Row(RowKind::Header, 0, L"Ollama"));
    rows.push_back(ToggleRow(kAutoStart, L"Start Ollama automatically", cfg.ollamaAutoStart, L"Launches it in the background the first time you use /ai"));
    rows.push_back(Row(RowKind::Text, kEndpoint, L"Address", cfg.ollamaEndpoint));
    std::wstring status = m_services.aiStatus ? m_services.aiStatus() : L"";
    SettingsRow check = Row(RowKind::Button, kRefreshModels, L"Check Ollama", L"Check", status.empty() ? L"Starts Ollama if needed and lists your models" : status);
    check.tone = status.empty() ? 0 : 4;
    rows.push_back(check);
    }   // Ollama only

    rows.push_back(Row(RowKind::Header, 0, L"Files"));
    if (Util::IsPackaged()) {
        rows.push_back(Row(RowKind::Note, 0, L"File Explorer right-click menu", L"", L"Coming to the Store version in an update"));
        return rows;
    }
    const bool menuInstalled = Engine::ShellIntegration::IsInstalled(Util::GetExePath());
    rows.push_back(Row(RowKind::Button, kShellMenu, L"File Explorer right-click menu", menuInstalled ? L"Remove" : L"Add",
                       L"“Summarize with Wincast” and “Ask Wincast about this file” for text files (under Show more options)"));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildHotkeys() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    const auto& statuses = Hotkey::HotkeyManager::Instance().Statuses();
    std::vector<SettingsRow> rows;

    rows.push_back(Row(RowKind::Note, 0, L"Your shortcuts work anywhere in Windows while Wincast is running - no need to open the bar first.",
                       L"Del removes the selected shortcut."));
    rows.push_back(Row(RowKind::Header, 0, L"Your shortcuts"));
    for (size_t i = 0; i < cfg.hotkeys.size(); ++i) {
        const HotkeyBinding& b = cfg.hotkeys[i];
        SettingsRow r = Row(RowKind::Hotkey, kHotkeyBase + static_cast<int>(i), DescribeBinding(b), b.keys);
        if (i < statuses.size()) {
            if (!statuses[i].registered) { r.tone = 3; r.hint = L"Not active: " + statuses[i].message; }
            else if (!statuses[i].message.empty()) { r.tone = 2; r.hint = statuses[i].message; }
            else { r.tone = 1; r.hint = L"Active"; }
        } else {
            r.hint = L"Not applied yet";
        }
        rows.push_back(std::move(r));
    }
    if (cfg.hotkeys.empty()) rows.push_back(Row(RowKind::Note, 0, L"No shortcuts yet. Add one, for example Ctrl+Shift+W to open WhatsApp."));
    rows.push_back(Row(RowKind::AddHotkey, kAddHotkey, L"+  Add a shortcut"));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAbout() {
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Header, 0, L"Wincast " WINCAST_VERSION_STRING));
    rows.push_back(Row(RowKind::Note, 0, L"A fast keyboard launcher: apps, files, maths, currency, web, window snapping and an AI assistant (on this PC with Ollama, or a cloud provider you choose)."));
    rows.push_back(Row(RowKind::Header, 0, L"Help and feedback"));
    rows.push_back(Row(RowKind::Button, kSendFeedback, L"Send feedback or report a bug", L"Write",
                       Engine::Feedback::Available() ? L"You see exactly what's included before anything is sent"
                                                     : L"Opens the support page on the Wincast website"));
    rows.push_back(Row(RowKind::Button, kWebsite, L"Website and help", L"Open", WINCAST_WEBSITE_URL));
    rows.push_back(Row(RowKind::Button, kPrivacy, L"Privacy policy", L"Open", L"Wincast collects nothing; what leaves your PC and when"));
    rows.push_back(Row(RowKind::Button, kLicenses, L"License and notices", L"Open", L"Free software under the GNU GPL version 3"));
    rows.push_back(Row(RowKind::Header, 0, L"Files"));
    rows.push_back(Row(RowKind::Button, kOpenConfig, L"Settings file", L"Open", ConfigManager::Instance().GetConfigFilePath()));
    rows.push_back(Row(RowKind::Button, kOpenData, L"Learned history and rates", L"Open folder", Util::GetDataDir()));
    rows.push_back(Row(RowKind::Button, kReload, L"Reload settings file", L"Reload", L"Use this after editing config.json by hand"));
    rows.push_back(Row(RowKind::Button, kOpenLogs, L"Wincast's own log", L"Open folder",
                       L"Events and error codes for bug reports; never what you type, copy or ask"));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildEditor() {
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Header, 0, m_editIndex < 0 ? L"New shortcut" : L"Edit shortcut"));

    const int kind = KindIndex(m_draft.type);
    rows.push_back(Row(RowKind::Choice, kEdType, L"When I press it", kActionKinds[kind].label));

    if (m_draft.type == L"snap_window") {
        rows.push_back(Row(RowKind::Choice, kEdTarget, L"Move the window", m_draft.target.empty() ? L"left" : m_draft.target));
    } else {
        SettingsRow target = Row(RowKind::Text, kEdTarget, kActionKinds[kind].targetLabel, m_draft.target);
        if (m_draft.type == L"open_app") {
            if (m_draft.target.empty()) {
                target.hint = L"Type the name of any installed app";
            } else {
                auto apps = Engine::AppScanner::Instance().SearchApps(m_draft.target, 1);
                if (apps.empty()) { target.hint = L"No installed app matches yet"; target.tone = 2; }
                else { target.hint = L"→ " + apps[0].title; target.tone = 1; }
            }
        } else if (m_draft.type == L"open_item") {
            target.hint = L"A folder, a file, or a web address (https://...)";
        } else if (m_draft.type == L"ask_ai") {
            target.hint = L"Leave empty to just open the AI chat. Words like “clipboard” work too";
        }
        rows.push_back(std::move(target));
    }

    SettingsRow capture = Row(RowKind::Capture, kEdCapture, L"Shortcut");
    if (m_capturing) {
        capture.tone = 4;
        capture.value = m_liveMods ? Hotkey::FormatChord(m_liveMods, 0) + L" + …" : L"Press the keys now…  (Esc cancels)";
        capture.hint = L"Hold the modifiers and press the main key";
        capture.tone = 4;
    } else if (m_hasChord) {
        capture.value = Hotkey::FormatChord(m_chordMods, m_chordVk);
        capture.hint = m_chordSeverity == 0 ? L"Free to use" : m_chordMessage;
        capture.tone = m_chordSeverity == 0 ? 1 : (m_chordSeverity == 1 ? 2 : 3);
        // The hint colour must not look like the "recording" state
        if (capture.tone == 4) capture.tone = 0;
    } else {
        capture.hint = L"Press Enter, then the keys you want. Wincast refuses combinations Windows or other apps rely on";
    }
    rows.push_back(std::move(capture));

    SettingsRow save = Row(RowKind::Button, kEdSave, L"Save shortcut", L"Save");
    save.enabled = CanSaveDraft();
    rows.push_back(std::move(save));
    if (m_editIndex >= 0) {
        SettingsRow del = Row(RowKind::Button, kEdDelete, L"Delete this shortcut", L"Delete");
        del.tone = 3;
        rows.push_back(std::move(del));
    }
    rows.push_back(Row(RowKind::Button, kEdCancel, L"Cancel", L"Back"));
    return rows;
}

// ---- Model for drawing ------------------------------------------------------------------------

SettingsViewModel SettingsController::BuildModel(bool showCursor, float layoutHeight) {
    SettingsViewModel vm;
    if (m_welcome) {
        vm.title = L"Welcome to Wincast";
        vm.page = kWelcomePages[std::clamp(m_tab, 0, kWelcomeCount - 1)];
        for (const wchar_t* t : kWelcomeSteps) vm.tabs.push_back(t);
        vm.tab = m_tab;
        vm.showTabs = true;
        vm.rows = m_rows;
        vm.selected = m_selected;
        EnsureVisible(layoutHeight);
        vm.scroll = m_scroll;
        vm.input = &m_text;
        vm.showCursor = showCursor;
        return vm;
    }
    if (m_layoutPreview) {
        vm.title = L"Controller layout";
        vm.page = L"Layout for " + m_layoutTitle;
        vm.showTabs = false;
        vm.rows = m_rows;
        vm.selected = m_selected;
        EnsureVisible(layoutHeight);
        vm.scroll = m_scroll;
        vm.input = &m_text;
        vm.showCursor = showCursor;
        return vm;
    }
    if (m_macroEditing) {
        vm.title = L"Macro";
        vm.page = L"Macro";
        vm.showTabs = false;
        vm.rows = m_rows;
        vm.selected = m_selected;
        EnsureVisible(layoutHeight);
        vm.scroll = m_scroll;
        vm.editingText = m_editingText;
        vm.input = &m_text;
        vm.showCursor = showCursor;
        return vm;
    }
    vm.title = m_inEditor ? L"Shortcut" : L"Wincast Settings";
    vm.page = m_inEditor ? std::wstring(L"Shortcut") : std::wstring(kTabNames[std::clamp(m_tab, 0, kTabCount - 1)]);
    for (const wchar_t* t : kTabNames) vm.tabs.push_back(t);
    vm.tab = m_tab;
    vm.showTabs = !m_inEditor;
    const bool listChanged = g_cloudModelsChanged.exchange(false) | g_connectorsChanged.exchange(false);
    if (listChanged && !m_inEditor && m_tab == kTabAi && !m_editingText) m_rows = BuildRows();
    vm.rows = m_rows;
    vm.selected = m_selected;
    EnsureVisible(layoutHeight);
    vm.scroll = m_scroll;
    vm.editingText = m_editingText;
    vm.input = &m_text;
    if (m_editingText && m_textRowId == kApiKey) {   // an API key is shown as dots while it is typed or pasted
        const auto [selStart, selEnd] = m_text.Selection();
        m_masked.SetText(std::wstring(m_text.Text().size(), L'•'));
        if (selStart == 0 && selEnd == m_text.Text().size() && selEnd > 0) m_masked.SelectAll();
        else for (size_t i = m_text.Cursor(); i < m_text.Text().size(); ++i) m_masked.MoveLeft();
        vm.input = &m_masked;
    }
    vm.showCursor = showCursor;
    return vm;
}

std::vector<FooterPill> SettingsController::Pills() const {
    if (m_capturing) return { { L"Esc", L"Cancel" } };
    if (m_editingText) return { { L"↵", L"Done" }, { L"Esc", L"Cancel" } };
    if (m_welcome) return { { L"↵", L"Choose" }, { L"Tab", m_tab < kWelcomeCount - 1 ? L"Next step" : L"Back to start" }, { L"Esc", L"Skip" } };
    std::vector<FooterPill> pills;
    pills.push_back({ L"←→", L"Change" });
    const bool onConnector = !m_inEditor && m_tab == kTabAi && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                             m_rows[m_selected].id >= kMcpBase && m_rows[m_selected].id < kMcpBase + 100;
    if (onConnector) pills.push_back({ L"Del", L"Remove" });
    if (!m_inEditor && !m_macroEditing && !m_layoutPreview) pills.push_back({ L"Tab", L"Section" });
    pills.push_back({ L"Esc", m_inEditor || m_macroEditing || m_layoutPreview ? L"Back" : L"Close" });
    return pills;
}

std::wstring SettingsController::AccessibleText() {
    if (m_selected < 0 || m_selected >= static_cast<int>(m_rows.size())) return {};
    const SettingsRow& r = m_rows[m_selected];
    std::wstring page = m_inEditor ? std::wstring(L"Shortcut")
                      : m_welcome  ? std::wstring(kWelcomePages[std::clamp(m_tab, 0, kWelcomeCount - 1)])
                                   : std::wstring(kTabNames[std::clamp(m_tab, 0, kTabCount - 1)]);
    std::wstring text;
    if (page != m_spokenPage) {
        m_spokenPage = page;
        text = (m_welcome ? L"Welcome to Wincast. " : L"Settings, ") + page + L". ";
    }
    text += r.label;
    if (r.kind == RowKind::Toggle) text += r.on ? L", on" : L", off";
    else if (!r.value.empty()) text += L", " + r.value;
    if (r.kind == RowKind::Button) text += L", button";
    if (!r.enabled) text += L", unavailable";
    if (!r.hint.empty()) text += L". " + r.hint;
    return text;
}

std::wstring SettingsController::StatusText() const {
    if (!m_toast.empty() && GetTickCount64() < m_toastUntil) return m_toast;
    if (m_capturing) return L"Recording…";
    if (m_welcome) return L"Step " + std::to_wstring(m_tab + 1) + L" of " + std::to_wstring(kWelcomeCount) + L" · you can change all of this later in Settings";
    return L"Changes are saved as you go";
}

// ---- Input ------------------------------------------------------------------------------------

SettingsController::Result SettingsController::OnKeyDown(UINT vk, bool ctrl, bool shift) {
    if (m_capturing) return OnCaptureKey(vk);

    if (m_editingText) {
        switch (vk) {
            case VK_RETURN: CommitTextEdit(); return Result::Handled;
            case VK_ESCAPE: CancelTextEdit(); return Result::Handled;
            case VK_LEFT: m_text.MoveLeft(ctrl, shift); return Result::Handled;
            case VK_RIGHT: m_text.MoveRight(ctrl, shift); return Result::Handled;
            case VK_HOME: m_text.Home(shift); return Result::Handled;
            case VK_END: m_text.End(shift); return Result::Handled;
            case VK_BACK: m_text.Backspace(ctrl); return Result::Handled;
            case VK_DELETE: m_text.Delete(ctrl); return Result::Handled;
            default: break;
        }
        if (ctrl && vk == 'A') { m_text.SelectAll(); return Result::Handled; }
        if (ctrl && vk == 'C') { if (m_text.HasSelection()) Util::CopyToClipboard(m_text.SelectedText()); return Result::Handled; }
        if (ctrl && vk == 'X') {
            if (m_text.HasSelection()) { Util::CopyToClipboard(m_text.SelectedText()); m_text.DeleteSelection(); }
            return Result::Handled;
        }
        if (ctrl && vk == 'V') {
            std::wstring clip = Util::GetClipboardText();
            for (auto& c : clip) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
            m_text.Insert(clip);
            return Result::Handled;
        }
        return Result::Handled;
    }

    switch (vk) {
        case VK_ESCAPE:
            if (m_inEditor) { CloseEditor(); return Result::Handled; }
            if (m_macroEditing) { CloseMacroEditor(); return Result::Handled; }
            if (m_layoutPreview) { m_layoutPreview = false; m_tab = kTabController; m_selected = 0; m_rows = BuildRows(); NormalizeSelection(1); return Result::Handled; }
            if (m_paddleCapture) {
                m_paddleCapture = 0;
                Engine::PadEngine::SetRawCapture(false);
                m_rows = BuildRows();
                return Result::Handled;
            }
            if (m_welcome) { FinishWelcome(); return Result::Handled; }   // skipping keeps the safe choices made so far
            return Result::Exit;

        case VK_UP:
        case VK_DOWN: {
            int dir = vk == VK_UP ? -1 : 1;
            for (int idx = m_selected + dir; idx >= 0 && idx < static_cast<int>(m_rows.size()); idx += dir) {
                if (m_rows[idx].selectable()) { m_selected = idx; break; }
            }
            return Result::Handled;
        }
        case VK_PRIOR:
        case VK_NEXT: {
            int dir = vk == VK_PRIOR ? -1 : 1;
            int target = std::clamp(m_selected + dir * 5, 0, static_cast<int>(m_rows.size()) - 1);
            m_selected = target;
            NormalizeSelection(dir);
            return Result::Handled;
        }
        case VK_HOME: m_selected = 0; NormalizeSelection(1); return Result::Handled;
        case VK_END: m_selected = static_cast<int>(m_rows.size()) - 1; NormalizeSelection(-1); return Result::Handled;

        case VK_TAB:
            if (m_welcome) { SetTab(shift ? m_tab - 1 : (m_tab + 1) % kWelcomeCount); return Result::Handled; }
            if (!m_inEditor && !m_macroEditing && !m_layoutPreview) SetTab(m_tab + (shift ? -1 : 1));
            return Result::Handled;

        case VK_LEFT:
        case VK_RIGHT: {
            int dir = vk == VK_LEFT ? -1 : 1;
            if (ctrl && !m_inEditor && !m_macroEditing) { SetTab(m_tab + dir); return Result::Handled; }
            if (m_selected >= 0 && m_selected < static_cast<int>(m_rows.size())) {
                RowKind k = m_rows[m_selected].kind;
                if (k == RowKind::Choice || k == RowKind::Number || k == RowKind::Toggle) Activate(m_selected, dir);
            }
            return Result::Handled;
        }

        case VK_RETURN:
        case VK_SPACE:
            if (m_selected >= 0 && m_selected < static_cast<int>(m_rows.size())) Activate(m_selected, 1);
            return Result::Handled;

        case VK_DELETE:
            if (!m_inEditor && !m_macroEditing && m_tab == kTabController && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                (m_rows[m_selected].id == kPadPaddleLeft || m_rows[m_selected].id == kPadPaddleRight)) {
                auto& cfg = ConfigManager::Instance().GetMutableConfig();
                (m_rows[m_selected].id == kPadPaddleLeft ? cfg.controllerPaddleLeft : cfg.controllerPaddleRight).clear();
                Commit(Change::Other);
                Toast(L"Paddle forgotten");
                return Result::Handled;
            }
            if (!m_inEditor && m_tab == kTabHotkeys && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                m_rows[m_selected].id >= kHotkeyBase) {
                DeleteBinding(m_rows[m_selected].id - kHotkeyBase);
            }
            if (!m_inEditor && m_tab == kTabAi && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                m_rows[m_selected].id >= kMcpBase && m_rows[m_selected].id < kMcpBase + 100) {
                auto servers = Engine::McpClient::Servers();
                const size_t i = static_cast<size_t>(m_rows[m_selected].id - kMcpBase);
                if (i < servers.size()) {
                    const std::wstring name = Engine::McpClient::ServerTitle(servers[i].name);
                    servers.erase(servers.begin() + static_cast<std::ptrdiff_t>(i));
                    auto& cfg = ConfigManager::Instance().GetMutableConfig();
                    cfg.mcpServersJson = Engine::McpClient::SerializeServers(servers);
                    Engine::McpClient::StopAll();
                    Commit(Change::Other);
                    Toast(L"Removed " + name);
                }
            }
            return Result::Handled;

        default: break;
    }
    return Result::Ignored;
}

bool SettingsController::OnChar(wchar_t ch) {
    if (!m_editingText || ch < 32 || ch == 127) return false;
    m_text.InsertChar(ch);
    return true;
}

void SettingsController::OnWheel(int notches, float layoutHeight) {
    float viewH = SettingsLayout::ViewHeight(layoutHeight);
    float maxScroll = std::max(0.0f, SettingsLayout::ContentHeight(m_rows) - viewH);
    m_scroll = std::clamp(m_scroll - static_cast<float>(notches) * 54.0f, 0.0f, maxScroll);
}

void SettingsController::OnClick(float x, float y, float width, float layoutHeight) {
    if (m_capturing) return;
    if (m_editingText) CommitTextEdit();

    // Sidebar
    if (!m_inEditor && !m_macroEditing && !m_layoutPreview && x < SettingsLayout::kSidebarW) {
        int tab = static_cast<int>((y - (SettingsLayout::kHeaderH + 10.0f)) / SettingsLayout::kTabH);
        if (tab >= 0 && tab < TabCount() && y >= SettingsLayout::kHeaderH) SetTab(tab);
        return;
    }

    float rowY = SettingsLayout::ViewTop() - m_scroll;
    const float viewBottom = layoutHeight - Layout::kFooterHeight - 8.0f;
    if (y < SettingsLayout::ViewTop() || y > viewBottom) return;

    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        float h = SettingsLayout::RowHeight(m_rows[i]);
        if (y >= rowY && y <= rowY + h) {
            if (!m_rows[i].selectable()) return;
            m_selected = i;
            int dir = 1;
            RowKind k = m_rows[i].kind;
            const int segment = SettingsLayout::SegmentAt(m_rows[i], x, width);
            if (!m_rows[i].options.empty()) {
                // A segmented control: pick the option that was clicked (step to it, the setting cycles)
                if (segment < 0) return;
                const int n = static_cast<int>(m_rows[i].options.size());
                const int steps = ((segment - m_rows[i].optionIndex) % n + n) % n;
                for (int s = 0; s < steps; ++s) Activate(i, 1);
                return;
            }
            // Value boxes: the left half steps back, the right half forward
            if ((k == RowKind::Choice || k == RowKind::Number) && x < SettingsLayout::ControlRight(width) - 55.0f) dir = -1;
            Activate(i, dir);
            return;
        }
        rowY += h + 2.0f;
    }
}

// ---- Actions ----------------------------------------------------------------------------------

void SettingsController::FetchCloudModels() {
    Engine::CloudAi::Settings s;
    if (!Engine::CloudAi::CurrentSettings(s) || g_cloudFetching.exchange(true)) return;
    HWND hwnd = m_services.hwnd;
    std::thread([s, hwnd]() {
        std::wstring error;
        auto models = Engine::CloudAi::ListModels(s, error);
        {
            std::lock_guard lock(g_cloudMutex);
            g_cloudModels = std::move(models);
            g_cloudModelsError = error;
            g_cloudModelsFor = s.provider.id + L"|" + s.baseUrl;
        }
        g_cloudFetching = false;
        g_cloudModelsChanged = true;
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }).detach();
}

void SettingsController::BeginTextEdit(int id, const std::wstring& current) {
    m_editingText = true;
    m_textRowId = id;
    m_text.SetText(current);
    m_text.SelectAll();
}

void SettingsController::CancelTextEdit() {
    m_editingText = false;
    if (m_textRowId == kApiKey) m_text.Clear();
}

void SettingsController::CommitTextEdit() {
    m_editingText = false;
    std::wstring value = Util::TrimW(m_text.Text());
    auto& cfg = ConfigManager::Instance().GetMutableConfig();

    if (m_textRowId == kEndpoint) {
        while (!value.empty() && value.back() == L'/') value.pop_back();
        if (value.empty()) value = L"http://127.0.0.1:11434";
        if (Util::ToLowerW(value).rfind(L"http", 0) != 0) value = L"http://" + value;
        cfg.ollamaEndpoint = value;
        Commit(Change::Other);
    } else if (m_textRowId == kApiKey) {
        m_text.Clear();   // the key never stays in the edit box
        if (value.empty()) { Toast(L"Key unchanged"); m_rows = BuildRows(); return; }
        Toast(Engine::SecretStore::SetKey(cfg.aiProvider, value) ? L"Key saved (encrypted for your Windows account)" : L"Couldn't save the key");
        Commit(Change::Other);
        FetchCloudModels();
    } else if (m_textRowId == kMacName) {
        if (!value.empty()) m_macroDraft.name = value.substr(0, 60);
        m_rows = BuildRows();
    } else if (m_textRowId == kMacAddText) {
        if (!value.empty() && m_macroDraft.steps.size() < Engine::Pad::Macros::kMaxSteps) {
            Engine::Pad::Macros::Step st;
            st.kind = Engine::Pad::Macros::Step::Kind::Text;
            st.value = m_text.Text().substr(0, Engine::Pad::Macros::kMaxText);   // typed text keeps its spaces
            m_macroDraft.steps.push_back(std::move(st));
        }
        m_rows = BuildRows();
    } else if (m_textRowId == kPadAlways) {
        cfg.controllerAlwaysApps.clear();
        size_t start = 0;
        while (start <= value.size()) {
            size_t comma = value.find(L',', start);
            std::wstring item = Util::ToLowerW(Util::TrimW(value.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start)));
            if (item.size() > 4 && item.compare(item.size() - 4, 4, L".exe") == 0) item.resize(item.size() - 4);
            if (!item.empty()) cfg.controllerAlwaysApps.push_back(item);
            if (comma == std::wstring::npos) break;
            start = comma + 1;
        }
        Commit(Change::Other);
    } else if (m_textRowId == kPadNever) {
        cfg.controllerNeverApps.clear();
        size_t start = 0;
        while (start <= value.size()) {
            size_t comma = value.find(L',', start);
            std::wstring item = Util::TrimW(value.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start));
            if (item.size() > 4 && Util::ToLowerW(item).compare(item.size() - 4, 4, L".exe") == 0) item.resize(item.size() - 4);
            if (!item.empty()) cfg.controllerNeverApps.push_back(item);
            if (comma == std::wstring::npos) break;
            start = comma + 1;
        }
        Commit(Change::Other);
    } else if (m_textRowId == kCloudModelText) {
        cfg.cloudModel = value;
        Commit(Change::Other);
    } else if (m_textRowId == kCloudBaseUrl) {
        while (!value.empty() && value.back() == L'/') value.pop_back();
        if (!value.empty() && Util::ToLowerW(value).rfind(L"http", 0) != 0) value = L"http://" + value;
        cfg.cloudBaseUrl = value;
        Commit(Change::Other);
        FetchCloudModels();
    } else if (m_textRowId == kMcpAdd) {
        auto servers = Engine::McpClient::Servers();
        Engine::McpClient::ServerConfig s;
        if (!Engine::McpClient::ServerFromCommandLine(value, servers, s)) return;
        if (Util::ToLowerW(std::filesystem::path(s.command).stem().wstring()) == L"wincast") { Toast(L"That's Wincast itself"); return; }
        servers.push_back(s);
        cfg.mcpServersJson = Engine::McpClient::SerializeServers(servers);
        Commit(Change::Other);
        Toast(L"Added " + Engine::McpClient::ServerTitle(s.name) + L": reading its tools…");
        RefreshConnectorsInBackground({ s.name }, m_services.hwnd);
    } else if (m_textRowId == kAiFolders) {
        cfg.aiFolders.clear();
        for (const auto& part : Util::SplitW(value, L';')) {
            std::wstring f = Util::TrimW(part);
            if (f.empty() || Util::ToLowerW(f) == L"none") continue;
            const std::wstring n = Engine::FileOps::Normalize(f);
            if (n.empty()) { Toast(L"Not a folder path: " + f); continue; }
            cfg.aiFolders.push_back(n);
        }
        Commit(Change::Other);
    } else if (m_textRowId == kEdTarget) {
        m_draft.target = value;
        m_rows = BuildRows();
    }
}

void SettingsController::Activate(int rowIndex, int dir) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(m_rows.size())) return;
    const SettingsRow row = m_rows[rowIndex];
    if (!row.enabled) return;
    auto& cfg = ConfigManager::Instance().GetMutableConfig();

    if (row.id == kWelcomeStartup) {
        const bool on = m_autostart != 1;
        const bool ok = Util::AutoStart::Set(on);
        if (ok) m_autostart = on ? 1 : 0;
        if (!ok) m_autostart = AutostartCode();
        Toast(!ok ? (m_autostart == 4 ? std::wstring(L"Turn it on in Windows Settings > Apps > Startup") : std::wstring(L"Windows didn't allow that; try again later"))
                  : on ? std::wstring(L"Wincast will start when you sign in") : std::wstring(L"Wincast won't start with Windows"));
        m_rows = BuildRows();
        return;
    }
    if (m_welcome) {
        switch (row.id) {
            case kWelcomeKey: {
                const int cur = IndexOf(kWelcomeKeys, cfg.activationKey);
                cfg.activationKey = kWelcomeKeys[Wrap(cur < 0 ? (dir > 0 ? 2 : 0) : cur, dir, 3)];
                Commit(Change::Activation);
                return;
            }
            case kWelcomeOllama:
                ShellExecuteW(nullptr, L"open", L"https://ollama.com/download", nullptr, nullptr, SW_SHOWNORMAL);
                return;
            case kWelcomeNext:
                if (m_tab < kWelcomeCount - 1) SetTab(m_tab + 1);
                else FinishWelcome();
                return;
            default:
                break;   // the ordinary rows (clipboard history, AI actions, privacy page) work as they do in Settings
        }
    }
    if (m_macroEditing && ActivateMacro(row, dir)) return;
    if (m_layoutPreview && ActivateLayout(row)) return;
    if (m_tab == kTabController && !m_inEditor && !m_macroEditing && ActivateController(row, dir)) return;
    if (row.id >= kHotkeyBase) { OpenEditor(row.id - kHotkeyBase); return; }
    if (row.id >= kMcpBase && row.id < kMcpBase + 100) {   // Off -> On -> On, trusted
        auto servers = Engine::McpClient::Servers();
        const size_t i = static_cast<size_t>(row.id - kMcpBase);
        if (i >= servers.size()) return;
        auto& s = servers[i];
        const int state = Wrap(!s.enabled ? 0 : s.trust == L"trusted" ? 2 : 1, dir, 3);
        s.enabled = state > 0;
        s.trust = state == 2 ? L"trusted" : L"ask";
        cfg.mcpServersJson = Engine::McpClient::SerializeServers(servers);
        Commit(Change::Other);
        if (state == 2) Toast(L"Code inside " + Engine::McpClient::ServerTitle(s.name) + L" runs without asking; deleting and sending still ask");
        if (s.enabled && Engine::McpClient::ListedToolCount(s.name) < 0) RefreshConnectorsInBackground({ s.name }, m_services.hwnd);
        return;
    }

    switch (row.id) {
        // ---- General
        case kTheme: {
            int idx = Wrap(std::max(0, IndexOf(kThemes, cfg.theme)), dir, 3);
            cfg.theme = kThemes[idx];
            Commit(Change::Theme);
            break;
        }
        case kGlass:
            cfg.glassBackground = !cfg.glassBackground;
            Commit(Change::Theme);
            break;
        case kActivation: {
            int cur = IndexOf(kActivationPresets, cfg.activationKey);
            cfg.activationKey = kActivationPresets[Wrap(cur < 0 ? 0 : cur, dir, 5)];
            Commit(Change::Activation);
            break;
        }
        case kWritingKey: {
            int cur = IndexOf(kWritingPresets, cfg.writingHotkey);
            cfg.writingHotkey = kWritingPresets[Wrap(cur < 0 ? 0 : cur, dir, 5)];
            Commit(Change::Activation); // re-registers the shortcuts
            break;
        }
        case kOcrKey: {
            int cur = IndexOf(kOcrPresets, cfg.ocrHotkey);
            cfg.ocrHotkey = kOcrPresets[Wrap(cur < 0 ? 0 : cur, dir, 5)];
            Commit(Change::Activation);
            break;
        }
        case kFolderJumpKey: {
            int cur = IndexOf(kFolderJumpPresets, cfg.folderJumpHotkey);
            cfg.folderJumpHotkey = kFolderJumpPresets[Wrap(cur < 0 ? 0 : cur, dir, 4)];
            Commit(Change::Activation);
            break;
        }
        case kWidth: cfg.windowWidth = StepValue(cfg.windowWidth, dir, 600, 1100, 50); Commit(Change::Layout); break;
        case kHeight: cfg.windowHeight = StepValue(cfg.windowHeight, dir, 360, 800, 20); Commit(Change::Layout); break;
        case kGpuRender: cfg.gpuRendering = !cfg.gpuRendering; Commit(Change::Rendering); break;
        case kSnapKeys: cfg.enableWindowHotkeys = !cfg.enableWindowHotkeys; Commit(Change::Other); break;
        case kGameMode: cfg.gameMode = !cfg.gameMode; Commit(Change::Other); break;
        case kTrayIcon: cfg.trayIcon = !cfg.trayIcon; Commit(Change::Other); break;
        case kSnippets: cfg.snippetsEnabled = !cfg.snippetsEnabled; Commit(Change::Other); break;

        // ---- Search
        case kMaxResults: cfg.maxResults = StepValue(cfg.maxResults, dir, 5, 30, 1); Commit(Change::Other); break;
        case kDepth:
            cfg.indexDepth = StepValue(cfg.indexDepth, dir, 1, 6, 1);
            Commit(Change::Other);
            Toast(L"Applies the next time the index is rebuilt");
            break;
        case kEverything: cfg.enableEverythingIPC = !cfg.enableEverythingIPC; Commit(Change::Other); break;
        case kWinSearch: cfg.enableWindowsSearch = !cfg.enableWindowsSearch; Commit(Change::Other); break;
        case kDefaultEngine: {
            std::vector<std::pair<std::wstring, std::wstring>> engines; // name -> url, unique by name
            for (const auto& [prefix, e] : ConfigManager::Instance().GetWebEngines()) {
                bool seen = std::any_of(engines.begin(), engines.end(), [&](const auto& p) { return p.first == e.name; });
                if (!seen) engines.emplace_back(e.name, e.urlTemplate);
            }
            if (engines.empty()) break;
            int cur = -1;
            for (size_t i = 0; i < engines.size(); ++i) if (engines[i].second == cfg.defaultSearchEngine) cur = static_cast<int>(i);
            cfg.defaultSearchEngine = engines[static_cast<size_t>(Wrap(cur < 0 ? 0 : cur, cur < 0 ? 0 : dir, static_cast<int>(engines.size())))].second;
            Commit(Change::Other);
            break;
        }
        case kRebuild:
            Engine::AppScanner::Instance().StartScanAsync();
            Toast(L"Rebuilding the file index in the background…");
            break;
        case kForget:
            Engine::UsageStore::Instance().Clear();
            Toast(L"Learned searches and usage cleared");
            break;

        // ---- AI provider
        case kProvider: {
            const int idx = Wrap(std::max(0, IndexOf(kProviderIds, cfg.aiProvider)), dir, static_cast<int>(std::size(kProviderIds)));
            cfg.aiProvider = kProviderIds[idx];
            cfg.cloudModel.clear();   // each provider has its own models
            Commit(Change::Other);
            FetchCloudModels();
            break;
        }
        case kApiKey: BeginTextEdit(kApiKey, L""); break;
        case kForgetKey:
            Engine::SecretStore::SetKey(cfg.aiProvider, L"");
            Toast(L"Saved key removed");
            RebuildRows();
            break;
        case kCloudModelText: BeginTextEdit(kCloudModelText, cfg.cloudModel); break;
        case kCloudBaseUrl: BeginTextEdit(kCloudBaseUrl, cfg.cloudBaseUrl); break;
        case kFetchModels: FetchCloudModels(); Toast(L"Asking the provider for its models…"); RebuildRows(); break;
        case kCloudModel: {
            std::vector<std::wstring> options = { L"" };
            {
                std::lock_guard lock(g_cloudMutex);
                options.insert(options.end(), g_cloudModels.begin(), g_cloudModels.end());
            }
            if (options.size() == 1) { FetchCloudModels(); Toast(L"Getting the model list…"); break; }
            int cur = 0;
            for (size_t i = 0; i < options.size(); ++i) if (options[i] == cfg.cloudModel) cur = static_cast<int>(i);
            cfg.cloudModel = options[static_cast<size_t>(Wrap(cur, dir, static_cast<int>(options.size())))];
            Commit(Change::Other);
            break;
        }
        case kClaudeCode: {
            const std::wstring exe = Engine::ClaudeCodeBridge::ExecutablePath();
            Toast(exe.empty() ? L"claude.exe wasn't found" : L"Claude Code: " + exe);
            break;
        }
        case kAiFolders: BeginTextEdit(kAiFolders, JoinFolders(cfg.aiFolders)); break;
        case kUndoFiles: {
            const auto undone = Engine::FileOps::UndoLast();
            Toast(undone.message);
            RebuildRows();
            break;
        }
        case kClipboard: cfg.clipboardHistory = !cfg.clipboardHistory; Commit(Change::Other); break;
        case kMcpAdd: BeginTextEdit(kMcpAdd, L""); break;
        case kMcpImport: {
            auto servers = Engine::McpClient::Servers();
            std::vector<std::wstring> added;
            for (const auto& found : Engine::McpClient::FindInOtherApps()) {
                bool taken = false;
                for (const auto& s : servers) taken = taken || Util::ToLowerW(s.name) == Util::ToLowerW(found.name);
                if (taken) continue;
                servers.push_back(found);
                added.push_back(found.name);
            }
            if (added.empty()) { Toast(L"No new connectors found in Claude Code or Claude Desktop"); break; }
            cfg.mcpServersJson = Engine::McpClient::SerializeServers(servers);
            Commit(Change::Other);
            std::wstring names;
            for (const auto& n : added) names += (names.empty() ? L"" : L", ") + Engine::McpClient::ServerTitle(n);
            Toast(L"Added " + names);
            RefreshConnectorsInBackground(added, m_services.hwnd);
            break;
        }
        case kMcpRefresh: {
            std::vector<std::wstring> names;
            for (const auto& s : Engine::McpClient::Servers()) if (s.enabled) names.push_back(s.name);
            Engine::McpClient::StopAll();   // fresh processes, so updated servers are read again
            RefreshConnectorsInBackground(names, m_services.hwnd);
            RebuildRows();
            break;
        }
        case kMcpCopy: {
            std::wstring exe = Util::IsPackaged() ? std::wstring(L"wincast.exe") : Util::GetExePath();
            std::wstring escaped;
            for (wchar_t c : exe) { if (c == L'\\') escaped += L"\\\\"; else escaped += c; }
            const std::wstring json = L"{\n  \"mcpServers\": {\n    \"wincast\": { \"command\": \"" + escaped + L"\", \"args\": [\"--mcp\"] }\n  }\n}\n";
            const std::wstring text = json + L"\nClaude Code:  claude mcp add wincast -- \"" + exe + L"\" --mcp\n"
                                      L"Codex (config.toml):  [mcp_servers.wincast]  command = \"" + escaped + L"\"  args = [\"--mcp\"]\n";
            Toast(Util::CopyToClipboard(text) ? L"Copied: paste it into the app's MCP settings" : L"Couldn't copy");
            break;
        }

        // ---- AI
        case kAiActions: cfg.enableAiActions = !cfg.enableAiActions; Commit(Change::Other); break;
        case kAiConfirm: {
            const int idx = Wrap(cfg.aiPermission == L"always" ? 1 : 0, dir, 2);
            cfg.aiPermission = idx == 1 ? L"always" : L"auto";
            Commit(Change::Other);
            break;
        }
        case kSaveChats: cfg.aiSaveChats = !cfg.aiSaveChats; Commit(Change::Other); break;
        case kCommandLine:
            cfg.aiCommandLine = !cfg.aiCommandLine;
            Engine::Ai::Tools::SetCommandLineEnabled(cfg.aiCommandLine);
            Commit(Change::Other);
            break;
        case kClearChats: {
            if (GetTickCount64() >= m_clearChatsUntil) {   // the first press only asks for a second one
                m_clearChatsUntil = GetTickCount64() + 6000;
                m_rows = BuildRows();
                break;
            }
            m_clearChatsUntil = 0;
            const int n = Engine::ChatStore::RemoveAll();
            Toast(n == 1 ? std::wstring(L"1 chat deleted") : std::to_wstring(n) + L" chats deleted");
            RebuildRows();
            break;
        }
        case kGpu: cfg.ollamaGpuOnly = !cfg.ollamaGpuOnly; Commit(Change::Other); break;
        case kThink: cfg.ollamaThink = !cfg.ollamaThink; Commit(Change::Other); break;
        case kNumCtx:
            cfg.ollamaNumCtx = StepValue(cfg.ollamaNumCtx, dir, 2048, 16384, 1024);
            Commit(Change::Other);
            Toast(L"The model reloads once with the new size");
            break;
        case kKeepAlive: cfg.ollamaKeepAliveMinutes = StepValue(cfg.ollamaKeepAliveMinutes, dir, 0, 60, cfg.ollamaKeepAliveMinutes >= 10 ? 5 : 1); Commit(Change::Other); break;
        case kAutoStart: cfg.ollamaAutoStart = !cfg.ollamaAutoStart; Commit(Change::Other); break;
        case kModel: {
            auto models = Engine::OllamaClient::Instance().Models();
            std::vector<std::wstring> options = { L"" };
            for (const auto& m : models) options.push_back(m.name);
            int cur = 0;
            for (size_t i = 0; i < options.size(); ++i) if (Engine::OllamaClient::ModelMatches(options[i], cfg.ollamaModel) || options[i] == cfg.ollamaModel) cur = static_cast<int>(i);
            cfg.ollamaModel = options[static_cast<size_t>(Wrap(cur, dir, static_cast<int>(options.size())))];
            Commit(Change::Other);
            break;
        }
        case kEndpoint: BeginTextEdit(kEndpoint, cfg.ollamaEndpoint); break;
        case kRefreshModels:
            if (m_services.refreshModels) m_services.refreshModels();
            Toast(L"Checking Ollama…");
            break;
        case kShellMenu: {
            const std::wstring exe = Util::GetExePath();
            if (Engine::ShellIntegration::IsInstalled(exe)) {
                Engine::ShellIntegration::Uninstall();
                Toast(L"Removed from the right-click menu");
            } else {
                std::wstring error;
                Toast(Engine::ShellIntegration::Install(exe, error) ? L"Added to the right-click menu" : error);
            }
            RebuildRows();
            break;
        }

        // ---- About
        case kOpenConfig:
            ShellExecuteW(nullptr, L"open", ConfigManager::Instance().GetConfigFilePath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kOpenData:
            ShellExecuteW(nullptr, L"open", Util::GetDataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kOpenLogs:
            ShellExecuteW(nullptr, L"open", (Util::GetLocalDataDir() + L"\\logs").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kSendFeedback:
            if (m_services.sendFeedback) m_services.sendFeedback();
            break;
        case kWebsite:
            ShellExecuteW(nullptr, L"open", WINCAST_WEBSITE_URL, nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kPrivacy:
            ShellExecuteW(nullptr, L"open", WINCAST_WEBSITE_URL L"privacy.html", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kLicenses:
            ShellExecuteW(nullptr, L"open", WINCAST_WEBSITE_URL L"licenses.html", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kReload:
            ConfigManager::Instance().Load();
            Engine::Skills::Load(); // your own commands are read again too
            if (m_services.changed) {
                m_services.changed(Change::Theme);
                m_services.changed(Change::Activation);
                m_services.changed(Change::Layout);
                m_services.changed(Change::Rendering);
                m_services.changed(Change::Hotkeys);
            }
            m_rows = BuildRows();
            Toast(L"Settings reloaded");
            break;

        // ---- Shortcut list
        case kAddHotkey: OpenEditor(-1); break;

        // ---- Shortcut editor
        case kEdType: {
            int idx = Wrap(KindIndex(m_draft.type), dir, kActionKindCount);
            m_draft.type = kActionKinds[idx].id;
            if (m_draft.type == L"snap_window") m_draft.target = L"left";
            else if (IndexOf(kPositions, m_draft.target) >= 0) m_draft.target.clear();
            m_rows = BuildRows();
            break;
        }
        case kEdTarget:
            if (m_draft.type == L"snap_window") {
                int idx = Wrap(std::max(0, IndexOf(kPositions, m_draft.target)), dir, 8);
                m_draft.target = kPositions[idx];
                m_rows = BuildRows();
            } else {
                BeginTextEdit(kEdTarget, m_draft.target);
            }
            break;
        case kEdCapture: BeginCapture(); break;
        case kEdSave: if (CanSaveDraft()) SaveDraft(); break;
        case kEdDelete: DeleteBinding(m_editIndex); CloseEditor(); break;
        case kEdCancel: CloseEditor(); break;
        default: break;
    }
}

// ---- Shortcut editor --------------------------------------------------------------------------

void SettingsController::OpenEditor(int bindingIndex) {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    m_inEditor = true;
    m_editIndex = bindingIndex;
    m_hasChord = false;
    m_chordSeverity = 0;
    m_chordMessage.clear();
    m_capturing = false;
    if (bindingIndex >= 0 && bindingIndex < static_cast<int>(cfg.hotkeys.size())) {
        m_draft = cfg.hotkeys[static_cast<size_t>(bindingIndex)];
        m_hasChord = Hotkey::ParseChord(m_draft.keys, m_chordMods, m_chordVk);
        if (m_hasChord) ValidateDraft();
    } else {
        m_draft = HotkeyBinding{};
        m_draft.type = L"open_app";
    }
    m_selected = 1;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

void SettingsController::CloseEditor() {
    if (m_capturing) EndCapture(true);
    m_editingText = false;
    m_inEditor = false;
    m_tab = kTabHotkeys;
    m_selected = 0;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

void SettingsController::BeginCapture() {
    if (!m_services.hwnd) return;
    Hotkey::HotkeyManager::Instance().SuspendBindings(m_services.hwnd); // so our own shortcuts can't swallow the keys
    m_capturing = true;
    m_liveMods = 0;
    m_rows = BuildRows();
}

void SettingsController::EndCapture(bool resume) {
    m_capturing = false;
    m_captureForMacro = false;
    m_liveMods = 0;
    if (resume && m_services.hwnd) Hotkey::HotkeyManager::Instance().ResumeBindings(m_services.hwnd);
    m_rows = BuildRows();
}

SettingsController::Result SettingsController::OnCaptureKey(UINT vk) {
    auto down = [](int key) { return (GetKeyState(key) & 0x8000) != 0; };
    UINT mods = 0;
    if (down(VK_CONTROL)) mods |= Hotkey::kModCtrl;
    if (down(VK_MENU)) mods |= Hotkey::kModAlt;
    if (down(VK_SHIFT)) mods |= Hotkey::kModShift;
    if (down(VK_LWIN) || down(VK_RWIN)) mods |= Hotkey::kModWin;

    const bool isModifier = vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_MENU || vk == VK_LMENU ||
                            vk == VK_RMENU || vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LWIN || vk == VK_RWIN;
    if (isModifier) {
        m_liveMods = mods;
        m_rows = BuildRows();
        return Result::Handled;
    }
    if (vk == VK_ESCAPE && mods == 0) {
        EndCapture(true);
        return Result::Handled;
    }

    if (m_captureForMacro) {
        // a macro step: the combination as the controller actions write it ("ctrl+shift+s")
        const std::wstring chord = Util::ToLowerW(Hotkey::FormatChord(mods, vk));
        if (Engine::Actions::ParseChord(chord).empty()) Toast(L"That key can't be used in a macro");
        else if (Engine::Actions::IsDestructive(L"keys:" + chord)) Toast(L"That combination can close or delete things, so a macro never presses it");
        else if (m_macroDraft.steps.size() >= Engine::Pad::Macros::kMaxSteps) Toast(L"A macro can have at most 40 steps");
        else {
            Engine::Pad::Macros::Step st;
            st.kind = Engine::Pad::Macros::Step::Kind::Keys;
            st.value = chord;
            m_macroDraft.steps.push_back(std::move(st));
        }
        EndCapture(true);
        return Result::Handled;
    }

    m_chordMods = mods;
    m_chordVk = vk;
    m_hasChord = true;
    ValidateDraft();

    // Last check: does another program already own this combination? (our own are released while recording)
    if (m_chordSeverity != 2 && m_services.hwnd &&
        !Hotkey::HotkeyManager::Instance().IsFreeSystemWide(m_services.hwnd, m_chordMods, m_chordVk)) {
        m_chordSeverity = 2;
        m_chordMessage = L"Another program already uses this shortcut.";
    }
    EndCapture(true);
    return Result::Handled;
}

void SettingsController::ValidateDraft() {
    m_chordSeverity = 0;
    m_chordMessage.clear();
    if (!m_hasChord) return;

    Hotkey::ChordCheck check = Hotkey::CheckChord(m_chordMods, m_chordVk);
    if (check.severity == Hotkey::Severity::Blocked) {
        m_chordSeverity = 2;
        m_chordMessage = check.message;
        return;
    }
    if (check.severity == Hotkey::Severity::Warning) {
        m_chordSeverity = 1;
        m_chordMessage = check.message;
    }

    const auto& cfg = ConfigManager::Instance().GetConfig();
    for (size_t i = 0; i < cfg.hotkeys.size(); ++i) {
        if (static_cast<int>(i) == m_editIndex) continue;
        UINT mods = 0, vk = 0;
        if (Hotkey::ParseChord(cfg.hotkeys[i].keys, mods, vk) && mods == m_chordMods && vk == m_chordVk) {
            m_chordSeverity = 2;
            m_chordMessage = L"Already used by “" + DescribeBinding(cfg.hotkeys[i]) + L"”.";
            return;
        }
    }
    UINT amods = 0, avk = 0;
    if (Hotkey::HotkeyManager::Instance().ParseHotkey(cfg.activationKey, amods, avk) && avk != 0 &&
        (amods & ~static_cast<UINT>(MOD_NOREPEAT)) == m_chordMods && avk == m_chordVk) {
        m_chordSeverity = 2;
        m_chordMessage = L"That is the shortcut that opens Wincast.";
    }
}

bool SettingsController::CanSaveDraft() const {
    if (!m_hasChord || m_chordSeverity == 2) return false;
    if (m_draft.type == L"ask_ai") return true;
    return !Util::TrimW(m_draft.target).empty();
}

void SettingsController::SaveDraft() {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    HotkeyBinding b = m_draft;
    b.keys = Hotkey::FormatChord(m_chordMods, m_chordVk);
    b.target = Util::TrimW(b.target);
    if (m_editIndex >= 0 && m_editIndex < static_cast<int>(cfg.hotkeys.size())) cfg.hotkeys[static_cast<size_t>(m_editIndex)] = b;
    else cfg.hotkeys.push_back(b);

    ConfigManager::Instance().Save();
    if (m_services.changed) m_services.changed(Change::Hotkeys);
    CloseEditor();
    Toast(L"Shortcut saved: " + b.keys);
}

void SettingsController::DeleteBinding(int index) {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    if (index < 0 || index >= static_cast<int>(cfg.hotkeys.size())) return;
    std::wstring keys = cfg.hotkeys[static_cast<size_t>(index)].keys;
    cfg.hotkeys.erase(cfg.hotkeys.begin() + index);
    Commit(Change::Hotkeys);
    NormalizeSelection(-1);
    Toast(L"Removed " + keys);
}


// ---- Controller tab ----

namespace {

const wchar_t* const kPadModes[] = { L"ask", L"on", L"off" };
const wchar_t* const kPadModeLabels[] = { L"Ask", L"On", L"Off" };
const int kPadHintSteps[] = { 0, 150, 300, 700 };
const wchar_t* const kPadHintLabels[] = { L"Off", L"Fast", L"Normal", L"Slow" };
const wchar_t* const kWedgeNames[] = { L"Up", L"Up-right", L"Right", L"Down-right", L"Down", L"Down-left", L"Left", L"Up-left" };

Engine::Pad::Map PadMap() {
    Engine::Pad::Map m;
    m.SetOverrides(Engine::Pad::ParseOverrides(ConfigManager::Instance().GetConfig().controllerBindingsJson));
    m.SetCustomProfiles(Engine::Pad::ParseCustomProfiles(ConfigManager::Instance().GetConfig().controllerProfilesJson));
    return m;
}

// The profiles to pick from in Settings: Everywhere, the built-in app profiles, then the ones made by the AI
struct ProfileChoice { std::wstring id, title; bool custom = false; };
std::vector<ProfileChoice> PadProfileList() {
    std::vector<ProfileChoice> out;
    const auto map = PadMap();
    for (const auto& p : map.Profiles()) if (p.id == L"global") out.push_back({ p.id, p.title, false });
    for (const auto& p : map.Profiles()) if (!p.custom && p.id != L"global") out.push_back({ p.id, p.title, false });
    for (const auto& p : map.Profiles()) if (p.custom) out.push_back({ p.id, p.title + L" (made by AI)", true });
    return out;
}

std::wstring JoinList(const std::vector<std::wstring>& items) {
    std::wstring out;
    for (const auto& i : items) { if (!out.empty()) out += L", "; out += i; }
    return out;
}

bool ProcessRunning(const wchar_t* exe) {
    bool found = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = { sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) found = _wcsicmp(pe.szExeFile, exe) == 0;
    CloseHandle(snap);
    return found;
}

// The next action in the pick list (wraps); a custom chord ("keys:...") steps to the list's start or end
std::wstring StepAction(const std::wstring& current, int dir) {
    const auto list = Engine::Actions::PickList();
    auto it = std::find(list.begin(), list.end(), current);
    if (it == list.end()) return dir > 0 ? list.front() : list.back();
    const int idx = Wrap(static_cast<int>(it - list.begin()), dir, static_cast<int>(list.size()));
    return list[static_cast<size_t>(idx)];
}

} // namespace

std::vector<SettingsRow> SettingsController::BuildController() {
    namespace Pad = Engine::Pad;
    const auto& cfg = ConfigManager::Instance().GetConfig();
    const auto st = Engine::PadEngine::GetStatus();
    std::vector<SettingsRow> rows;

    rows.push_back(Row(RowKind::Header, 0, L"Controller"));
    std::wstring state;
    if (st.connected) {
        switch (st.state) {
            case Pad::State::Active: state = L" · in control"; break;
            case Pad::State::SteppedAside: state = L" · stepped aside for a game"; break;
            case Pad::State::Prompting: state = L" · asking"; break;
            case Pad::State::Off: state = L" · off"; break;
            default: state = L" · waiting: hold View + Menu to take control"; break;
        }
    }
    SettingsRow status = Row(RowKind::Note, 0, st.connected && !st.name.empty() ? st.name + (st.hid ? (st.bluetooth ? L" (Bluetooth)" : L" (USB)") : L"")
                                                                 : std::wstring(L"Controller"),
                             L"", Engine::PadEngine::BatteryText(st) + state);
    status.tone = st.connected ? 1 : 0;
    rows.push_back(std::move(status));
    if (st.connected) {
        // what the controller decided about the app in front (helps when something doesn't respond)
        const std::wstring diag = Engine::PadEngine::Diagnostics();
        if (!diag.empty()) rows.push_back(Row(RowKind::Note, 0, L"App in front", L"", diag.substr(0, 1) == L"i" ? Capitalised(diag) : diag));
    }
    SettingsRow wake = Row(RowKind::Button, kPadWake, Engine::PadEngine::Controlling() ? L"Hand control back" : L"Use the controller now",
                           Engine::PadEngine::Controlling() ? L"Hand back" : L"Take control", L"Same as holding View + Menu for a second");
    wake.enabled = st.connected && cfg.controllerMode != L"off";
    rows.push_back(std::move(wake));
    SettingsRow test = Row(RowKind::Note, 0, L"Button test",
                           L"", st.connected ? (m_padLive ? L"Pressed: " + Pad::ButtonsText(m_padLive) : std::wstring(L"Press any button on the controller")) : L"Connect a controller to try its buttons");
    test.tone = m_padLive ? 4 : 0;
    rows.push_back(std::move(test));

    SettingsRow mode = Row(RowKind::Choice, kPadMode, L"When a controller connects", L"",
                           L"Ask shows a card; On takes control right away; Off leaves controllers alone");
    for (const wchar_t* m : kPadModeLabels) mode.options.push_back(m);
    mode.optionIndex = std::max(0, IndexOf(kPadModes, cfg.controllerMode));
    rows.push_back(std::move(mode));
    rows.push_back(ToggleRow(kPadGameAside, L"Step aside for games", cfg.controllerGameAside,
                             L"Games read the controller too: Wincast lets go while one is in front"));
    rows.push_back(Row(RowKind::Text, kPadNever, L"Never in these apps", JoinList(cfg.controllerNeverApps),
                       L"Program names, separated by commas (e.g. obs64, vlc)"));
    rows.push_back(Row(RowKind::Text, kPadAlways, L"Never treated as games", JoinList(cfg.controllerAlwaysApps),
                       L"Wincast keeps control here even full screen. Press A when it steps aside by mistake, and it's added"));

    rows.push_back(Row(RowKind::Header, 0, L"Feel"));
    rows.push_back(Row(RowKind::Number, kPadPointer, L"Pointer speed", std::to_wstring(cfg.controllerPointerSpeed)));
    rows.push_back(Row(RowKind::Number, kPadAccel, L"Pointer acceleration", std::to_wstring(cfg.controllerAccel), L"Higher keeps small pushes slow and precise"));
    rows.push_back(Row(RowKind::Number, kPadScroll, L"Scroll speed", std::to_wstring(cfg.controllerScrollSpeed)));
    rows.push_back(Row(RowKind::Number, kPadDeadzone, L"Stick dead zone", std::to_wstring(cfg.controllerDeadzone) + L"%", L"Raise it if the pointer drifts on its own"));
    rows.push_back(Row(RowKind::Number, kPadHold, L"Hold time", std::to_wstring(cfg.controllerHoldMs) + L" ms", L"How long a press must last to count as a hold"));
    SettingsRow hints = Row(RowKind::Choice, kPadHints, L"Show what the buttons do", L"", L"After holding LB, RB or both for a moment");
    for (const wchar_t* h : kPadHintLabels) hints.options.push_back(h);
    int hintIdx = 0;
    for (int i = 0; i < 4; ++i) if (std::abs(kPadHintSteps[i] - cfg.controllerHintMs) < std::abs(kPadHintSteps[hintIdx] - cfg.controllerHintMs)) hintIdx = i;
    hints.optionIndex = hintIdx;
    rows.push_back(std::move(hints));
    {
        SettingsRow vib = Row(RowKind::Choice, kPadHaptics, L"Vibration", L"",
                              L"Short buzzes that say what happened: a layer opening, a wheel slice, a hop landing, a refused button");
        vib.options = { L"Off", L"Low", L"Normal", L"Strong" };
        vib.optionIndex = std::clamp(cfg.controllerHaptics, 0, 3);
        rows.push_back(std::move(vib));
        rows.push_back(Row(RowKind::Number, kPadIdle, L"Hand back after", cfg.controllerIdleMinutes == 0 ? std::wstring(L"Never") : std::to_wstring(cfg.controllerIdleMinutes) + L" min",
                           L"Untouched this long, the controller lets go (View + Menu takes it again)"));
        rows.push_back(Row(RowKind::Button, kPadPractice, L"One-minute practice", L"Start", L"Pointer, click, scroll, the hint panel and the wheel, one step at a time"));
    }
    {
        const int measured = Engine::PadEngine::AutoDeadzone();
        rows.push_back(ToggleRow(kPadDeadzoneAuto, L"Automatic dead zone", cfg.controllerDeadzoneAuto,
                                 cfg.controllerDeadzoneAuto ? (measured > 0 ? L"Measured from your resting sticks: " + std::to_wstring(measured) + L"%"
                                                                            : std::wstring(L"Measured while the sticks rest; until then the dead zone setting is used"))
                                                            : std::wstring(L"Off: the dead zone setting is used")));
        rows.push_back(ToggleRow(kPadKinetic, L"Kinetic scrolling", cfg.controllerKinetic,
                                 L"Flick the right stick and let go: the page keeps moving and slows down"));
        static const wchar_t* const kBig[] = { L"auto", L"on", L"off" };
        SettingsRow big = Row(RowKind::Choice, kPadBigScreen, L"Big-screen mode", L"",
                              L"Bigger panels and a ring around the pointer, for a TV across the room. Auto: on a screen of 40 inches or more");
        big.options = { L"Auto", L"On", L"Off" };
        big.optionIndex = std::max(0, IndexOf(kBig, cfg.controllerBigScreen));
        rows.push_back(std::move(big));
    }
    rows.push_back(ToggleRow(kPadDpadLockout, L"D-pad ignores diagonals", cfg.controllerDpadLockout,
                             L"While one direction is held, the others don't count (stops a rocked press from adding a second arrow)"));

    // ---- Back paddles
    rows.push_back(Row(RowKind::Header, 0, L"Back paddles"));
    auto paddleRow = [&](int id, const wchar_t* name, int which, const std::wstring& ids) {
        const uint32_t mask = Pad::ButtonsFromIds(ids);
        std::wstring hint = m_paddleCapture == which ? std::wstring(L"Press the paddle now (Esc cancels)")
                          : mask ? L"Sends " + Pad::ButtonsText(mask) + L". Enter to set up again, Del to forget"
                                 : std::wstring(L"Not set up. Enter, then press the paddle");
        SettingsRow r = Row(RowKind::Button, id, name, mask ? L"Set up again" : L"Set up", hint);
        if (m_paddleCapture == which) r.tone = 4;
        rows.push_back(std::move(r));
    };
    paddleRow(kPadPaddleLeft, L"Left paddle", 1, cfg.controllerPaddleLeft);
    paddleRow(kPadPaddleRight, L"Right paddle", 2, cfg.controllerPaddleRight);
    rows.push_back(Row(RowKind::Note, 0, L"How paddles work", L"",
                       L"They copy other buttons. Program each to press several at once (e.g. L3 + R3 + A and L3 + R3 + B) and Wincast "
                       L"tells them apart; or let them copy L3 and R3. EvoFox Elite X2: hold M1 or M2, press START, then press what it should send"));
    rows.push_back(Row(RowKind::Note, 0, L"What they do", L"",
                       L"Left: tap = previous window, hold = the Paddle layer. Right: tap = voice typing, hold = talk to Wincast's AI"));

    // ---- Macros
    rows.push_back(Row(RowKind::Header, 0, L"Macros"));
    {
        const auto macros = Pad::Macros::Parse(cfg.controllerMacrosJson);
        for (size_t i = 0; i < macros.size() && i < 30; ++i)
            rows.push_back(Row(RowKind::Button, kPadMacroBase + static_cast<int>(i), macros[i].name, L"Edit", Pad::Macros::Summary(macros[i])));
        rows.push_back(Row(RowKind::Button, kPadMacroNew, L"New macro", L"Create",
                           L"Keys, text, actions and pauses in a row; then give it to any button (the Paddle layer is a good home)"));
    }

    rows.push_back(Row(RowKind::Header, 0, L"What the buttons do"));
    const auto profiles = PadProfileList();
    m_padProfile = std::clamp(m_padProfile, 0, static_cast<int>(profiles.size()) - 1);
    rows.push_back(Row(RowKind::Choice, kPadProfile, L"Profile", profiles[static_cast<size_t>(m_padProfile)].title,
                       L"Left / right to pick. An app's profile wins over Everywhere while that app is in front"));
    {
        HWND prev = m_services.previousWindow ? m_services.previousWindow() : nullptr;
        std::wstring app;
        if (prev && IsWindow(prev)) {
            const int len = GetWindowTextLengthW(prev);
            app.assign(static_cast<size_t>(std::max(len, 0)) + 1, L'\0');
            GetWindowTextW(prev, app.data(), len + 1);
            app.resize(static_cast<size_t>(std::max(len, 0)));
            if (app.size() > 40) app = app.substr(0, 40) + L"\u2026";
        }
        SettingsRow make = Row(RowKind::Button, kPadMakeLayout, L"Make a layout with AI", m_layoutBusy ? L"Working\u2026" : L"Make",
                               app.empty() ? std::wstring(L"Open the app first, then Wincast: the AI reads its shortcuts and suggests buttons")
                                           : L"For \u201C" + app + L"\u201D: the AI reads its shortcuts and suggests buttons; you choose what to keep");
        make.enabled = !m_layoutBusy && !app.empty();
        rows.push_back(std::move(make));
    }
    if (profiles[static_cast<size_t>(m_padProfile)].custom)
        rows.push_back(Row(RowKind::Button, kPadProfileDelete, L"Delete this profile", L"Delete", L"The app goes back to the Everywhere buttons"));
    rows.push_back(Row(RowKind::Choice, kPadLayer, L"Layer", Pad::LayerTitle(static_cast<Pad::Layer>(m_padLayer)),
                       L"Left / right to switch; the rows below are that layer's buttons"));

    const auto map = PadMap();
    const std::wstring profileId = profiles[static_cast<size_t>(m_padProfile)].id;
    m_padRows.clear();
    if (static_cast<Pad::Layer>(m_padLayer) == Pad::Layer::Wheel) {
        for (int i = 0; i < 8; ++i) {
            rows.push_back(Row(RowKind::Choice, kPadWedgeBase + i, std::wstring(L"Wedge: ") + kWedgeNames[i],
                               Engine::Actions::Title(map.Wedge(profileId == L"global" ? L"" : profileId, i)),
                               i == 0 ? L"Hold View, push the right stick to a wedge, let go of View" : L""));
        }
    } else {
        m_padRows = map.EditableRows(profileId, static_cast<Pad::Layer>(m_padLayer));
        for (size_t i = 0; i < m_padRows.size() && i < 60; ++i) {
            const auto& b = m_padRows[i];
            std::wstring label = Pad::ButtonLabel(b.button);
            if (b.when == Pad::When::Tap) label += L"  · tap";
            else if (b.when == Pad::When::Hold) label += L"  · hold";
            std::wstring action = b.action;
            if (action.empty() && profileId != L"global") {
                const std::wstring inherited = map.Action(L"global", b.layer, b.button, b.when);
                if (!inherited.empty()) action = L"";   // shown as inherited below
                rows.push_back(Row(RowKind::Choice, kPadBindBase + static_cast<int>(i), label,
                                   inherited.empty() ? L"Nothing" : L"As everywhere", inherited.empty() ? L"" : Engine::Actions::Title(inherited)));
                continue;
            }
            rows.push_back(Row(RowKind::Choice, kPadBindBase + static_cast<int>(i), label, Engine::Actions::Title(action)));
        }
    }
    rows.push_back(Row(RowKind::Button, kPadReset, L"Reset all buttons", L"Reset", L"Back to the built-in map (your other controller settings stay)"));

    rows.push_back(Row(RowKind::Header, 0, L"Good to know"));
    rows.push_back(Row(RowKind::Note, 0, L"Home button", L"",
                       L"Windows' Game Bar takes it. Settings > Gaming > Game Bar can let it go"));
    if (ProcessRunning(L"steam.exe")) {
        SettingsRow steam = Row(RowKind::Note, 0, L"Steam is running", L"",
                                L"If Steam Input's Desktop Layout is on, every button would act twice: turn it off in Steam's controller settings");
        steam.tone = 2;
        rows.push_back(std::move(steam));
    }
    return rows;
}

bool SettingsController::OnPad(bool capture, uint32_t buttons) {
    if (capture || m_inEditor || m_macroEditing || m_tab != kTabController) return false;
    if (buttons == m_padLive) return false;
    m_padLive = buttons;
    // only the test row changes: rebuild without moving the selection
    const int sel = m_selected;
    const float scroll = m_scroll;
    m_rows = BuildRows();
    m_selected = std::clamp(sel, 0, static_cast<int>(m_rows.size()) - 1);
    m_scroll = scroll;
    return true;
}

bool SettingsController::ActivateController(const SettingsRow& row, int dir) {
    namespace Pad = Engine::Pad;
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    const auto profiles = PadProfileList();
    const std::wstring profileId = profiles[static_cast<size_t>(std::clamp(m_padProfile, 0, static_cast<int>(profiles.size()) - 1))].id;
    auto saveMap = [&](const Pad::Map& m) {
        cfg.controllerBindingsJson = Pad::SerializeOverrides(m.GetOverrides());
        Commit(Change::Other);
    };
    if (row.id >= kPadBindBase && row.id < kPadBindBase + 60) {
        const size_t i = static_cast<size_t>(row.id - kPadBindBase);
        if (i >= m_padRows.size()) return true;
        auto m = PadMap();
        const auto& b = m_padRows[i];
        m.Set(profileId, b.layer, b.button, b.when, StepAction(b.action, dir));
        saveMap(m);
        return true;
    }
    if (row.id >= kPadMacroBase && row.id < kPadMacroBase + 30) {
        OpenMacroEditor(row.id - kPadMacroBase);
        return true;
    }
    if (row.id >= kPadWedgeBase && row.id < kPadWedgeBase + 8) {
        auto m = PadMap();
        const int w = row.id - kPadWedgeBase;
        m.SetWedge(profileId, w, StepAction(m.Wedge(profileId == L"global" ? L"" : profileId, w), dir));
        saveMap(m);
        return true;
    }
    switch (row.id) {
        case kPadWake: Engine::PadEngine::Wake(); return true;
        case kPadPaddleLeft:
        case kPadPaddleRight:
            if (!Engine::PadEngine::GetStatus().connected) { Toast(L"Connect the controller first"); return true; }
            m_paddleCapture = row.id == kPadPaddleLeft ? 1 : 2;
            Engine::PadEngine::SetRawCapture(true);
            m_rows = BuildRows();
            return true;
        case kPadMacroNew: OpenMacroEditor(-1); return true;
        case kPadMakeLayout: {
            HWND prev = m_services.previousWindow ? m_services.previousWindow() : nullptr;
            if (!prev || !IsWindow(prev) || !m_services.makeLayout) { Toast(L"Open the app first, then Wincast"); return true; }
            m_layoutBusy = true;
            m_services.makeLayout(prev);
            Toast(L"Reading its shortcuts and asking your AI\u2026");
            m_rows = BuildRows();
            return true;
        }
        case kPadMode:
            cfg.controllerMode = kPadModes[Wrap(std::max(0, IndexOf(kPadModes, cfg.controllerMode)), dir, 3)];
            Commit(Change::Other);
            if (cfg.controllerMode != L"off") Engine::PadEngine::DevicesChanged();
            return true;
        case kPadGameAside: cfg.controllerGameAside = !cfg.controllerGameAside; Commit(Change::Other); return true;
        case kPadNever: BeginTextEdit(kPadNever, JoinList(cfg.controllerNeverApps)); return true;
        case kPadPointer: cfg.controllerPointerSpeed = StepValue(cfg.controllerPointerSpeed, dir, 1, 10, 1); Commit(Change::Other); return true;
        case kPadAccel: cfg.controllerAccel = StepValue(cfg.controllerAccel, dir, 1, 10, 1); Commit(Change::Other); return true;
        case kPadScroll: cfg.controllerScrollSpeed = StepValue(cfg.controllerScrollSpeed, dir, 1, 10, 1); Commit(Change::Other); return true;
        case kPadDeadzone: cfg.controllerDeadzone = StepValue(cfg.controllerDeadzone, dir, 6, 40, 2); Commit(Change::Other); return true;
        case kPadHold: cfg.controllerHoldMs = StepValue(cfg.controllerHoldMs, dir, 250, 1000, 50); Commit(Change::Other); return true;
        case kPadHints: {
            int idx = 0;
            for (int i = 0; i < 4; ++i) if (kPadHintSteps[i] == cfg.controllerHintMs) idx = i;
            cfg.controllerHintMs = kPadHintSteps[Wrap(idx, dir, 4)];
            Commit(Change::Other);
            return true;
        }
        case kPadRumble: cfg.controllerRumble = !cfg.controllerRumble; Commit(Change::Other); return true;
        case kPadHaptics:
            cfg.controllerHaptics = Wrap(std::clamp(cfg.controllerHaptics, 0, 3), dir, 4);
            cfg.controllerRumble = cfg.controllerHaptics > 0;
            Commit(Change::Other);
            if (cfg.controllerHaptics > 0) Engine::PadEngine::PlayCue(Pad::Haptics::Cue::Choose);   // feel the new strength
            return true;
        case kPadIdle: {
            static const int kSteps[] = { 0, 5, 10, 20, 30, 60 };
            int idx = 0;
            for (int i = 0; i < 6; ++i) if (kSteps[i] == cfg.controllerIdleMinutes) idx = i;
            cfg.controllerIdleMinutes = kSteps[Wrap(idx, dir, 6)];
            Commit(Change::Other);
            return true;
        }
        case kPadPractice:
            if (!Engine::PadEngine::Controlling()) { Toast(L"Take control with the controller first (View + Menu), then start it"); return true; }
            Engine::PadEngine::StartPractice();
            Toast(L"Practice started: look at the bottom of the screen");
            return true;
        case kPadAlways: BeginTextEdit(kPadAlways, JoinList(cfg.controllerAlwaysApps)); return true;
        case kPadDpadLockout: cfg.controllerDpadLockout = !cfg.controllerDpadLockout; Commit(Change::Other); return true;
        case kPadDeadzoneAuto: cfg.controllerDeadzoneAuto = !cfg.controllerDeadzoneAuto; Commit(Change::Other); return true;
        case kPadKinetic: cfg.controllerKinetic = !cfg.controllerKinetic; Commit(Change::Other); return true;
        case kPadBigScreen: {
            static const wchar_t* const kBig[] = { L"auto", L"on", L"off" };
            cfg.controllerBigScreen = kBig[Wrap(std::max(0, IndexOf(kBig, cfg.controllerBigScreen)), dir, 3)];
            Commit(Change::Other);
            return true;
        }
        case kPadProfile: m_padProfile = Wrap(m_padProfile, dir, static_cast<int>(profiles.size())); m_rows = BuildRows(); return true;
        case kPadProfileDelete: {
            auto custom = Pad::ParseCustomProfiles(cfg.controllerProfilesJson);
            custom.erase(std::remove_if(custom.begin(), custom.end(), [&](const Pad::Profile& p) { return p.id == profileId; }), custom.end());
            cfg.controllerProfilesJson = Pad::SerializeCustomProfiles(custom);
            // and the user's changes to it
            auto overrides = Pad::ParseOverrides(cfg.controllerBindingsJson);
            for (auto it = overrides.begin(); it != overrides.end();) it = it->first.rfind(profileId + L"/", 0) == 0 ? overrides.erase(it) : std::next(it);
            cfg.controllerBindingsJson = Pad::SerializeOverrides(overrides);
            m_padProfile = 0;
            Commit(Change::Other);
            Toast(L"Profile deleted");
            return true;
        }
        case kPadLayer: m_padLayer = Wrap(m_padLayer, dir, Pad::kLayerCount); m_rows = BuildRows(); return true;
        case kPadReset:
            cfg.controllerBindingsJson = "{}";
            Commit(Change::Other);
            Toast(L"Buttons are back to the built-in map");
            return true;
        default:
            return false;
    }
}



// ---- Paddles and macros ---------------------------------------------------------------------------

namespace {
int BitCount(uint32_t v) { int n = 0; for (; v; v &= v - 1) ++n; return n; }

// What a macro step can run: every catalog action except Wincast's own held features and other macros
std::vector<std::wstring> MacroActions() {
    std::vector<std::wstring> out;
    for (const auto& id : Engine::Actions::PickList()) {
        if (id.empty() || id.rfind(L"macro:", 0) == 0 || id == L"wincast_dwim" || Engine::Actions::IsDestructive(id)) continue;
        out.push_back(id);
    }
    return out;
}
} // namespace

void SettingsController::OnPaddleCaptured(uint32_t buttons, bool together) {
    namespace Pad = Engine::Pad;
    const int which = m_paddleCapture;
    m_paddleCapture = 0;
    if (!which || !buttons) { m_rows = BuildRows(); return; }
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    std::wstring& slot = which == 1 ? cfg.controllerPaddleLeft : cfg.controllerPaddleRight;
    const std::wstring& other = which == 1 ? cfg.controllerPaddleRight : cfg.controllerPaddleLeft;
    const std::wstring name = which == 1 ? L"Left paddle" : L"Right paddle";
    const std::wstring sent = Pad::ButtonsText(buttons);
    if (Pad::ButtonsFromIds(other) == buttons) {
        Toast(L"That's what the other paddle sends: program the two differently");
    } else if (BitCount(buttons) == 1) {
        if (buttons & (Pad::L3 | Pad::R3)) {
            slot = Pad::IdsFromButtons(buttons);
            Commit(Change::Other);
            Toast(name + L" set: it copies " + sent + L", which now works as the paddle");
        } else {
            Toast(name + L" copies " + sent + L". Program it to copy L3, R3 or several buttons at once first");
        }
    } else if (together) {
        slot = Pad::IdsFromButtons(buttons);
        Commit(Change::Other);
        Toast(name + L" recognised: it sends " + sent);
    } else {
        Toast(name + L" presses its buttons one after another; Wincast can only tell it apart when they come together");
    }
    m_rows = BuildRows();
}

void SettingsController::OpenMacroEditor(int index) {
    namespace M = Engine::Pad::Macros;
    const auto macros = M::Parse(ConfigManager::Instance().GetConfig().controllerMacrosJson);
    if (index >= 0 && index < static_cast<int>(macros.size())) {
        m_macroDraft = macros[static_cast<size_t>(index)];
        m_macroIndex = index;
    } else {
        m_macroDraft = M::Macro{};
        m_macroDraft.id = M::NewId(macros);
        m_macroDraft.name = L"Macro " + std::to_wstring(macros.size() + 1);
        m_macroIndex = -1;
    }
    m_macroEditing = true;
    m_macroActionPick = 0;
    m_selected = 0;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

void SettingsController::CloseMacroEditor() {
    if (m_capturing) EndCapture(true);
    m_editingText = false;
    m_macroEditing = false;
    m_tab = kTabController;
    m_selected = 0;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

std::vector<SettingsRow> SettingsController::BuildMacroEditor() {
    namespace M = Engine::Pad::Macros;
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Text, kMacName, L"Name", m_macroDraft.name));
    rows.push_back(Row(RowKind::Header, 0, L"Steps, in order"));
    if (m_macroDraft.steps.empty()) rows.push_back(Row(RowKind::Note, 0, L"No steps yet: add some below"));
    for (size_t i = 0; i < m_macroDraft.steps.size() && i < M::kMaxSteps; ++i)
        rows.push_back(Row(RowKind::Button, kMacStepBase + static_cast<int>(i), std::to_wstring(i + 1) + L".  " + M::StepText(m_macroDraft.steps[i]), L"Remove"));

    rows.push_back(Row(RowKind::Header, 0, L"Add a step"));
    const bool recording = m_capturing && m_captureForMacro;
    SettingsRow keys = Row(RowKind::Button, kMacAddKeys, L"Key combination", recording ? L"Press keys\u2026" : L"Record",
                           recording ? L"Press the combination now (Esc cancels)" : L"Press the keys the macro should press, e.g. Ctrl+S");
    if (recording) keys.tone = 4;
    rows.push_back(std::move(keys));
    rows.push_back(Row(RowKind::Button, kMacAddText, L"Text to type", L"Add", L"Typed into whatever has the focus"));
    wchar_t wait[32];
    swprintf_s(wait, L"%.1f s", m_macroWaitMs / 1000.0);
    rows.push_back(Row(RowKind::Number, kMacWaitLen, L"Pause length", wait));
    rows.push_back(Row(RowKind::Button, kMacAddWait, L"Add the pause", L"Add", L"Gives an app time to open a menu or a window"));
    const auto actions = MacroActions();
    const std::wstring pick = actions.empty() ? std::wstring() : actions[std::min(m_macroActionPick, actions.size() - 1)];
    rows.push_back(Row(RowKind::Choice, kMacAction, L"Action", Engine::Actions::Title(pick), L"Left / right to pick any controller action"));
    rows.push_back(Row(RowKind::Button, kMacAddAction, L"Add the action", L"Add"));

    rows.push_back(Row(RowKind::Header, 0, L""));
    rows.push_back(Row(RowKind::Button, kMacSave, L"Save macro", L"Save", L"Then give it to a button: macros are at the top of every button's list"));
    if (m_macroIndex >= 0) rows.push_back(Row(RowKind::Button, kMacDelete, L"Delete macro", L"Delete", L"Buttons that ran it go back to doing nothing"));
    rows.push_back(Row(RowKind::Button, kMacCancel, L"Cancel", L"Cancel"));
    return rows;
}

bool SettingsController::ActivateMacro(const SettingsRow& row, int dir) {
    namespace M = Engine::Pad::Macros;
    auto full = [&]() {
        if (m_macroDraft.steps.size() < M::kMaxSteps) return false;
        Toast(L"A macro can have at most 40 steps");
        return true;
    };
    if (row.id >= kMacStepBase && row.id < kMacStepBase + static_cast<int>(M::kMaxSteps)) {
        const size_t i = static_cast<size_t>(row.id - kMacStepBase);
        if (i < m_macroDraft.steps.size()) m_macroDraft.steps.erase(m_macroDraft.steps.begin() + static_cast<std::ptrdiff_t>(i));
        m_rows = BuildRows();
        NormalizeSelection(-1);
        return true;
    }
    switch (row.id) {
        case kMacName: BeginTextEdit(kMacName, m_macroDraft.name); return true;
        case kMacAddKeys:
            if (full()) return true;
            m_captureForMacro = true;
            BeginCapture();
            m_captureForMacro = true;   // BeginCapture rebuilt the rows; keep the flag
            m_rows = BuildRows();
            return true;
        case kMacAddText: if (!full()) BeginTextEdit(kMacAddText, L""); return true;
        case kMacWaitLen: m_macroWaitMs = StepValue(m_macroWaitMs, dir, 100, M::kMaxWaitMs, 100); m_rows = BuildRows(); return true;
        case kMacAddWait: {
            if (full()) return true;
            M::Step st;
            st.kind = M::Step::Kind::Wait;
            st.ms = m_macroWaitMs;
            m_macroDraft.steps.push_back(st);
            m_rows = BuildRows();
            return true;
        }
        case kMacAction: {
            const auto actions = MacroActions();
            if (!actions.empty()) m_macroActionPick = static_cast<size_t>(Wrap(static_cast<int>(std::min(m_macroActionPick, actions.size() - 1)), dir, static_cast<int>(actions.size())));
            m_rows = BuildRows();
            return true;
        }
        case kMacAddAction: {
            if (full()) return true;
            const auto actions = MacroActions();
            if (actions.empty()) return true;
            M::Step st;
            st.kind = M::Step::Kind::Action;
            st.value = actions[std::min(m_macroActionPick, actions.size() - 1)];
            m_macroDraft.steps.push_back(std::move(st));
            m_rows = BuildRows();
            return true;
        }
        case kMacSave: {
            std::wstring why;
            if (!M::Validate(m_macroDraft, why)) { Toast(why); return true; }
            auto& cfg = ConfigManager::Instance().GetMutableConfig();
            auto macros = M::Parse(cfg.controllerMacrosJson);
            bool replaced = false;
            for (auto& m : macros) if (m.id == m_macroDraft.id) { m = m_macroDraft; replaced = true; }
            if (!replaced) {
                if (macros.size() >= 30) { Toast(L"You can keep up to 30 macros"); return true; }
                macros.push_back(m_macroDraft);
            }
            cfg.controllerMacrosJson = M::Serialize(macros);
            const std::wstring name = m_macroDraft.name;
            Commit(Change::Other);
            CloseMacroEditor();
            Toast(L"Saved \u201C" + name + L"\u201D. Pick it for a button under What the buttons do");
            return true;
        }
        case kMacDelete: {
            auto& cfg = ConfigManager::Instance().GetMutableConfig();
            auto macros = M::Parse(cfg.controllerMacrosJson);
            macros.erase(std::remove_if(macros.begin(), macros.end(), [&](const M::Macro& m) { return m.id == m_macroDraft.id; }), macros.end());
            cfg.controllerMacrosJson = M::Serialize(macros);
            // buttons that ran it now do nothing
            auto overrides = Engine::Pad::ParseOverrides(cfg.controllerBindingsJson);
            const std::wstring action = L"macro:" + m_macroDraft.id;
            for (auto it = overrides.begin(); it != overrides.end();) it = it->second == action ? overrides.erase(it) : std::next(it);
            cfg.controllerBindingsJson = Engine::Pad::SerializeOverrides(overrides);
            Commit(Change::Other);
            CloseMacroEditor();
            Toast(L"Macro deleted");
            return true;
        }
        case kMacCancel: CloseMacroEditor(); return true;
        default: return false;
    }
}


// ---- The AI's controller layout ---------------------------------------------------------------------------

void SettingsController::OnLayoutReady(bool ok, const std::wstring& text, const std::wstring& exe, const std::wstring& title) {
    m_layoutBusy = false;
    if (!ok) { Toast(text.empty() ? std::wstring(L"The AI didn't answer") : text); m_rows = BuildRows(); return; }
    std::wstring aiTitle, error;
    auto proposals = Engine::Pad::LayoutAi::ParseReply(text, aiTitle, error);
    if (proposals.empty()) { Toast(error); m_rows = BuildRows(); return; }
    m_layoutProposals = std::move(proposals);
    m_layoutExe = exe;
    m_layoutTitle = !aiTitle.empty() ? aiTitle : (!title.empty() ? title : exe);
    m_layoutPreview = true;
    m_selected = 0;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

std::vector<SettingsRow> SettingsController::BuildLayoutPreview() {
    namespace Pad = Engine::Pad;
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Note, 0, L"Suggested by your AI from the app's own shortcuts. Turn off what you don't want, then save."));
    for (size_t i = 0; i < m_layoutProposals.size(); ++i) {
        const auto& p = m_layoutProposals[i];
        std::wstring where = std::wstring(Pad::LayerTitle(p.binding.layer));
        const size_t paren = where.find(L" (");
        if (paren != std::wstring::npos) where = where.substr(0, paren);
        std::wstring label = where + L" \u00B7 " + Pad::ButtonLabel(p.binding.button);
        if (p.binding.when == Pad::When::Tap) label += L" tap";
        else if (p.binding.when == Pad::When::Hold) label += L" hold";
        std::wstring hint = Engine::Actions::Title(p.binding.action);
        if (!p.why.empty()) hint = p.why + L"  (" + hint + L")";
        rows.push_back(ToggleRow(kLayoutRowBase + static_cast<int>(i), label, p.keep, hint));
    }
    rows.push_back(Row(RowKind::Header, 0, L""));
    rows.push_back(Row(RowKind::Button, kLayoutSave, L"Save as a profile", L"Save",
                       L"Used whenever " + m_layoutExe + L" is in front; change any button later under What the buttons do"));
    rows.push_back(Row(RowKind::Button, kLayoutCancel, L"Cancel", L"Cancel"));
    return rows;
}

bool SettingsController::ActivateLayout(const SettingsRow& row) {
    namespace Pad = Engine::Pad;
    if (row.id >= kLayoutRowBase && row.id < kLayoutRowBase + 24) {
        const size_t i = static_cast<size_t>(row.id - kLayoutRowBase);
        if (i < m_layoutProposals.size()) m_layoutProposals[i].keep = !m_layoutProposals[i].keep;
        m_rows = BuildRows();
        return true;
    }
    if (row.id == kLayoutCancel) {
        m_layoutPreview = false;
        m_tab = kTabController;
        m_rows = BuildRows();
        NormalizeSelection(1);
        return true;
    }
    if (row.id != kLayoutSave) return false;
    Pad::Profile prof;
    prof.custom = true;
    prof.exe = Util::ToLowerW(m_layoutExe);
    prof.id = L"app:" + prof.exe;
    prof.title = m_layoutTitle;
    for (const auto& p : m_layoutProposals) if (p.keep) prof.bindings.push_back(p.binding);
    if (prof.bindings.empty()) { Toast(L"Keep at least one button"); return true; }
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    auto custom = Pad::ParseCustomProfiles(cfg.controllerProfilesJson);
    custom.erase(std::remove_if(custom.begin(), custom.end(), [&](const Pad::Profile& p) { return p.id == prof.id; }), custom.end());
    custom.push_back(prof);
    cfg.controllerProfilesJson = Pad::SerializeCustomProfiles(custom);
    m_layoutPreview = false;
    m_tab = kTabController;
    // show the new profile in the chooser
    Commit(Change::Other);
    const auto list = PadProfileList();
    for (size_t i = 0; i < list.size(); ++i) if (list[i].id == prof.id) m_padProfile = static_cast<int>(i);
    m_rows = BuildRows();
    NormalizeSelection(1);
    Toast(L"Saved: " + std::to_wstring(prof.bindings.size()) + L" buttons for " + prof.title);
    return true;
}

// ---- First-run welcome --------------------------------------------------------------------------

std::vector<SettingsRow> SettingsController::BuildWelcome() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    auto note = [&](std::wstring label, std::wstring hint = L"") { rows.push_back(Row(RowKind::Note, 0, std::move(label), L"", std::move(hint))); };
    auto next = [&](const wchar_t* label, const wchar_t* caption) { rows.push_back(Row(RowKind::Button, kWelcomeNext, label, caption)); };

    switch (m_tab) {
        case 0: {
            note(L"Wincast finds apps, files, settings and answers as you type. Pick how you'd like to open it.");
            const int idx = IndexOf(kWelcomeKeys, cfg.activationKey);
            SettingsRow key = Row(RowKind::Choice, kWelcomeKey, L"Open Wincast with", idx >= 0 ? kWelcomeKeyNames[idx] : cfg.activationKey,
                                  cfg.activationKey == L"Win"
                                      ? L"Tap the Windows key on its own; Win shortcuts still work"
                                      : L"The Windows key keeps opening Start");
            for (const wchar_t* n : kWelcomeKeyNames) key.options.push_back(n);
            key.optionIndex = idx;
            rows.push_back(std::move(key));

            rows.push_back(Row(RowKind::Header, 0, L"Shortcuts Wincast adds"));
            auto shortcut = [&](const std::wstring& keys, const wchar_t* what) {
                if (!keys.empty()) note(keys + L"   " + what);
            };
            shortcut(cfg.writingHotkey, L"Writing tools on the text you selected (rewrite, summarize, translate)");
            shortcut(cfg.ocrHotkey, L"Read text on screen: drag a box over an image, a video or an app");
            shortcut(cfg.folderJumpHotkey, L"In an Open or Save dialog: jump to a folder open in File Explorer");
            if (cfg.enableWindowHotkeys) note(L"Alt+Win+arrows   Snap the window you're in to a side or corner");
            note(L"Turn any of them off or change them in Settings > General.");
            rows.push_back(ToggleRow(kClipboard, L"Clipboard history", cfg.clipboardHistory,
                                     L"Encrypted on this PC. Type \u201Cclip\u201D or press " +
                                         (cfg.clipboardHotkey.empty() ? std::wstring(L"its shortcut") : cfg.clipboardHotkey)));
            next(L"Next: AI", L"Next");
            break;
        }
        case 1: {
            const size_t models = Engine::OllamaClient::Instance().Models().size();
            const std::wstring status = m_services.aiStatus ? m_services.aiStatus() : std::wstring();
            if (cfg.aiProvider != L"ollama") {
                note(L"Questions go to your cloud AI provider (" + cfg.aiProvider + L")", L"Your key is kept encrypted for your Windows account");
            } else if (models > 0) {
                note(L"Ollama is ready with " + std::to_wstring(models) + (models == 1 ? L" model" : L" models"),
                     L"It runs AI on this PC: private and free. Type /ai and a question to try it");
            } else {
                note(L"Ollama isn't installed or has no models yet", status.empty() ? std::wstring(L"Ollama runs AI models on this PC: private and free") : status);
                rows.push_back(Row(RowKind::Button, kWelcomeOllama, L"Get Ollama", L"Open website",
                                   L"Install it, then pick a model in Settings > AI"));
            }
            note(L"Prefer a cloud AI? OpenAI, Anthropic, Google, OpenRouter and others are in Settings > AI.");
            rows.push_back(ToggleRow(kAiActions, L"Let the AI do things on this PC", cfg.enableAiActions,
                                     L"Open apps, arrange windows, sort files. It never deletes files"));
            note(L"No AI for now? Everything else in Wincast works without it.");
            next(L"Next: privacy", L"Next");
            break;
        }
        case 2: {
            rows.push_back(Row(RowKind::Header, 0, L"Stays on this PC"));
            note(L"Your searches, settings, saved chats and clipboard history");
            note(L"Reading text on screen (Windows' own text recognition)");
            note(L"AI answers from Ollama, when Ollama runs on this PC");
            rows.push_back(Row(RowKind::Header, 0, L"Leaves only when you use it"));
            note(L"A cloud AI provider you choose", L"Your messages, and what the AI reads on this PC to answer them");
            note(L"Currency rates", L"Downloaded when you convert a currency, then at most hourly");
            note(L"Web searches", L"They open in your browser");
            note(L"Feedback and crash reports", L"Only when you press Send, after showing what's included");
            rows.push_back(Row(RowKind::Button, kPrivacy, L"Privacy policy", L"Open", L"Nothing is collected: no account, no analytics, no telemetry"));
            next(L"Next: start with Windows", L"Next");
            break;
        }
        default: {
            if (Util::IsPortable()) {
                note(L"This is a developer build", L"install.ps1 sets up starting with Windows for the installed copy");
            } else {
                rows.push_back(ToggleRow(kWelcomeStartup, L"Start with Windows", m_autostart == 1,
                                         AutostartHint(m_autostart, L"Wincast waits quietly in the background, using about 12 MB")));
            }
            note(L"Type wincast any time to open Settings.", L"Quit from the icon in the taskbar corner, or type \u201Cquit wincast\u201D");
            next(L"Start using Wincast", L"Done");
            break;
        }
    }
    return rows;
}

} // namespace Wincast::UI
