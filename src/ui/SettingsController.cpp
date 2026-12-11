#include "ui/SettingsController.h"
#include "ui/SettingsIds.h"
#include "Version.h"
#include "Config.h"
#include "engine/AiTools.h"
#include "engine/AppScanner.h"
#include "engine/ChatStore.h"
#include "engine/ClaudeCodeBridge.h"
#include "engine/CloudAi.h"
#include "engine/Feedback.h"
#include "engine/FileOps.h"
#include "engine/FolderJump.h"
#include "engine/Workspace.h"
#include "engine/McpClient.h"
#include "engine/Actions.h"
#include "engine/Wheel.h"
#include "hotkey/WheelHold.h"
#include "engine/PadEngine.h"
#include "engine/AppKnowledge.h"
#include "engine/AppShortcuts.h"
#include "engine/Automation.h"
#include "engine/OllamaClient.h"
#include "engine/Permissions.h"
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
#include <set>
#include <mutex>
#include <thread>

namespace Wincast::UI {

using namespace SettingsIds;

namespace {

const wchar_t* const kWelcomeSteps[] = { L"Open", L"AI", L"Privacy", L"Finish" };
const wchar_t* const kWelcomePages[] = { L"How to open Wincast", L"AI, if you want it", L"What stays on this PC", L"Start with Windows" };
constexpr int kWelcomeCount = 4;
const wchar_t* const kWelcomeKeys[] = { L"Win", L"Alt+Space", L"Ctrl+Space" };
const wchar_t* const kWelcomeKeyNames[] = { L"Win key", L"Alt+Space", L"Ctrl+Space" };

// "Move the window…" in the action picker: snap: positions Wincast's window manager knows, with a label each
const std::pair<const wchar_t*, const wchar_t*> kSnapChoices[] = {
    { L"left", L"Left half" }, { L"right", L"Right half" }, { L"top", L"Top half" }, { L"bottom", L"Bottom half" },
    { L"top left", L"Top-left quarter" }, { L"top right", L"Top-right quarter" }, { L"bottom left", L"Bottom-left quarter" },
    { L"bottom right", L"Bottom-right quarter" }, { L"left third", L"Left third" }, { L"center third", L"Middle third" },
    { L"right third", L"Right third" }, { L"left two thirds", L"Left two thirds" }, { L"right two thirds", L"Right two thirds" },
    { L"maximize", L"Maximize" }, { L"almost maximize", L"Almost maximize" }, { L"center", L"Center" }, { L"restore", L"Restore" },
    { L"minimize", L"Minimize" }, { L"next display", L"Next display" }, { L"previous display", L"Previous display" },
    { L"always on top", L"Always on top (on / off)" },
};
const wchar_t* const kActivationPresets[] = { L"Win", L"Alt+Space", L"Ctrl+Space", L"Ctrl+Alt+Space", L"Ctrl+Shift+Space" };
const wchar_t* const kWritingPresets[] = { L"Alt+Shift+W", L"Ctrl+Shift+Space", L"Alt+Shift+Space", L"Ctrl+Alt+W", L"" };
const wchar_t* const kFolderJumpPresets[] = { L"Ctrl+Alt+J", L"Alt+Shift+J", L"Ctrl+Alt+O", L"" };
const wchar_t* const kOcrPresets[] = { L"Alt+Shift+T", L"Ctrl+Alt+T", L"Alt+Shift+O", L"Ctrl+Alt+X", L"" };
const wchar_t* const kThemes[] = { L"system", L"dark", L"light" };
const wchar_t* const kAiPermissionNames[] = { L"Auto", L"Always ask" };
const wchar_t* const kProjectModeIds[] = { L"careful", L"balanced", L"hands_off" };
const wchar_t* const kProjectModeNames[] = { L"Careful", L"Balanced", L"Hands-off" };
const wchar_t* const kProjectModeHints[] = {
    L"Asks before anything beyond its own edits and builds: installs, deletes, commits, scripts it doesn't know",
    L"A safety check asks the AI whether each risky step fits your request, and asks you when it doesn't. Pushing, publishing and destroying work always ask",
    L"Runs everything except high-risk steps (pushing, publishing, destroying work), which still ask. Every change can still be undone",
};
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

// Why a folder can't be a project ("" when it can): not a drive root, the user folder itself, Windows, programs or AppData
std::wstring ProjectFolderProblem(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return L"That folder doesn't exist";
    if (path.size() <= 3) return L"A whole drive can't be a project: pick its folder";
    auto lower = [](std::wstring x) { x = Wincast::Util::ToLowerW(x); while (!x.empty() && x.back() == L'\\') x.pop_back(); return x; };
    const std::wstring p = lower(path);
    auto env = [](const wchar_t* name) {
        wchar_t buf[MAX_PATH] = {};
        return GetEnvironmentVariableW(name, buf, MAX_PATH) ? std::wstring(buf) : std::wstring();
    };
    auto inside = [&](const std::wstring& root) {
        const std::wstring r = lower(root);
        return !r.empty() && (p == r || (p.size() > r.size() && p.compare(0, r.size(), r) == 0 && p[r.size()] == L'\\'));
    };
    const std::wstring profile = lower(env(L"USERPROFILE"));
    if (!profile.empty() && (p == profile || (profile.size() > p.size() && profile.compare(0, p.size(), p) == 0 && profile[p.size()] == L'\\')))
        return L"Your whole user folder is too much: pick the project's own folder";
    for (const wchar_t* v : { L"WINDIR", L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramData", L"APPDATA", L"LOCALAPPDATA" })
        if (inside(env(v))) return L"Windows, program and app-data folders can't be projects";
    return {};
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

std::wstring DescribeBinding(const HotkeyBinding& b) {
    return b.label.empty() ? Engine::Actions::Title(b.action) : b.label;
}

std::wstring Capitalised(std::wstring s) {
    if (!s.empty()) s[0] = static_cast<wchar_t>(towupper(s[0]));
    return s;
}

} // namespace

std::vector<std::wstring> CloudModelListImpl() {
    std::lock_guard lock(g_cloudMutex);
    return g_cloudModels;
}

// ---- Lifecycle --------------------------------------------------------------------------------

void SettingsController::OpenWelcome(Services services) {
    Open(std::move(services));
    m_welcome = true;
    m_autostart = -1;
    m_rows = BuildRows();
    NormalizeSelection(1);
    StartTour(false);   // first what Wincast does, then the four choices
}

// ---- The tour ---------------------------------------------------------------------------------

void SettingsController::OpenTour() {
    if (m_capturing) EndCapture(true);
    if (m_editingText) CancelTextEdit();
    EndSearch();
    StartTour(true);
}

void SettingsController::StartTour(bool replay) {
    m_tourReplay = replay;
    m_tourPages = Tour::Pages(ConfigManager::Instance().GetConfig(), replay);
    m_spokenPage.clear();
    TourGoTo(0);
}

void SettingsController::TourGoTo(int page) {
    if (m_tourPages.empty()) return;
    m_tour = std::clamp(page, 0, static_cast<int>(m_tourPages.size()) - 1);
    m_tourStart = GetTickCount64();
}

void SettingsController::EndTour() {
    m_tour = -1;
    m_tourPages.clear();
    m_spokenPage.clear();
}

double SettingsController::TourSeconds() const {
    if (m_tourTime >= 0.0) return m_tourTime;
    return static_cast<double>(GetTickCount64() - m_tourStart) / 1000.0;
}

bool SettingsController::TourStill() const {
    const std::wstring& mode = ConfigManager::Instance().GetConfig().reduceMotion;   // system / on / off
    if (mode == L"on") return true;
    if (mode == L"off") return false;
    BOOL animations = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) && !animations) return true;   // "Animation effects" off
    return false;
}

bool SettingsController::Animating() const {
    if (m_tour < 0 || m_tourTime >= 0.0 || TourStill()) return false;
    return TourSeconds() < 30.0;   // then it rests on the finished picture
}

SettingsController::Result SettingsController::OnTourKey(UINT vk, bool shift) {
    const int last = static_cast<int>(m_tourPages.size()) - 1;
    auto next = [&]() {
        if (m_tour < last) TourGoTo(m_tour + 1);
        else EndTour();   // on to the welcome's steps, or back to Settings
    };
    switch (vk) {
        case VK_RETURN: case VK_SPACE: case VK_RIGHT: case VK_NEXT: case VK_DOWN: next(); break;
        case VK_TAB: if (shift) TourGoTo(m_tour - 1); else next(); break;
        case VK_LEFT: case VK_BACK: case VK_PRIOR: case VK_UP: TourGoTo(m_tour - 1); break;
        case VK_HOME: TourGoTo(0); break;
        case VK_END: TourGoTo(last); break;
        case VK_ESCAPE: EndTour(); break;   // skipping the tour never skips the welcome's choices
        default: break;
    }
    return Result::Handled;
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
    m_tour = -1;
    m_welcome = false;
    m_tab = 0;
    m_selected = 0;
    m_scroll = 0.0f;
    m_inEditor = false;
    m_editingText = false;
    m_capturing = false;
    m_aiSub = -1;
    EndSearch();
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
    m_picking = false;
    m_pickApply = nullptr;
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
    m_aiSub = -1;
    m_resetPageUntil = 0;
    m_clearClipUntil = 0;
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
    // Follow the selection only when it changed, or when something else (a tab switch, a rebuild) reset the scroll.
    // Otherwise this runs on every redraw and would undo the mouse wheel as soon as the selected row left the view.
    const bool follow = m_selected != m_ensuredSelected || m_scroll != m_ensuredScroll;
    float top = 0;
    for (int i = 0; follow && i < static_cast<int>(m_rows.size()); ++i) {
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
    m_ensuredSelected = m_selected;
    m_ensuredScroll = m_scroll;
}

// ---- Rows -------------------------------------------------------------------------------------

std::vector<SettingsRow> SettingsController::BuildRows() {
    if (m_picking) return BuildPicker();
    if (m_inEditor) return BuildEditor();
    if (m_macroEditing) return BuildMacroEditor();
    if (m_layoutPreview) return BuildLayoutPreview();
    if (m_welcome) return BuildWelcome();
    if (m_searching) return BuildSearchResults();
    switch (m_tab) {
        case kTabGeneral: return BuildGeneral();
        case kTabAppearance: return BuildAppearance();
        case kTabSearch: return BuildSearch();
        case kTabHotkeys: return BuildHotkeys();
        case kTabAi: return BuildAi();
        case kTabClipboard: return BuildClipboard();
        case kTabSnippets: return BuildSnippets();
        case kTabWriting: return BuildWriting();
        case kTabWindows: return BuildWindows();
        case kTabScreen: return BuildScreen();
        case kTabController: return BuildController();
        case kTabWheel: return BuildWheel();
        default: return BuildAbout();
    }
}

std::vector<SettingsRow> SettingsController::BuildGeneral() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    rows.push_back(HeaderRow(L"Opening Wincast"));
    {
        SettingsRow open = Row(RowKind::Choice, kActivation, L"Open with", cfg.activationKey,
                               L"Win = tap the Windows key; the others are normal shortcuts");
        open.resettable = cfg.activationKey != AppConfig{}.activationKey;
        rows.push_back(std::move(open));
    }
    if (!Util::IsPortable()) {
        if (m_autostart < 0) m_autostart = AutostartCode();   // asked once per session, in a helper process
        rows.push_back(ToggleRow(kWelcomeStartup, L"Start with Windows", m_autostart == 1,
                                 AutostartHint(m_autostart, L"Waits quietly in the background from when you sign in")));
    }
    rows.push_back(SchemaRowFor("open_on_screen"));
    rows.push_back(SchemaRowFor("fresh_after_seconds"));
    rows.push_back(SchemaRowFor("escape_behavior"));

    rows.push_back(HeaderRow(L"In the background"));
    rows.push_back(SchemaRowFor("tray_icon"));
    rows.push_back(SchemaRowFor("game_mode"));
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildSearch() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    auto join = [](const std::vector<std::wstring>& v) { std::wstring j; for (const auto& x : v) j += (j.empty() ? L"" : L", ") + x; return j; };
    std::vector<SettingsRow> rows;
    rows.push_back(HeaderRow(L"Results"));
    rows.push_back(Row(RowKind::Number, kMaxResults, L"Maximum results", std::to_wstring(cfg.maxResults)));
    rows.push_back(SchemaRowFor("files_first"));
    std::wstring engineName = L"Custom";
    for (const auto& [prefix, e] : ConfigManager::Instance().GetWebEngines()) {
        if (e.urlTemplate == cfg.defaultSearchEngine) { engineName = e.name; break; }
    }
    rows.push_back(Row(RowKind::Choice, kDefaultEngine, L"Web search engine", engineName, L"Used by \u201CSearch the web\u201D at the bottom of the results"));

    rows.push_back(HeaderRow(L"Show in results"));
    for (const char* k : { "search_apps", "search_files", "search_calculator", "search_currency", "search_emoji", "search_settings_pages",
                           "search_system_commands" })
        rows.push_back(SchemaRowFor(k));

    rows.push_back(HeaderRow(L"When nothing matches"));
    {
        std::vector<std::wstring> names;
        for (const auto& f : cfg.fallbackActions) names.push_back(f == L"web" ? L"Search the web" : f == L"ai" ? L"Ask the AI" : L"Find files");
        rows.push_back(Row(RowKind::Text, kFallbacks, L"Offer", names.empty() ? std::wstring(L"Nothing") : join(names),
                           L"In this order. Type any of: web, ai, files (separated by commas)"));
    }

    rows.push_back(HeaderRow(L"Calculator and currency"));
    rows.push_back(SchemaRowFor("calc_decimals"));
    rows.push_back(SchemaRowFor("home_currency"));

    rows.push_back(HeaderRow(L"Web prefixes", kWebEngineAdd));
    {
        int i = 0;
        for (const auto& [prefix, e] : ConfigManager::Instance().GetWebEngines()) {
            if (i >= 100) break;
            rows.push_back(Row(RowKind::Text, kWebEngineBase + i, prefix, e.name, L"\u201C" + prefix + L" words\u201D searches " + e.name + L" \u00B7 Del removes"));
            ++i;
        }
    }
    rows.push_back(Row(RowKind::Text, kWebEngineAdd, L"Add a prefix", L"", L"The prefix, a space, then the address with {query}:  yt https://youtube.com/results?search_query={query}"));

    rows.push_back(HeaderRow(L"File index"));
    rows.push_back(Row(RowKind::Number, kDepth, L"Folder depth", std::to_wstring(cfg.indexDepth), L"How deep to look inside Documents, Downloads, Desktop..."));
    rows.push_back(Row(RowKind::Text, kIndexExcludes, L"Leave out", cfg.indexExcludes.empty() ? std::wstring(L"Nothing") : join(cfg.indexExcludes),
                       L"Folder names and patterns never indexed, separated by commas: node_modules, .git, *.tmp"));
    rows.push_back(ToggleRow(kEverything, L"Search the whole drive with Everything", cfg.enableEverythingIPC,
                             L"Uses Everything (voidtools) when it is running; nothing else to install"));
    rows.push_back(ToggleRow(kWinSearch, L"Use Windows Search for files", cfg.enableWindowsSearch,
                             L"Whole-PC file names without Everything, plus \u201Cfind <words>\u201D to search inside documents"));
    rows.push_back(Row(RowKind::Button, kRebuild, L"Rebuild the index now", L"Rebuild"));

    rows.push_back(HeaderRow(L"History and learning"));
    rows.push_back(SchemaRowFor("search_history"));
    rows.push_back(Row(RowKind::Button, kClearHistory, L"Clear search history", L"Clear", L"What \u2191 brings back in an empty box"));
    SettingsRow forget = Row(RowKind::Button, kForget, L"Forget learned searches", L"Clear", L"Resets which results Wincast puts first for you");
    forget.tone = 3;
    rows.push_back(forget);
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAiAll() {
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
    rows.push_back(SchemaRowFor("ai_helper"));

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

    rows.push_back(HeaderRow(L"Safety"));
    {
        auto list = [](const std::vector<std::wstring>& v) { std::wstring j; for (const auto& x : v) j += (j.empty() ? L"" : L", ") + x; return j; };
        SettingsRow allow = Row(RowKind::Text, kAiAlwaysAllow, L"Never ask before", cfg.aiAlwaysAllow.empty() ? std::wstring(L"Nothing extra") : list(cfg.aiAlwaysAllow),
                                L"Tool names, separated by commas (e.g. type_text, press_keys). Deleting, sending and the hard limits still apply");
        allow.enabled = cfg.enableAiActions;
        rows.push_back(std::move(allow));
        SettingsRow blocked = Row(RowKind::Text, kAiBlocked, L"Never touch", cfg.aiBlocked.empty() ? std::wstring(L"Nothing") : list(cfg.aiBlocked),
                                  L"Apps (exe names) and sites (domains) the AI never uses or reads, separated by commas: keepass, mybank.com");
        blocked.enabled = cfg.enableAiActions;
        rows.push_back(std::move(blocked));
    }
    rows.push_back(SchemaRowFor("ai_step_detail"));
    {
        SettingsRow background = SchemaRowFor("ai_background");
        background.enabled = cfg.enableAiActions;
        rows.push_back(std::move(background));
        SettingsRow card = SchemaRowFor("ai_progress_card");
        card.enabled = cfg.enableAiActions;
        rows.push_back(std::move(card));
    }
    rows.push_back(SchemaRowFor("ai_notify_done"));
    rows.push_back(SchemaRowFor("ai_web"));

    // ---- Permissions (0.9.4): what the user said the AI may do again without asking ("Always allow this")
    rows.push_back(HeaderRow(L"Permissions"));
    {
        const auto grants = Engine::Permissions::All();
        if (grants.empty())
            rows.push_back(Row(RowKind::Note, 0, L"Nothing yet. When the AI asks before opening an app or sending a message to someone, Ctrl+Enter "
                                                 L"(or typing \"always\") lets it do the same again without asking."));
        auto date = [](long long t) {
            const time_t tt = static_cast<time_t>(t);
            tm local{};
            localtime_s(&local, &tt);
            wchar_t buf[32];
            wcsftime(buf, 32, L"%d %b %Y", &local);
            return std::wstring(buf[0] == L'0' ? buf + 1 : buf);
        };
        auto count = [](size_t n, const wchar_t* one, const wchar_t* many) { return std::to_wstring(n) + L" " + (n == 1 ? one : many); };
        for (size_t i = 0; i < grants.size() && i < 200; ++i) {
            const auto& g = grants[i];
            std::wstring hint = L"Allowed " + date(g.granted);
            hint += g.uses > 0 ? L" · used " + count(static_cast<size_t>(g.uses), L"time", L"times") + L", last " + date(g.lastUsed) : L" · not used yet";
            rows.push_back(Row(RowKind::Button, kGrantBase + static_cast<int>(i), g.title.empty() ? g.key.kind + L" " + g.key.app : g.title,
                               L"Revoke", hint));
        }
        const bool confirming = !grants.empty() && GetTickCount64() < m_forgetGrantsUntil;
        SettingsRow forget = Row(RowKind::Button, kGrantForgetAll, L"Forget all remembered OKs", L"Forget",
                                 confirming     ? L"Press Enter again to forget " + count(grants.size(), L"permission", L"permissions")
                                 : grants.empty() ? std::wstring(L"It still asks for anyone else, after reading text you didn't write, for links, "
                                                                 L"money or files, and after 90 days")
                                                  : L"The AI asks again before each of these, as it did before");
        forget.tone = confirming ? 3 : 0;
        rows.push_back(std::move(forget));
    }

    // ---- Speed: how much it plans and thinks before it acts (rows for the chosen provider only)
    rows.push_back(HeaderRow(L"Speed"));
    rows.push_back(SchemaRowFor("ai_planner"));
    if (cfg.aiProvider == L"ollama")
        rows.push_back(ToggleRow(kThink, L"Let reasoning models think first", cfg.ollamaThink, L"Better answers from models that support it, but slower"));
    if (cfg.aiProvider == L"gemini") {
        rows.push_back(SchemaRowFor("gemini_thinking"));
        rows.push_back(SchemaRowFor("gemini_native"));
    }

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

    // ---- Projects: folders the AI works in like a developer
    rows.push_back(Row(RowKind::Header, 0, L"Projects"));
    if (cfg.aiProjects.empty())
        rows.push_back(Row(RowKind::Note, 0, L"Add a folder and the AI works in it like a developer: reads and searches it, edits files, builds and "
                                             L"tests. Every change is saved first, so \u201Cundo\u201D puts a whole task back."));
    for (size_t i = 0; i < cfg.aiProjects.size() && i < 50; ++i) {
        const auto& pr = cfg.aiProjects[i];
        const bool exists = GetFileAttributesW(pr.path.c_str()) != INVALID_FILE_ATTRIBUTES;
        SettingsRow r = Row(RowKind::Choice, kProjectBase + static_cast<int>(i), std::filesystem::path(pr.path).filename().wstring(),
                            pr.commands ? L"Commands" : L"Edit only",
                            (exists ? pr.path : L"Not found: " + pr.path) + L" \u00B7 Del removes it");
        if (!exists) r.tone = 3;
        r.options = { L"Commands", L"Edit only" };
        r.optionIndex = pr.commands ? 0 : 1;
        r.enabled = cfg.enableAiActions;
        rows.push_back(std::move(r));
    }
    SettingsRow addProject = Row(RowKind::Text, kProjectAdd, L"Add a project folder", L"",
                                 L"Paste the folder's path, e.g. C:\\Users\\you\\code\\my-site");
    addProject.enabled = cfg.enableAiActions;
    rows.push_back(std::move(addProject));
    {
        std::wstring open;
        if (m_services.previousWindow) open = Engine::FolderJump::FolderOfWindow(m_services.previousWindow());
        SettingsRow fromExplorer = Row(RowKind::Button, kProjectExplorer, L"Add the folder open in File Explorer", L"Add",
                                       open.empty() ? std::wstring(L"Open the folder in File Explorer, then open Wincast from there") : open);
        fromExplorer.enabled = cfg.enableAiActions && !open.empty();
        rows.push_back(std::move(fromExplorer));
    }
    const int modeIndex = std::max(0, IndexOf(kProjectModeIds, cfg.aiProjectMode));
    SettingsRow mode = Row(RowKind::Choice, kProjectMode, L"When the AI works in a project", kProjectModeNames[modeIndex], kProjectModeHints[modeIndex]);
    for (const wchar_t* n : kProjectModeNames) mode.options.push_back(n);
    mode.optionIndex = modeIndex;
    mode.enabled = cfg.enableAiActions;
    rows.push_back(std::move(mode));

    rows.push_back(HeaderRow(L"About you"));
    rows.push_back(Row(RowKind::Text, kAiAboutMe, L"About you", cfg.aiAboutMe.empty() ? std::wstring(L"Not set") : cfg.aiAboutMe,
                       L"Told to the AI in every chat: your name, work, the language you prefer. Kept in the settings file on this PC"));
    rows.push_back(SchemaRowFor("ai_memory"));
    rows.push_back(Row(RowKind::Button, kOpenMemory, L"What it remembers", L"Open", L"A text file on this PC: edit or empty it any time"));
    rows.push_back(HeaderRow(L"Answers"));
    rows.push_back(SchemaRowFor("ai_answer_length"));
    rows.push_back(SchemaRowFor("ai_creativity"));

    rows.push_back(Row(RowKind::Header, 0, L"Chats"));
    rows.push_back(SchemaRowFor("ai_save_chats"));
    for (const char* k : { "ai_chat_retention_days", "ai_fresh_chat_minutes", "chat_text_size" }) rows.push_back(SchemaRowFor(k));
    const int saved = Engine::ChatStore::Count();
    const bool notes = Engine::AppKnowledge::HasNotes();   // what worked in apps, learned from the chats' tasks
    const bool confirming = (saved > 0 || notes) && GetTickCount64() < m_clearChatsUntil;
    SettingsRow clear = Row(RowKind::Button, kClearChats, L"Delete all saved chats", L"Delete",
                            confirming ? L"Press Enter again to delete " + std::to_wstring(saved) + (saved == 1 ? L" chat" : L" chats") +
                                             (notes ? L" and what Wincast learned about your apps" : L"") + L" for good"
                                       : (saved == 0 ? std::wstring(L"No saved chats") : std::to_wstring(saved) + (saved == 1 ? L" chat saved" : L" chats saved")) +
                                             (notes ? L" · also forgets what worked in your apps" : L""));
    clear.tone = confirming ? 3 : 0;
    clear.enabled = saved > 0 || notes;
    rows.push_back(std::move(clear));

    if (cfg.aiProvider == L"ollama") {
    rows.push_back(Row(RowKind::Header, 0, L"Model"));
    auto models = ollama.Models();
    std::wstring modelValue = cfg.ollamaModel.empty() ? L"Automatic" : Engine::OllamaClient::DisplayName(cfg.ollamaModel);
    std::wstring modelHint = models.empty() ? L"No models detected yet - use “Check Ollama” below"
                                            : std::to_wstring(models.size()) + (models.size() == 1 ? L" model installed" : L" models installed");
    rows.push_back(Row(RowKind::Choice, kModel, L"Model", modelValue, modelHint));
    rows.push_back(ToggleRow(kGpu, L"Use the GPU only", cfg.ollamaGpuOnly, L"Much faster than the CPU; the model must fit in video memory"));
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
    const AppConfig defaults{};
    std::vector<SettingsRow> rows;

    rows.push_back(Row(RowKind::Note, 0, L"Your shortcuts work anywhere in Windows while Wincast is running - no need to open the bar first.",
                       L"Del removes the selected shortcut. Backspace puts a built-in one back."));
    rows.push_back(HeaderRow(L"Built-in shortcuts"));
    {
        auto& hk = Hotkey::HotkeyManager::Instance();
        auto chord = [&](int id, const wchar_t* label, const std::wstring& value, const std::wstring& def, const Hotkey::BindingStatus& st, const wchar_t* about) {
            SettingsRow r = Row(RowKind::Choice, id, label, value.empty() ? std::wstring(L"Off") : value, !st.message.empty() ? st.message : std::wstring(about));
            if (!st.message.empty()) r.tone = st.registered ? 2 : 3;
            r.resettable = value != def;
            rows.push_back(std::move(r));
        };
        chord(kWritingKey, L"Writing tools", cfg.writingHotkey, defaults.writingHotkey, hk.WritingStatus(), L"Select text in any app, then rewrite, fix or translate it");
        chord(kOcrKey, L"Read text on screen", cfg.ocrHotkey, defaults.ocrHotkey, hk.OcrStatus(), L"Drag over any text and copy, translate or explain it");
        chord(kClipKey, L"Clipboard history", cfg.clipboardHotkey, defaults.clipboardHotkey, hk.ClipboardStatus(), L"Everything you copied, from any app");
        chord(kFolderJumpKey, L"Folder jump", cfg.folderJumpHotkey, defaults.folderJumpHotkey, hk.FolderJumpStatus(),
              L"In an Open or Save dialog: jump to a folder you have open in File Explorer");
    }

    rows.push_back(HeaderRow(L"Hyper key"));
    rows.push_back(SchemaRowFor("hyper_key"));
    rows.push_back(SchemaRowFor("hyper_tap"));
    if (cfg.hyperKey != L"off") {
        rows.push_back(Row(RowKind::Note, 0, L"Hold Caps Lock and press a key: add shortcuts below as Hyper+K (or press them while recording).",
                           cfg.hyperKey == L"all" ? L"Windows keeps a few Ctrl+Alt+Shift+Win shortcuts for Office (W, X, P, O, T, N, D, L, Y): "
                                                    L"pick other letters, or use Ctrl+Alt+Shift only."
                                                  : L"Ctrl+Alt+Shift is AltGr+Shift on some keyboard layouts: pick keys that don't type a character there."));
    }

    rows.push_back(HeaderRow(L"Your shortcuts", kAddHotkey));
    for (size_t i = 0; i < cfg.hotkeys.size() && i < 999; ++i) {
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
    if (cfg.hotkeys.empty())
        rows.push_back(EmptyRow(static_cast<wchar_t>(0xE765), L"No shortcuts of your own yet", L"Add one, for example Ctrl+Shift+W to open WhatsApp from anywhere"));
    rows.push_back(Row(RowKind::AddHotkey, kAddHotkey, L"+  Add a shortcut"));

    rows.push_back(HeaderRow(L"Aliases", kAliasAdd));
    if (cfg.aliases.empty())
        rows.push_back(EmptyRow(static_cast<wchar_t>(0xE8AC), L"No aliases yet", L"A short word that finds something first: type ps and Photoshop is the top result"));
    for (size_t i = 0; i < cfg.aliases.size() && i < 200; ++i)
        rows.push_back(Row(RowKind::Text, kAliasBase + static_cast<int>(i), cfg.aliases[i].alias, cfg.aliases[i].target, L"Enter edits \u00B7 Del removes"));
    rows.push_back(Row(RowKind::Text, kAliasAdd, L"Add an alias", L"", L"The alias, a space, then what it finds:  ps photoshop"));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAbout() {
    std::vector<SettingsRow> rows;
    SettingsRow hero = HeroRow(0, L"Wincast", L"A fast keyboard launcher for Windows: apps, files, maths, currency, web, window snapping and an AI that can use your PC");
    hero.value = L"Version " WINCAST_VERSION_STRING;
    rows.push_back(std::move(hero));

    rows.push_back(HeaderRow(L"Health"));
    {
        const auto problems = SettingsHealthProblems();
        std::wstring text;
        for (const auto& p : problems) text += (text.empty() ? L"" : L" \u00B7 ") + p;
        SettingsRow health = Row(RowKind::Button, kHealth, problems.empty() ? L"All checks passed" : L"Needs a look", L"Check again",
                                 problems.empty() ? std::wstring(L"Shortcuts, screen text, the AI's key and your themes are all fine") : text);
        health.tone = problems.empty() ? 1 : 2;
        rows.push_back(std::move(health));
    }
    rows.push_back(Row(RowKind::Button, kUpdates, L"Updates", L"Check",
                       Util::IsPackaged() ? L"The Microsoft Store keeps Wincast up to date" : L"Opens the download page with the newest version"));
    rows.push_back(Row(RowKind::Button, kWhatsNew, L"What's new", L"Open", L"Everything that changed in each version"));
    rows.push_back(Row(RowKind::Button, kTour, L"Take the tour", L"Start", L"A short animated look at what Wincast does, with your shortcuts"));

    rows.push_back(HeaderRow(L"Your settings"));
    rows.push_back(Row(RowKind::Button, kExport, L"Export settings", L"Export", L"Saves them to a file in Documents for another PC. API keys are never in it"));
    rows.push_back(Row(RowKind::Button, kImport, L"Import settings", L"Import", L"Replaces these settings with a file you exported"));
    rows.push_back(Row(RowKind::Button, kOpenConfig, L"Settings file", L"Open", ConfigManager::Instance().GetConfigFilePath()));
    rows.push_back(Row(RowKind::Button, kReload, L"Reload settings file", L"Reload", L"Use this after editing config.json by hand"));

    rows.push_back(HeaderRow(L"Help and feedback"));
    rows.push_back(Row(RowKind::Button, kSendFeedback, L"Send feedback or report a bug", L"Write",
                       Engine::Feedback::Available() ? L"You see exactly what's included before anything is sent"
                                                     : L"Opens the support page on the Wincast website"));
    rows.push_back(Row(RowKind::Button, kWebsite, L"Website and help", L"Open", WINCAST_WEBSITE_URL));
    rows.push_back(Row(RowKind::Button, kPrivacy, L"Privacy policy", L"Open", L"Wincast collects nothing; what leaves your PC and when"));
    rows.push_back(Row(RowKind::Button, kLicenses, L"License and notices", L"Open", L"Free software under the GNU GPL version 3"));
    rows.push_back(HeaderRow(L"Files"));
    rows.push_back(Row(RowKind::Button, kOpenData, L"Learned history and rates", L"Open folder", Util::GetDataDir()));
    rows.push_back(Row(RowKind::Button, kOpenLogs, L"Wincast's own log", L"Open folder",
                       L"Events and error codes for bug reports; never what you type, copy or ask"));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildEditor() {
    std::vector<SettingsRow> rows;
    rows.push_back(Row(RowKind::Header, 0, m_editIndex < 0 ? L"New shortcut" : L"Edit shortcut"));

    // the same actions a controller button or a wheel slice can have: an app, a link, a prompt, volume, a macro...
    SettingsRow action = Row(RowKind::Button, kEdType, L"When I press it", m_draft.action.empty() ? L"Choose…" : Engine::Actions::Title(m_draft.action),
                             m_draft.action.empty() ? std::wstring(L"Open an app or a link, ask the AI, a key combination, a macro, volume…")
                                                    : Engine::Actions::Description(m_draft.action));
    if (m_draft.action.rfind(L"app:", 0) == 0) {
        auto apps = Engine::AppScanner::Instance().SearchApps(Engine::Actions::ParamValue(m_draft.action), 1);
        if (apps.empty()) { action.hint = L"No installed app matches “" + Engine::Actions::ParamValue(m_draft.action) + L"”"; action.tone = 2; }
    }
    rows.push_back(std::move(action));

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

void SettingsController::MeasureRows(float width, bool tabs) {
    const auto& measure = SettingsLayout::Measure();
    if (width <= 0.0f || !measure.fn) return;
    m_contentWidth = width - 16.0f - (tabs ? SettingsLayout::kSidebarW + 16.0f : 20.0f);
    for (auto& r : m_rows) r.lines = measure.fn(measure.ctx, r, m_contentWidth);
}

SettingsViewModel SettingsController::BuildModel(bool showCursor, float layoutHeight, float width) {
    SettingsViewModel vm;
    if (m_tour >= 0 && m_tour < static_cast<int>(m_tourPages.size())) {
        const Tour::Page& page = m_tourPages[static_cast<size_t>(m_tour)];
        vm.title = L"Welcome to Wincast";
        vm.showTabs = false;
        vm.tour.active = true;
        vm.tour.scene = static_cast<int>(page.scene);
        vm.tour.page = m_tour;
        vm.tour.count = static_cast<int>(m_tourPages.size());
        vm.tour.t = TourSeconds();
        vm.tour.still = TourStill() || (m_tourTime < 0.0 && vm.tour.t >= 30.0);
        vm.tour.title = page.title;
        vm.tour.body = page.body;
        vm.tour.keys = page.keys;
        return vm;
    }
    MeasureRows(width, m_welcome || !(m_picking || m_layoutPreview || m_macroEditing || m_inEditor));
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
    if (m_picking) {
        vm.title = L"Choose an action";
        vm.page = m_pickTitle;
        vm.showTabs = false;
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
    for (const wchar_t* g : kTabGroups) vm.tabGroups.push_back(g);
    vm.tab = m_tab;
    vm.showTabs = !m_inEditor;
    vm.showSearch = !m_inEditor;
    vm.searching = m_searching;
    vm.searchText = m_search;
    if (m_searching) {
        vm.page = m_search.empty() ? std::wstring(L"Search") : L"Results for \u201C" + m_search + L"\u201D";
        vm.tab = -1;
    } else if (!m_inEditor && m_tab == kTabAi && m_aiSub >= 0) {
        vm.parent = L"AI";
        vm.page = AiSectionTitle(m_aiSub);
    }
    const bool listChanged = g_cloudModelsChanged.exchange(false) | g_connectorsChanged.exchange(false);
    if (listChanged && !m_inEditor && !m_searching && m_tab == kTabAi && !m_editingText) {
        m_rows = BuildRows();
        MeasureRows(width, true);
    }
    vm.rows = m_rows;
    if (m_tab == kTabWheel && !m_inEditor) {
        // the preview lights up the slice whose row is selected
        const int sel = m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) ? m_rows[static_cast<size_t>(m_selected)].id - kWheelSliceBase : -1;
        for (auto& r : vm.rows)
            if (r.kind == RowKind::Preview) r.optionIndex = sel >= 0 && sel < static_cast<int>(r.options.size()) ? sel : -1;
    }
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
    if (m_tour >= 0) {
        const bool last = m_tour + 1 >= static_cast<int>(m_tourPages.size());
        std::vector<FooterPill> pills;
        if (m_tour > 0) pills.push_back({ L"←", L"Back" });
        pills.push_back({ L"↵", !last ? L"Next" : m_tourReplay ? L"Done" : L"Set up" });
        pills.push_back({ L"Esc", m_tourReplay ? L"Close tour" : L"Skip tour" });
        return pills;
    }
    if (m_welcome) return { { L"↵", L"Choose" }, { L"Tab", m_tab < kWelcomeCount - 1 ? L"Next step" : L"Back to start" }, { L"Esc", L"Skip" } };
    if (m_picking) return { { L"Type", L"Search" }, { L"↵", L"Choose" }, { L"Esc", m_pickFilter.empty() ? L"Back" : L"Clear" } };
    if (m_searching) return { { L"Type", L"Search" }, { L"↵", L"Go to" }, { L"Esc", L"Close search" } };
    std::vector<FooterPill> pills;
    const SettingsRow* sel = m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) ? &m_rows[static_cast<size_t>(m_selected)] : nullptr;
    if (sel && sel->kind == RowKind::Link) pills.push_back({ L"↵", L"Open" });
    else pills.push_back({ L"←→", L"Change" });
    if (sel && sel->resettable) pills.push_back({ L"⌫", L"Reset" });
    const bool onListItem = sel && ((sel->id >= kSnippetBase && sel->id < kSnippetBase + 200) || (sel->id >= kWritingCmdBase && sel->id < kWritingCmdBase + 100) ||
                                    (sel->id >= kAliasBase && sel->id < kAliasBase + 200) || (sel->id >= kWebEngineBase && sel->id < kWebEngineBase + 100));
    if (onListItem) pills.push_back({ L"Del", L"Remove" });
    const bool onConnector = !m_inEditor && m_tab == kTabAi && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                             m_rows[m_selected].id >= kMcpBase && m_rows[m_selected].id < kMcpBase + 100;
    const bool onProject = !m_inEditor && m_tab == kTabAi && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                           m_rows[m_selected].id >= kProjectBase && m_rows[m_selected].id < kProjectBase + 50;
    if (onConnector || onProject) pills.push_back({ L"Del", L"Remove" });
    if (!m_inEditor && !m_macroEditing && !m_layoutPreview && pills.size() < 3) pills.push_back({ L"Tab", L"Section" });
    const bool sub = !m_inEditor && m_tab == kTabAi && m_aiSub >= 0;
    pills.push_back({ L"Esc", m_inEditor || m_macroEditing || m_layoutPreview || sub ? L"Back" : L"Close" });
    return pills;
}

std::wstring SettingsController::AccessibleText() {
    if (m_tour >= 0 && m_tour < static_cast<int>(m_tourPages.size())) {
        const Tour::Page& page = m_tourPages[static_cast<size_t>(m_tour)];
        const std::wstring key = L"tour" + std::to_wstring(m_tour);
        if (key == m_spokenPage) return {};
        m_spokenPage = key;
        return L"Wincast tour, page " + std::to_wstring(m_tour + 1) + L" of " + std::to_wstring(m_tourPages.size()) + L". " + page.title +
               L". " + page.body;
    }
    if (m_selected < 0 || m_selected >= static_cast<int>(m_rows.size())) return {};
    const SettingsRow& r = m_rows[m_selected];
    std::wstring page = m_inEditor ? std::wstring(L"Shortcut")
                      : m_welcome  ? std::wstring(kWelcomePages[std::clamp(m_tab, 0, kWelcomeCount - 1)])
                      : m_searching ? std::wstring(L"Search results")
                      : (m_tab == kTabAi && m_aiSub >= 0) ? std::wstring(L"AI, ") + AiSectionTitle(m_aiSub)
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
    if (m_tour >= 0) return L"Tour · " + std::to_wstring(m_tour + 1) + L" of " + std::to_wstring(m_tourPages.size()) +
                            (m_tourReplay ? L"" : L" · then four quick choices");
    if (m_welcome) return L"Step " + std::to_wstring(m_tab + 1) + L" of " + std::to_wstring(kWelcomeCount) + L" · you can change all of this later in Settings";
    if (m_searching) {
        if (Util::TrimW(m_search).empty()) return L"Type to search every setting";
        return m_searchHits.empty() ? std::wstring(L"No matches") : std::to_wstring(m_searchHits.size()) + (m_searchHits.size() == 1 ? L" setting" : L" settings");
    }
    return L"Changes are saved as you go";
}

// ---- Input ------------------------------------------------------------------------------------

SettingsController::Result SettingsController::OnKeyDown(UINT vk, bool ctrl, bool shift) {
    if (m_capturing) return OnCaptureKey(vk);
    if (m_tour >= 0) return OnTourKey(vk, shift);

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

    if (m_searching) {
        switch (vk) {
            case VK_ESCAPE: {
                const int back = m_searchReturnTab;
                EndSearch();
                SetTab(back);
                return Result::Handled;
            }
            case VK_BACK:
                if (ctrl) m_search.clear();
                else if (!m_search.empty()) m_search.pop_back();
                SearchChanged();
                return Result::Handled;
            case VK_SPACE:              // typed into the search (OnChar), never a choice
            case VK_TAB:
            case VK_LEFT:
            case VK_RIGHT:
            case VK_DELETE:
                return Result::Handled;
            default: break;             // arrows, Page up/down, Home/End and Enter work as on any page
        }
    }
    if (ctrl && vk == 'F' && !m_inEditor && !m_picking && !m_macroEditing && !m_layoutPreview && !m_welcome) {
        if (!m_searching) {
            m_searching = true;
            m_searchReturnTab = m_tab;
            BuildSearchIndex();
            SearchChanged();
        }
        return Result::Handled;
    }

    if (m_picking) {
        switch (vk) {
            case VK_ESCAPE:
                if (!m_pickFilter.empty()) { m_pickFilter.clear(); PickerFilterChanged(); }
                else ClosePicker();
                return Result::Handled;
            case VK_BACK:
                if (!m_pickFilter.empty()) {
                    if (ctrl) m_pickFilter.clear();
                    else m_pickFilter.pop_back();
                    PickerFilterChanged();
                }
                return Result::Handled;
            case VK_SPACE:              // typed into the search (OnChar), never a choice
            case VK_TAB:
            case VK_LEFT:
            case VK_RIGHT:
                return Result::Handled;
            default: break;             // arrows, Page up/down, Home/End and Enter work as on any page
        }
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
            if (m_tab == kTabAi && m_aiSub >= 0) {   // a sub-page: back to the overview, on the row that opened it
                const int from = m_aiSub;
                m_aiSub = -1;
                m_scroll = 0.0f;
                m_rows = BuildRows();
                m_selected = 0;
                for (int i = 0; i < static_cast<int>(m_rows.size()); ++i)
                    if (m_rows[static_cast<size_t>(i)].id == kAiLinkBase + from) m_selected = i;
                NormalizeSelection(1);
                return Result::Handled;
            }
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

        case VK_BACK:
            if (!m_inEditor && !m_macroEditing && !m_layoutPreview && !m_welcome && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()))
                ResetRow(m_rows[static_cast<size_t>(m_selected)]);
            return Result::Handled;

        case VK_DELETE:
            if (!m_inEditor && !m_macroEditing && !m_welcome && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                DeleteHubRow(m_rows[static_cast<size_t>(m_selected)]))
                return Result::Handled;
            if (!m_inEditor && !m_macroEditing && m_tab == kTabController && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                (m_rows[m_selected].id == kPadPaddleLeft || m_rows[m_selected].id == kPadPaddleRight)) {
                auto& cfg = ConfigManager::Instance().GetMutableConfig();
                (m_rows[m_selected].id == kPadPaddleLeft ? cfg.controllerPaddleLeft : cfg.controllerPaddleRight).clear();
                Commit(Change::Other);
                Toast(L"Paddle forgotten");
                return Result::Handled;
            }
            if (!m_inEditor && m_tab == kTabHotkeys && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                m_rows[m_selected].id >= kHotkeyBase && m_rows[m_selected].id < kHotkeyBase + 999) {
                DeleteBinding(m_rows[m_selected].id - kHotkeyBase);
            }
            if (!m_inEditor && m_tab == kTabAi && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
                m_rows[m_selected].id >= kProjectBase && m_rows[m_selected].id < kProjectBase + 50) {
                auto& cfg = ConfigManager::Instance().GetMutableConfig();
                const size_t i = static_cast<size_t>(m_rows[m_selected].id - kProjectBase);
                if (i < cfg.aiProjects.size()) {
                    const std::wstring name = std::filesystem::path(cfg.aiProjects[i].path).filename().wstring();
                    cfg.aiProjects.erase(cfg.aiProjects.begin() + static_cast<std::ptrdiff_t>(i));
                    Commit(Change::Other);
                    Toast(L"Removed " + name + L" from the AI's projects (nothing in the folder changed)");
                }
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
    if (m_tour >= 0) return false;   // nothing to type into: keys turn the tour's pages
    if (!m_editingText && !m_capturing && !m_picking && !m_inEditor && !m_macroEditing && !m_layoutPreview && !m_welcome && ch > 32 && ch != 127 &&
        !m_searching && !m_paddleCapture) {
        m_searching = true;            // the first letter opens the search
        m_searchReturnTab = m_tab;
        BuildSearchIndex();
    }
    if (m_searching && !m_editingText && !m_capturing && ch >= 32 && ch != 127) {
        if (ch == L' ' && m_search.empty()) return false;
        if (m_search.size() < 40) m_search += ch;
        SearchChanged();
        return true;
    }
    if (m_picking && !m_editingText && !m_capturing && ch >= 32 && ch != 127) {
        if (ch == L' ' && m_pickFilter.empty()) return false;   // a leading space means nothing
        if (m_pickFilter.size() < 40) m_pickFilter += ch;
        PickerFilterChanged();
        return true;
    }
    if (!m_editingText || ch < 32 || ch == 127) return false;
    m_text.InsertChar(ch);
    return true;
}

void SettingsController::OnWheel(float notches, float layoutHeight) {
    if (m_tour >= 0) return;
    float viewH = SettingsLayout::ViewHeight(layoutHeight);
    float maxScroll = std::max(0.0f, SettingsLayout::ContentHeight(m_rows) - viewH);
    m_scroll = std::clamp(m_scroll - notches * 54.0f, 0.0f, maxScroll);
    m_ensuredScroll = m_scroll;   // the wheel moved the view on purpose: the next redraw keeps it there
}

void SettingsController::OnClick(float x, float y, float width, float layoutHeight) {
    if (m_capturing) return;
    if (m_tour >= 0) {
        // a page dot goes to that page (the sizes the renderer draws them with); anywhere else turns the page
        const int count = static_cast<int>(m_tourPages.size());
        const float dotsY = layoutHeight - Layout::kFooterHeight - 16.0f;
        if (std::abs(y - dotsY) < 12.0f) {
            float total = 0.0f;
            for (int i = 0; i < count; ++i) total += (i == m_tour ? 20.0f : 7.0f) + (i + 1 < count ? 7.0f : 0.0f);
            float dx = (width - total) / 2.0f;
            for (int i = 0; i < count; ++i) {
                const float w = i == m_tour ? 20.0f : 7.0f;
                if (x >= dx - 4.0f && x <= dx + w + 4.0f) { TourGoTo(i); return; }
                dx += w + 7.0f;
            }
        }
        if (y > SettingsLayout::kHeaderH && y < layoutHeight - Layout::kFooterHeight) OnTourKey(VK_RETURN, false);
        return;
    }
    if (m_editingText) CommitTextEdit();

    // Sidebar
    if (!m_inEditor && !m_macroEditing && !m_layoutPreview && !m_picking && x < SettingsLayout::kSidebarW) {
        if (m_welcome) {
            const int tab = SettingsLayout::TabAt(y, TabCount(), false, {});
            if (tab >= 0) SetTab(tab);
            return;
        }
        if (SettingsLayout::InSearchBox(x, y, true)) {
            if (!m_searching) {
                m_searching = true;
                m_searchReturnTab = m_tab;
                BuildSearchIndex();
                SearchChanged();
            }
            return;
        }
        std::vector<std::wstring> groups(std::begin(kTabGroups), std::end(kTabGroups));
        const int tab = SettingsLayout::TabAt(y, kTabCount, true, groups);
        if (tab >= 0) {
            if (m_searching) EndSearch();
            SetTab(tab);
        }
        return;
    }

    // A sub-page's title ("< AI > Provider"): back to the overview
    if (!m_inEditor && !m_searching && m_tab == kTabAi && m_aiSub >= 0 && y >= SettingsLayout::kHeaderH + 10.0f && y < SettingsLayout::ViewTop()) {
        OnKeyDown(VK_ESCAPE, false, false);
        return;
    }

    float rowY = SettingsLayout::ViewTop() - m_scroll;
    const float viewBottom = layoutHeight - Layout::kFooterHeight - 8.0f;
    if (y < SettingsLayout::ViewTop() || y > viewBottom) return;

    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        float h = SettingsLayout::RowHeight(m_rows[i]);
        if (y >= rowY && y <= rowY + h) {
            // A heading's "+ Add": select the list's add row and start it
            if (m_rows[i].kind == RowKind::Header && m_rows[i].id != 0 && x > SettingsLayout::ControlRight(width) - 70.0f) {
                const int target = m_rows[i].id;
                for (int k = 0; k < static_cast<int>(m_rows.size()); ++k) {
                    if (m_rows[static_cast<size_t>(k)].id == target && m_rows[static_cast<size_t>(k)].selectable()) {
                        m_selected = k;
                        Activate(k, 1);
                        return;
                    }
                }
                return;
            }
            if (!m_rows[i].selectable()) return;
            m_selected = i;
            // The reset arrow before a changed setting's control
            if (m_rows[i].resettable && SettingsLayout::ControlWidth().fn) {
                const float cw = SettingsLayout::ControlWidth().fn(SettingsLayout::ControlWidth().ctx, m_rows[i]);
                const float arrowRight = SettingsLayout::ControlRight(width) - cw - 2.0f;
                if (x >= arrowRight - 26.0f && x <= arrowRight) { ResetRow(m_rows[i]); return; }
            }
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
    if (CommitHubText(m_textRowId, value, m_text.Text())) return;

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
    } else if (m_textRowId == kProjectAdd) {
        std::wstring f = Util::TrimW(value);
        if (f.size() >= 2 && f.front() == L'"' && f.back() == L'"') f = f.substr(1, f.size() - 2);   // "Copy as path" adds quotes
        if (!f.empty()) AddProject(f);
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
    } else if (m_textRowId == kPickOpen || m_textRowId == kPickAsk || m_textRowId == kPickSearch) {
        // the picker's typed actions: a link or path, a prompt, a search
        std::wstring id;
        if (m_textRowId == kPickOpen) {
            if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"') value = value.substr(1, value.size() - 2);   // "Copy as path"
            if (!value.empty()) id = L"open:" + value;
        } else if (m_textRowId == kPickAsk) {
            id = value.empty() ? L"wincast_ai" : L"ai:" + value;
        } else if (!value.empty()) {
            id = L"search:" + value;
        }
        if (id.empty()) { Toast(L"Type something first"); m_rows = BuildRows(); return; }
        auto apply = m_pickApply;
        ClosePicker();
        if (apply) apply(id);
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
    if (m_picking) { ActivatePicker(row); return; }
    if (m_macroEditing && ActivateMacro(row, dir)) return;
    if (m_layoutPreview && ActivateLayout(row)) return;
    if (m_tab == kTabController && !m_inEditor && !m_macroEditing && ActivateController(row, dir)) return;
    if (m_tab == kTabWheel && !m_inEditor && ActivateWheel(row, dir)) return;
    if (row.id >= kSearchBase && row.id < kSearchBase + 200) {
        const size_t i = static_cast<size_t>(row.id - kSearchBase);
        if (i < m_searchHits.size()) {
            const SearchHit hit = m_searchHits[i];
            GoTo(hit.tab, hit.aiSection, hit.id);
        }
        return;
    }
    if (ActivateHub(row, dir)) return;
    if (row.id >= kHotkeyBase && row.id < kHotkeyBase + 999) { OpenEditor(row.id - kHotkeyBase); return; }
    if (row.id >= kProjectBase && row.id < kProjectBase + 50) {   // Commands (edit and run) <-> Edit only
        const size_t i = static_cast<size_t>(row.id - kProjectBase);
        if (i >= cfg.aiProjects.size()) return;
        cfg.aiProjects[i].commands = !cfg.aiProjects[i].commands;
        Commit(Change::Other);
        return;
    }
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
        case kProjectMode: {
            const int idx = Wrap(std::max(0, IndexOf(kProjectModeIds, cfg.aiProjectMode)), dir, 3);
            cfg.aiProjectMode = kProjectModeIds[idx];
            Commit(Change::Other);
            break;
        }
        case kProjectAdd: BeginTextEdit(kProjectAdd, L""); break;
        case kProjectExplorer: {
            const std::wstring open = m_services.previousWindow ? Engine::FolderJump::FolderOfWindow(m_services.previousWindow()) : std::wstring();
            if (!open.empty()) AddProject(open);
            break;
        }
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
            Engine::AppKnowledge::ForgetNotes();
            Toast(n == 1 ? std::wstring(L"1 chat deleted") : std::to_wstring(n) + L" chats deleted");
            RebuildRows();
            break;
        }
        case kGpu: cfg.ollamaGpuOnly = !cfg.ollamaGpuOnly; Commit(Change::Other); break;
        case kThink: cfg.ollamaThink = !cfg.ollamaThink; Commit(Change::Other); break;
        case kNumCtx:
            cfg.ollamaNumCtx = StepValue(cfg.ollamaNumCtx, dir, 8192, 32768, 1024);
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
        case kEdType:
            OpenPicker(L"Shortcut · when I press it", m_draft.action, false, [this](const std::wstring& id) {
                m_draft.action = id;
                m_rows = BuildRows();
            });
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
    m_captureForPick = false;
    m_captureForWheel = false;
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

    if (m_captureForPick) {
        // the picker's "Press keys": the combination becomes a keys:<chord> action for the slot
        const std::wstring chord = Util::ToLowerW(Hotkey::FormatChord(mods, vk));
        if (Engine::Actions::ParseChord(chord).empty()) { Toast(L"That key can't be used here"); EndCapture(true); return Result::Handled; }
        if (Engine::Actions::IsDestructive(L"keys:" + chord)) {
            Toast(L"That combination can close or delete things, so Wincast never presses it for you");
            EndCapture(true);
            return Result::Handled;
        }
        auto apply = m_pickApply;
        EndCapture(true);
        ClosePicker();
        if (apply) apply(L"keys:" + chord);
        return Result::Handled;
    }

    if (m_captureForWheel) {
        // the wheel's hold shortcut: must be safe as a global shortcut and not one of Wincast's own
        auto& cfg = ConfigManager::Instance().GetMutableConfig();
        const Hotkey::ChordCheck check = Hotkey::CheckChord(mods, vk);
        const std::wstring chord = Util::ToLowerW(Hotkey::FormatChord(mods, vk));
        const std::wstring clash = Hotkey::WheelShortcutClash(chord, cfg);
        if (check.severity == Hotkey::Severity::Blocked) Toast(check.message.empty() ? std::wstring(L"That shortcut can't be used") : check.message);
        else if (!clash.empty()) Toast(clash + L" already uses " + Hotkey::FormatChord(mods, vk));
        else {
            cfg.desktopWheelKeys = chord;
            Commit(Change::Other);
            Toast(L"Hold " + Hotkey::FormatChord(mods, vk) + L" for the wheel");
        }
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
    return !m_draft.action.empty() && Engine::Actions::IsKnown(m_draft.action);
}

void SettingsController::SaveDraft() {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    HotkeyBinding b = m_draft;
    b.keys = Hotkey::FormatChord(m_chordMods, m_chordVk);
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

Engine::Pad::Map PadMap() {
    Engine::Pad::Map m;
    m.SetOverrides(Engine::Pad::ParseOverrides(ConfigManager::Instance().GetConfig().controllerBindingsJson));
    const auto& c = ConfigManager::Instance().GetConfig();
    m.Configure(Engine::Pad::ParseCustomProfiles(c.controllerProfilesJson), { c.controllerFullMap, c.controllerVideoRemote, c.controllerSlideClicker });
    return m;
}

// The profiles to pick from in Settings: Everywhere, the apps the user added, then the screen-state ones turned on
// (video full screen, slide show) and Wincast's own window
struct ProfileChoice { std::wstring id, title, exe; bool custom = false; };
std::vector<ProfileChoice> PadProfileList() {
    std::vector<ProfileChoice> out;
    const auto map = PadMap();
    out.push_back({ L"global", L"Everywhere", L"", false });
    for (const auto& p : map.Profiles()) if (p.custom) out.push_back({ p.id, p.title, p.exe, true });
    for (const auto& p : map.Profiles())
        if (!p.custom && p.id != L"global") out.push_back({ p.id, p.id == L"wincast" ? std::wstring(L"Wincast (its own window)") : p.title, p.exe, false });
    return out;
}

// A window of that program, for reading its menus: the one Wincast was opened over, else any visible one
HWND WindowOfApp(const std::wstring& exe, HWND prefer) {
    if (prefer && IsWindow(prefer) && Engine::Automation::AppOfWindow(prefer) == exe) return prefer;
    struct Find { const std::wstring* exe; HWND found; } f{ &exe, nullptr };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* f = reinterpret_cast<Find*>(lp);
        if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
        if (Engine::Automation::AppOfWindow(h) != *f->exe) return TRUE;
        f->found = h;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&f));
    return f.found;
}

std::wstring AppTitleFor(const std::wstring& exe) {
    const auto known = Engine::AppShortcuts::KnownApp(exe);
    if (!known.title.empty()) return known.title;
    std::wstring t = exe;
    if (!t.empty()) t[0] = static_cast<wchar_t>(towupper(t[0]));
    return t;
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

} // namespace

// ---- Action picker ----

namespace {

// "win+shift+s" -> "Win+Shift+S" for the picker's right-hand column
std::wstring PrettyChord(const std::wstring& chord) {
    std::wstring out;
    bool start = true;
    for (wchar_t c : chord) {
        if (c == L'+') { out += L'+'; start = true; continue; }
        out += start ? static_cast<wchar_t>(towupper(c)) : c;
        start = false;
    }
    if (out == L"Lwin") return L"Win";
    // the number pad: "Num4" -> "Num 4", "Numplus" -> "Num +"
    static const std::pair<const wchar_t*, const wchar_t*> kNum[] = { { L"Numplus", L"Num +" }, { L"Numminus", L"Num -" }, { L"Numstar", L"Num *" },
                                                                       { L"Numslash", L"Num /" }, { L"Numdot", L"Num ." } };
    for (const auto& [from, to] : kNum) if (size_t at = out.find(from); at != std::wstring::npos) out.replace(at, wcslen(from), to);
    for (size_t at = out.find(L"Num"); at != std::wstring::npos; at = out.find(L"Num", at + 3))
        if (at + 3 < out.size() && iswdigit(out[at + 3])) out.insert(at + 3, L" ");
    return out;
}

} // namespace

const wchar_t* SettingsController::TypedPickPrefix(int rowId) {
    switch (rowId) {
        case kPickApp: return L"app:";
        case kPickOpen: return L"open:";
        case kPickAsk: return L"ai:";
        case kPickSearch: return L"search:";
        case kPickSkill: return L"skill:";
        case kPickSnap: return L"snap:";
        default: return nullptr;
    }
}

bool SettingsController::IsPickRow(int rowId) {
    return (rowId >= kPickBase && rowId != kPickKeys) || TypedPickPrefix(rowId) != nullptr;
}

void SettingsController::OpenSubPicker(const std::wstring& title, std::vector<PickExtra> extras, const std::wstring& note) {
    // the second step of "Open an app…" and the like: same slot, same apply; Esc goes back to the page, as from the picker
    const int returnSelected = m_pickReturnSelected;
    const float returnScroll = m_pickReturnScroll;
    auto apply = m_pickApply;
    const std::wstring current = m_pickCurrent;
    const bool forPad = m_pickForPad;
    m_pickExtrasNote = note;
    OpenPicker(m_pickTitle + L" · " + title, current, forPad, std::move(apply), std::move(extras), true);
    m_pickReturnSelected = returnSelected;
    m_pickReturnScroll = returnScroll;
}

void SettingsController::OpenPicker(const std::wstring& title, const std::wstring& current, bool forPad,
                                    std::function<void(const std::wstring&)> apply, std::vector<PickExtra> extras, bool extrasOnly) {
    m_pickExtras = std::move(extras);
    m_pickExtrasOnly = extrasOnly;
    m_pickReturnSelected = m_selected;
    m_pickReturnScroll = m_scroll;
    m_picking = true;
    m_pickTitle = title;
    m_pickCurrent = current;
    m_pickForPad = forPad;
    m_pickApply = std::move(apply);
    m_pickFilter.clear();
    m_rows = BuildRows();
    // start on the current action, so Enter keeps it and arrows explore around it
    m_selected = 0;
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        const int id = m_rows[i].id;
        if (id >= kPickBase && static_cast<size_t>(id - kPickBase) < m_pickIds.size() && m_pickIds[id - kPickBase] == current) { m_selected = i; break; }
        if (id >= kPickExtraBase && static_cast<size_t>(id - kPickExtraBase) < m_pickExtraIds.size() && m_pickExtraIds[id - kPickExtraBase] == current) { m_selected = i; break; }
        if (!m_pickExtrasOnly && TypedPickPrefix(id) && Engine::Actions::ParamPrefix(current) == TypedPickPrefix(id)) { m_selected = i; break; }
    }
    NormalizeSelection(1);
    m_scroll = 0.0f;
    m_ensuredSelected = -1;   // scroll the current action into view
}

void SettingsController::ClosePicker() {
    m_picking = false;
    m_pickApply = nullptr;
    m_pickExtras.clear();
    m_pickExtraIds.clear();
    m_pickExtrasOnly = false;
    m_pickExtrasNote.clear();
    m_pickFilter.clear();
    m_rows = BuildRows();
    m_selected = std::clamp(m_pickReturnSelected, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    m_scroll = m_pickReturnScroll;
    m_ensuredSelected = m_selected;
    m_ensuredScroll = m_scroll;
}

void SettingsController::PickerFilterChanged() {
    m_rows = BuildRows();
    // the first action that matches, so Enter picks the best hit right away
    m_selected = 0;
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) if (IsPickRow(m_rows[i].id)) { m_selected = i; break; }
    NormalizeSelection(1);
    m_scroll = 0.0f;
    m_ensuredSelected = -1;
}

std::vector<SettingsRow> SettingsController::BuildPicker() {
    namespace A = Engine::Actions;
    std::vector<SettingsRow> rows;
    const auto ids = m_pickExtrasOnly ? std::vector<std::wstring>{} : A::Filter(m_pickFilter, m_pickForPad);
    // the extras that match the search (every word somewhere in the group, name or keys)
    std::vector<size_t> extras;
    {
        std::vector<std::wstring> words;
        std::wstring w;
        for (wchar_t c : Util::ToLowerW(m_pickFilter) + L" ") { if (c == L' ') { if (!w.empty()) words.push_back(w); w.clear(); } else w += c; }
        const size_t cap = words.empty() ? 250 : 300;   // all of an app's shortcuts are searchable; the unsearched list is shorter
        for (size_t i = 0; i < m_pickExtras.size() && extras.size() < cap; ++i) {
            const auto& e = m_pickExtras[i];
            const std::wstring hay = Util::ToLowerW(e.group + L" " + e.title + L" " + e.value + L" " + e.hint);
            bool all = true;
            for (const auto& word : words) if (hay.find(word) == std::wstring::npos) { all = false; break; }
            if (all) extras.push_back(i);
        }
    }
    const size_t matches = ids.size() + extras.size();
    std::wstring nowText = A::Title(m_pickCurrent);
    for (const auto& e : m_pickExtras) if (e.id == m_pickCurrent) nowText = e.title;
    SettingsRow search = Row(RowKind::Note, 0, m_pickFilter.empty() ? std::wstring(L"Type to search") : L"Search: " + m_pickFilter + L"▏",
                             L"", m_pickFilter.empty() ? (m_pickExtrasOnly ? std::wstring(L"Or move with the arrows") : L"Or move with the arrows. Now: " + nowText)
                                                       : matches == 0 ? std::wstring(L"Nothing matches. Backspace to change the search, Esc to clear it")
                                                                      : std::to_wstring(matches) + (matches == 1 ? L" match" : L" matches"));
    search.tone = m_pickFilter.empty() ? 0 : matches == 0 ? 2 : 4;
    rows.push_back(std::move(search));
    if (!m_pickExtrasNote.empty() && m_pickFilter.empty()) {
        std::wstring note = m_pickExtrasNote;
        if (extras.size() < m_pickExtras.size())
            note += L". Showing " + std::to_wstring(extras.size()) + L" of " + std::to_wstring(m_pickExtras.size()) + L": type to search them all";
        rows.push_back(Row(RowKind::Note, 0, L"", L"", note));
    }
    m_pickExtraIds.clear();
    {
        std::wstring group = L"\x01";
        for (size_t i : extras) {
            const auto& e = m_pickExtras[i];
            if (e.group != group) {
                group = e.group;
                if (!group.empty()) rows.push_back(Row(RowKind::Header, 0, group));
            }
            const bool current = e.id == m_pickCurrent;
            SettingsRow r = Row(RowKind::Button, kPickExtraBase + static_cast<int>(m_pickExtraIds.size()), e.title, current ? L"Current" : e.value, e.hint);
            if (current) r.tone = 4;
            rows.push_back(std::move(r));
            m_pickExtraIds.push_back(e.id);
        }
    }
    if (m_pickExtrasOnly) return rows;

    std::vector<std::wstring> words;
    {
        std::wstring w;
        for (wchar_t c : Util::ToLowerW(m_pickFilter) + L" ") { if (c == L' ') { if (!w.empty()) words.push_back(w); w.clear(); } else w += c; }
    }
    // typed a name: the installed apps it matches, ready to open ("whats" -> Open WhatsApp)
    if (!words.empty()) {
        bool header = false;
        for (const auto& app : Engine::AppScanner::Instance().SearchApps(m_pickFilter, 4)) {
            const std::wstring id = L"app:" + app.title;
            if (!header) { rows.push_back(Row(RowKind::Header, 0, L"Apps")); header = true; }
            SettingsRow r = Row(RowKind::Button, kPickExtraBase + static_cast<int>(m_pickExtraIds.size()), L"Open " + app.title,
                                id == m_pickCurrent ? L"Current" : L"", L"Opens it, switches to it when it's open, minimizes it when it's in front");
            if (id == m_pickCurrent) r.tone = 4;
            rows.push_back(std::move(r));
            m_pickExtraIds.push_back(id);
        }
    }
    // actions with a value of their own: an app, a link, a prompt, a search, a skill, a window position
    {
        struct Typed { int id; const wchar_t* title; const wchar_t* hint; const wchar_t* words; RowKind kind; };
        const Typed kTyped[] = {
            { kPickApp, L"Open an app…", L"Opens it, switches to it when it's open, minimizes it when it's in front",
              L"app open program launch start switch", RowKind::Button },
            { kPickOpen, L"Open a link, file or folder…", L"Type a web address, or the path of a file or folder",
              L"open link url website web page file folder path document", RowKind::Text },
            { kPickAsk, L"Ask the AI…", L"Type what to ask; left empty, it opens the AI chat", L"ai ask prompt chat assistant question", RowKind::Text },
            { kPickSearch, L"Search in Wincast…", L"Opens Wincast with your words typed in", L"search find wincast query look", RowKind::Text },
            { kPickSkill, L"Run a skill…", L"One of your own commands (skills)", L"skill command run custom", RowKind::Button },
            { kPickSnap, L"Move the window…", L"Left half, a corner, a third, the next display…",
              L"window snap move layout half third corner display monitor maximize", RowKind::Button },
        };
        const std::wstring curPrefix = A::ParamPrefix(m_pickCurrent);
        bool header = false;
        for (const auto& t : kTyped) {
            const std::wstring hay = Util::ToLowerW(std::wstring(t.title) + L" " + t.words);
            bool all = true;
            for (const auto& word : words) if (hay.find(word) == std::wstring::npos) { all = false; break; }
            if (!all) continue;
            if (!header) { rows.push_back(Row(RowKind::Header, 0, L"Open, ask or run")); header = true; }
            const bool current = curPrefix == TypedPickPrefix(t.id);
            SettingsRow r = Row(t.kind, t.id, t.title, current ? A::ParamValue(m_pickCurrent) : std::wstring(),
                                current ? L"Now: " + A::Title(m_pickCurrent) + (t.kind == RowKind::Text ? L". Enter changes it" : L"") : std::wstring(t.hint));
            if (current) r.tone = 4;
            rows.push_back(std::move(r));
        }
    }
    if (m_pickFilter.empty() || std::wstring(L"keys combination shortcut press").find(Util::ToLowerW(m_pickFilter)) != std::wstring::npos) {
        const bool recording = m_capturing && m_captureForPick;
        SettingsRow keys = Row(RowKind::Button, kPickKeys, L"Press keys of your own", recording ? L"Press keys…" : L"Record",
                               recording ? std::wstring(L"Press the combination now. Esc cancels")
                               : m_pickCurrent.rfind(L"keys:", 0) == 0 ? L"Now: " + PrettyChord(m_pickCurrent.substr(5)) + L". Records a new combination"
                                                                       : std::wstring(L"Any key combination, e.g. Ctrl+Shift+T"));
        if (recording) keys.tone = 4;
        rows.push_back(std::move(keys));
    }

    m_pickIds.clear();
    std::wstring group = L"\x01";
    for (const auto& id : ids) {
        if (m_pickIds.size() >= 190) break;
        const std::wstring g = id.empty() ? std::wstring() : A::Group(id);
        if (g != group) {
            group = g;
            if (!g.empty()) rows.push_back(Row(RowKind::Header, 0, g));
        }
        std::wstring value;
        if (id == m_pickCurrent) value = L"Current";
        else if (const A::Action* a = A::Find(id); a && a->keys[0]) value = PrettyChord(a->keys);
        SettingsRow r = Row(RowKind::Button, kPickBase + static_cast<int>(m_pickIds.size()), A::Title(id), value, A::Description(id));
        if (id == m_pickCurrent) r.tone = 4;
        rows.push_back(std::move(r));
        m_pickIds.push_back(id);
    }
    return rows;
}

bool SettingsController::ActivatePicker(const SettingsRow& row) {
    namespace A = Engine::Actions;
    // TypedPickPrefix is null for every ordinary action row: comparing a string to a null pointer
    // crashed Wincast (0.9.4) the moment anyone picked an action for a shortcut or wheel slice
    const wchar_t* typed = TypedPickPrefix(row.id);
    const std::wstring current = typed && A::ParamPrefix(m_pickCurrent) == typed ? A::ParamValue(m_pickCurrent) : std::wstring();
    if (row.id == kPickOpen || row.id == kPickAsk || row.id == kPickSearch) {
        BeginTextEdit(row.id, current);   // CommitTextEdit picks "open:" / "ai:" / "search:" with what was typed
        m_rows = BuildRows();
        return true;
    }
    if (row.id == kPickApp) {
        std::vector<PickExtra> extras;
        for (const auto& app : Engine::AppScanner::Instance().AllApps())
            extras.push_back({ L"", app.title, L"", app.subtitle, L"app:" + app.title });
        if (extras.empty()) { Toast(L"Wincast is still finding your apps. Try again in a moment"); return true; }
        OpenSubPicker(L"Open an app", std::move(extras), L"Every app installed on this PC");
        return true;
    }
    if (row.id == kPickSkill) {
        std::vector<PickExtra> extras;
        for (const auto& sk : Engine::Skills::All()) {
            const bool needsWords = sk.target.find(L"{query}") != std::wstring::npos || sk.args.find(L"{query}") != std::wstring::npos;
            extras.push_back({ L"", sk.name, sk.trigger,
                               needsWords ? L"Opens Wincast with “" + sk.trigger + L" ” typed in, for your words" : std::wstring(L"Runs at once"),
                               L"skill:" + sk.trigger });
        }
        if (extras.empty()) { Toast(L"No skills yet. A skill is a small file in Wincast's skills folder"); return true; }
        OpenSubPicker(L"Run a skill", std::move(extras), L"Your skills");
        return true;
    }
    if (row.id == kPickSnap) {
        std::vector<PickExtra> extras;
        for (const auto& [pos, label] : kSnapChoices) extras.push_back({ L"", label, L"", L"", std::wstring(L"snap:") + pos });
        OpenSubPicker(L"Move the window", std::move(extras), L"Acts on the window in front when you press it");
        return true;
    }
    if (row.id == kPickKeys) {
        m_captureForPick = true;   // before BeginCapture, so the rows it rebuilds show the recording
        BeginCapture();
        if (!m_capturing) m_captureForPick = false;
        return true;
    }
    if (row.id >= kPickExtraBase && static_cast<size_t>(row.id - kPickExtraBase) < m_pickExtraIds.size()) {
        const std::wstring id = m_pickExtraIds[static_cast<size_t>(row.id - kPickExtraBase)];
        auto apply = m_pickApply;
        ClosePicker();
        if (apply) apply(id);
        return true;
    }
    if (row.id >= kPickBase && static_cast<size_t>(row.id - kPickBase) < m_pickIds.size()) {
        const std::wstring id = m_pickIds[static_cast<size_t>(row.id - kPickBase)];
        auto apply = m_pickApply;
        ClosePicker();
        if (apply) apply(id);
        return true;
    }
    return false;
}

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
        SettingsRow when = Row(RowKind::Choice, kPadHintsAlways, L"The button card shows", L"",
                               L"Always: after the delay, every time. Only when I pause: not while another button is down");
        when.options = { L"Always", L"Only when I pause" };
        when.optionIndex = cfg.controllerHintsAlways ? 0 : 1;
        when.enabled = cfg.controllerHintMs > 0;
        rows.push_back(std::move(when));
    }
    {
        SettingsRow vib = Row(RowKind::Choice, kPadHaptics, L"Vibration", L"",
                              L"A short tap for what you do: a wheel slice, a hop that lands, a button that runs a shortcut");
        vib.options = { L"Off", L"Low", L"Normal", L"Strong" };
        vib.optionIndex = std::clamp(cfg.controllerHaptics, 0, 3);
        rows.push_back(std::move(vib));
        SettingsRow vibeTest = Row(RowKind::Button, kPadVibeTest, L"Test vibration", L"Buzz",
                               st.connected ? std::wstring(L"One tap, the same one a button gives. Not felt? Try Strong")
                                            : std::wstring(L"Connect a controller first"));
        vibeTest.enabled = st.connected && cfg.controllerHaptics > 0;
        rows.push_back(std::move(vibeTest));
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
                       cfg.controllerFullMap
                           ? std::wstring(L"Left: tap = previous window, hold = the Paddle layer. Right: tap = voice typing, hold = talk to Wincast's AI")
                           : std::wstring(L"Left: hold = the Paddle layer. Give either a tap or hold action below (Everywhere, Point)")));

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
    {
        SettingsRow mapRow = Row(RowKind::Choice, kPadStarter, L"Button map", L"",
                                 cfg.controllerFullMap
                                     ? std::wstring(L"Full: hold LB to move around (windows, desktops, tabs), RB to edit, both for sound and the system; the left paddle has a layer too")
                                     : std::wstring(L"Basic: A and RT click, X and LT right-click, B backs out, LB switches apps, RB copies and pastes"));
        mapRow.options = { L"Basic", L"Full" };
        mapRow.optionIndex = cfg.controllerFullMap ? 1 : 0;
        rows.push_back(std::move(mapRow));
    }
    {
        static const wchar_t* const kWheelKeys[] = { L"view", L"l3", L"r3", L"p2" };
        SettingsRow key = Row(RowKind::Choice, kPadWheelButton, L"Wheel button", L"",
                              L"Hold it and push the right stick to a slice. L3 / R3 = a stick click; Paddle = the right paddle, once set up above");
        key.options = { L"View", L"L3", L"R3", L"Paddle" };
        key.optionIndex = std::max(0, IndexOf(kWheelKeys, cfg.controllerWheelButton));
        rows.push_back(std::move(key));
        SettingsRow pick = Row(RowKind::Choice, kPadWheelPick, L"Pick a slice by", L"",
                               L"Letting go runs the slice you point at; with A, letting go without A just closes the wheel");
        pick.options = { L"Let go", L"Press A" };
        pick.optionIndex = cfg.controllerWheelPickA ? 1 : 0;
        rows.push_back(std::move(pick));
    }
    rows.push_back(Row(RowKind::Header, 0, L"Apps"));
    const auto profiles = PadProfileList();
    m_padProfile = std::clamp(m_padProfile, 0, static_cast<int>(profiles.size()) - 1);
    const ProfileChoice& chosen = profiles[static_cast<size_t>(m_padProfile)];
    rows.push_back(Row(RowKind::Choice, kPadProfile, L"Buttons for", chosen.title,
                       profiles.size() == 1 ? std::wstring(L"Every app gets the same buttons. Add an app to change only its buttons")
                       : chosen.id == L"global" ? std::wstring(L"Every app. Left / right to pick an app you added; its changes win while it's in front")
                                                : std::wstring(L"Only while it's in front. Buttons you don't change stay as everywhere")));
    rows.push_back(Row(RowKind::Button, kPadAddApp, L"Add an app", L"Add",
                       L"Pick an app; then give its buttons the app's own shortcuts (DaVinci Resolve's are read from its keyboard settings)"));
    if (chosen.custom) {
        if (const Engine::Pad::Profile* sug = Engine::Pad::SuggestedFor(chosen.exe); sug && (!sug->bindings.empty() || sug->pointRight != Engine::Pad::StickRole::Scroll))
            rows.push_back(Row(RowKind::Button, kPadSuggested, L"Wincast's suggested buttons", L"Use",
                               L"For " + sug->title + L". Replaces this app's changes; change any of them after"));
    }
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
        rows.push_back(AiLinkRow(L"Layouts are made by the helper AI (the chat's own unless you pick one). Change it in Settings › AI", true));
    }
    if (chosen.custom)
        rows.push_back(Row(RowKind::Button, kPadProfileDelete, L"Remove this app", L"Remove", L"Its buttons go back to everywhere"));
    rows.push_back(ToggleRow(kPadVideoRemote, L"Full-screen video is a remote", cfg.controllerVideoRemote,
                             L"A plays and pauses, the triggers skip 10 s, up / down change the volume, while a video fills the screen"));
    rows.push_back(ToggleRow(kPadSlideClicker, L"Slide show is a clicker", cfg.controllerSlideClicker,
                             L"A, RT and right go to the next slide, LT and left back, B ends the show, in PowerPoint's slide show"));
    rows.push_back(Row(RowKind::Choice, kPadLayer, L"Layer", Pad::LayerTitle(static_cast<Pad::Layer>(m_padLayer)),
                       L"Left / right to switch; the rows below are that layer's buttons"));

    const auto map = PadMap();
    const std::wstring profileId = profiles[static_cast<size_t>(m_padProfile)].id;
    m_padRows.clear();
    if (static_cast<Pad::Layer>(m_padLayer) == Pad::Layer::Wheel) {
        const int slices = Engine::Wheel::ClampSlices(ConfigManager::Instance().GetConfig().controllerWheelSlices);
        for (int i = 0; i < slices; ++i) {
            rows.push_back(Row(RowKind::Button, kPadWedgeBase + i, L"Slice: " + Engine::Wheel::SliceName(i, slices),
                               Engine::Actions::Title(map.Wedge(profileId == L"global" ? L"" : profileId, i)),
                               i == 0 ? std::wstring(Pad::LayerTitle(Pad::Layer::Wheel)) + (cfg.controllerWheelPickA ? L": push the right stick to a slice, press A" : L": push the right stick to a slice, let go") +
                                            L". The slice count is in Settings > Wheel" : std::wstring()));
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
                rows.push_back(Row(RowKind::Button, kPadBindBase + static_cast<int>(i), label,
                                   inherited.empty() ? L"Nothing" : L"As everywhere", inherited.empty() ? L"" : Engine::Actions::Title(inherited)));
                continue;
            }
            rows.push_back(Row(RowKind::Button, kPadBindBase + static_cast<int>(i), label, Engine::Actions::Title(action)));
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

// ---- Wheel tab ----

namespace {
namespace Wh = Engine::Wheel;

std::wstring WheelChordText(const std::wstring& chord) {
    UINT mods = 0, vk = 0;
    return Hotkey::ParseChord(chord, mods, vk) ? Hotkey::FormatChord(mods, vk) : chord;
}

void SaveBindings(const Engine::Pad::Map& m) {
    ConfigManager::Instance().GetMutableConfig().controllerBindingsJson = Engine::Pad::SerializeOverrides(m.GetOverrides());
}
} // namespace

std::vector<SettingsRow> SettingsController::BuildWheel() {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    const bool desk = m_wheelFor == 0;
    std::vector<SettingsRow> rows;

    rows.push_back(Row(RowKind::Header, 0, L"Wheel"));
    SettingsRow forRow = Row(RowKind::Choice, kWheelFor, L"Wheel for", desk ? L"Keyboard & mouse" : L"Controller",
                             L"Each has its own slices; you can copy one to the other below");
    forRow.options = { L"Keyboard", L"Controller" };
    forRow.optionIndex = m_wheelFor;
    rows.push_back(std::move(forRow));

    const std::wstring chordText = WheelChordText(cfg.desktopWheelKeys);
    if (desk) {
        rows.push_back(ToggleRow(kWheelEnabled, L"Keyboard & mouse wheel", cfg.desktopWheelEnabled,
                                 L"Hold the shortcut, point at a slice (or press arrows / 1-9), let go"));
        SettingsRow keys = Row(RowKind::Hotkey, kWheelKeys, L"Open with", chordText, L"Hold it. Enter to record a new one");
        const std::wstring clash = Hotkey::WheelShortcutClash(cfg.desktopWheelKeys, cfg);
        if (m_capturing && m_captureForWheel) {
            keys.value = m_liveMods ? Hotkey::FormatChord(m_liveMods, 0) : std::wstring(L"…");
            keys.hint = L"Press the new combination (Esc cancels)";
            keys.tone = 4;
        } else if (!clash.empty()) {
            keys.hint = L"Off: " + clash + L" uses this shortcut. Record another";
            keys.tone = 2;
        }
        keys.enabled = cfg.desktopWheelEnabled;
        rows.push_back(std::move(keys));
    }

    const int slices = Wh::ClampSlices(desk ? cfg.desktopWheelSlices : cfg.controllerWheelSlices);
    SettingsRow count = Row(RowKind::Choice, kWheelSlices, L"Slices", std::to_wstring(slices), L"Fewer are easier to hit");
    int countIndex = 0;
    for (size_t i = 0; i < Wh::SliceChoices().size(); ++i) {
        count.options.push_back(std::to_wstring(Wh::SliceChoices()[i]));
        if (Wh::SliceChoices()[i] == slices) countIndex = static_cast<int>(i);
    }
    count.optionIndex = countIndex;
    rows.push_back(std::move(count));

    const std::vector<std::wstring> ids = desk ? Wh::DesktopSlices(cfg.desktopWheel, slices) : Wh::ControllerSlices(PadMap(), L"", slices);
    SettingsRow preview = Row(RowKind::Preview, 0, L"");
    for (const auto& id : ids) preview.options.push_back(id.empty() ? std::wstring() : Engine::Actions::Title(id));
    const int sel = m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) ? m_rows[static_cast<size_t>(m_selected)].id - kWheelSliceBase : -1;
    preview.optionIndex = sel >= 0 && sel < slices ? sel : -1;
    preview.value = desk ? L"Release " + chordText : std::wstring(L"Let go of View");
    rows.push_back(std::move(preview));

    rows.push_back(Row(RowKind::Header, 0, L"Slices"));
    for (int i = 0; i < slices; ++i) {
        const std::wstring& id = ids[static_cast<size_t>(i)];
        rows.push_back(Row(RowKind::Button, kWheelSliceBase + i, Wh::SliceName(i, slices), Engine::Actions::Title(id),
                           i == 0 ? L"Enter or click to choose from every action" : L""));
    }

    rows.push_back(Row(RowKind::Header, 0, L"More"));
    rows.push_back(desk ? Row(RowKind::Button, kWheelCopy, L"Copy from controller", L"Copy",
                              L"Takes the controller's Everywhere wheel; actions that need a controller stay empty")
                        : Row(RowKind::Button, kWheelCopy, L"Copy from keyboard & mouse", L"Copy",
                              L"Replaces the controller's Everywhere wheel (app wheels keep theirs)"));
    rows.push_back(Row(RowKind::Button, kWheelReset, L"Reset to defaults", L"Reset"));
    if (!desk) rows.push_back(Row(RowKind::Note, 0, L"Wheels for one app", L"Settings > Controller, pick the app, Layer: Wheel"));
    return rows;
}

bool SettingsController::ActivateWheel(const SettingsRow& row, int dir) {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    const bool desk = m_wheelFor == 0;
    const int slices = Wh::ClampSlices(desk ? cfg.desktopWheelSlices : cfg.controllerWheelSlices);
    if (row.id >= kWheelSliceBase && row.id < kWheelSliceBase + Wh::kMaxSlices) {
        const int i = row.id - kWheelSliceBase;
        const std::wstring current = desk ? Wh::DesktopSlices(cfg.desktopWheel, slices)[static_cast<size_t>(i)] : PadMap().Wedge(L"", i);
        OpenPicker(L"Wheel · " + Wh::SliceName(i, slices), current, !desk, [this, desk, i, slices](const std::wstring& id) {
            auto& c = ConfigManager::Instance().GetMutableConfig();
            if (desk) {
                c.desktopWheel = Wh::DesktopSlices(c.desktopWheel, std::max(slices, static_cast<int>(c.desktopWheel.size())));
                if (static_cast<int>(c.desktopWheel.size()) <= i) c.desktopWheel.resize(static_cast<size_t>(i) + 1);
                c.desktopWheel[static_cast<size_t>(i)] = id;
            } else {
                auto m = PadMap();
                m.SetWedge(L"global", i, id);
                SaveBindings(m);
            }
            Commit(Change::Other);
            Toast(L"Saved: " + Engine::Actions::Title(id));
        });
        return true;
    }
    switch (row.id) {
        case kWheelFor:
            m_wheelFor = Wrap(m_wheelFor, dir == 0 ? 1 : dir, 2);
            m_rows = BuildRows();
            NormalizeSelection(1);
            return true;
        case kWheelEnabled:
            cfg.desktopWheelEnabled = !cfg.desktopWheelEnabled;
            Commit(Change::Other);
            return true;
        case kWheelKeys:
            m_captureForWheel = true;   // before BeginCapture, so the rows it rebuilds show the recording
            BeginCapture();
            if (!m_capturing) m_captureForWheel = false;
            return true;
        case kWheelSlices: {
            const auto& choices = Wh::SliceChoices();
            int idx = 0;
            for (size_t i = 0; i < choices.size(); ++i) if (choices[i] == slices) idx = static_cast<int>(i);
            const int next = choices[static_cast<size_t>(Wrap(idx, dir == 0 ? 1 : dir, static_cast<int>(choices.size())))];
            if (desk) {
                // keep what was chosen for slices that come back later
                cfg.desktopWheel = Wh::DesktopSlices(cfg.desktopWheel, std::max(next, static_cast<int>(cfg.desktopWheel.size())));
                cfg.desktopWheelSlices = next;
            } else {
                cfg.controllerWheelSlices = next;
            }
            Commit(Change::Other);
            return true;
        }
        case kWheelCopy: {
            if (desk) {
                std::vector<std::wstring> skipped;
                cfg.desktopWheelSlices = Wh::ClampSlices(cfg.controllerWheelSlices);
                cfg.desktopWheel = Wh::CopyToDesktop(Wh::ControllerSlices(PadMap(), L"", cfg.desktopWheelSlices), skipped);
                Commit(Change::Other);
                Toast(skipped.empty() ? std::wstring(L"Copied the controller's wheel")
                                      : L"Copied. Left empty (they need a controller): " + JoinList(skipped));
            } else {
                auto m = PadMap();
                cfg.controllerWheelSlices = Wh::ClampSlices(cfg.desktopWheelSlices);
                Wh::CopyToController(m, Wh::DesktopSlices(cfg.desktopWheel, cfg.controllerWheelSlices));
                SaveBindings(m);
                Commit(Change::Other);
                Toast(L"Copied the keyboard & mouse wheel to the controller");
            }
            return true;
        }
        case kWheelReset:
            if (desk) {
                cfg.desktopWheel.clear();
                cfg.desktopWheelSlices = 8;
            } else {
                const Engine::Pad::Map defaults;
                auto m = PadMap();
                for (int i = 0; i < Wh::kMaxSlices; ++i) m.SetWedge(L"global", i, defaults.Wedge(L"", i));
                SaveBindings(m);
                cfg.controllerWheelSlices = 8;
            }
            Commit(Change::Other);
            Toast(L"Back to the default wheel");
            return true;
        default:
            return false;
    }
}

void SettingsController::OpenAddApp() {
    namespace Pad = Engine::Pad;
    std::set<std::wstring> added;
    for (const auto& p : PadProfileList()) if (!p.exe.empty()) added.insert(p.exe);
    std::vector<PickExtra> extras;
    std::set<std::wstring> listed;
    // apps open now, then the ones Wincast knows the shortcuts of
    struct Found { std::vector<std::pair<std::wstring, std::wstring>> apps; };   // exe, window title
    Found found;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* f = reinterpret_cast<Found*>(lp);
        if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) || (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        wchar_t title[200] = {};
        if (GetWindowTextW(h, title, 200) == 0) return TRUE;
        const std::wstring exe = Engine::Automation::AppOfWindow(h);
        if (exe.empty()) return TRUE;
        if (exe == L"explorer") {
            wchar_t cls[64] = {};
            GetClassNameW(h, cls, 64);
            if (wcscmp(cls, L"CabinetWClass") != 0) return TRUE;   // only File Explorer windows, not the desktop or taskbar
        }
        f->apps.emplace_back(exe, title);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    static const std::set<std::wstring> kSkip = { L"wincast", L"applicationframehost", L"textinputhost", L"shellexperiencehost", L"searchhost",
                                                  L"startmenuexperiencehost", L"lockapp", L"systemsettingsbroker" };
    for (const auto& [exe, title] : found.apps) {
        if (kSkip.count(exe) || added.count(exe) || !listed.insert(exe).second) continue;
        const bool known = !Engine::AppShortcuts::KnownApp(exe).title.empty();
        extras.push_back({ L"Open now", AppTitleFor(exe), known ? L"Shortcuts known" : L"", title, exe });
    }
    for (const auto& app : Engine::AppShortcuts::KnownApps()) {
        if (app.exes.empty() || added.count(app.exes[0]) || listed.count(app.exes[0])) continue;
        listed.insert(app.exes[0]);
        extras.push_back({ L"Apps Wincast knows", app.title, L"", L"Not open now", app.exes[0] });
    }
    m_pickExtrasNote = L"Its buttons start as everywhere; you change only the ones you want";
    OpenPicker(L"Add an app", L"", true, [this](const std::wstring& exe) {
        auto& cfg = ConfigManager::Instance().GetMutableConfig();
        auto custom = Pad::ParseCustomProfiles(cfg.controllerProfilesJson);
        const std::wstring id = L"app:" + exe;
        if (std::none_of(custom.begin(), custom.end(), [&](const Pad::Profile& p) { return p.id == id; })) {
            Pad::Profile p;
            p.id = id;
            p.exe = exe;
            p.title = AppTitleFor(exe);
            p.custom = true;
            custom.push_back(std::move(p));
            cfg.controllerProfilesJson = Pad::SerializeCustomProfiles(custom);
            Commit(Change::Other);
        }
        const auto list = PadProfileList();
        for (int i = 0; i < static_cast<int>(list.size()); ++i) if (list[i].id == id) m_padProfile = i;
        m_padLayer = 0;
        m_rows = BuildRows();
        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) if (m_rows[i].id == kPadProfile) { m_selected = i; m_ensuredSelected = -1; }
        Toast(L"Added " + AppTitleFor(exe) + L": its buttons are as everywhere until you change one");
    }, std::move(extras), true);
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
        const Pad::Binding b = m_padRows[i];
        std::wstring title = Pad::ButtonLabel(b.button);
        if (b.when == Pad::When::Tap) title += L" · tap";
        else if (b.when == Pad::When::Hold) title += L" · hold";
        title += std::wstring(L" · ") + Pad::LayerTitle(b.layer);
        // in an app: its own shortcuts first (its settings file or Wincast's list, plus its menus if it's open)
        std::vector<PickExtra> extras;
        std::wstring note;
        const ProfileChoice& chosen = profiles[static_cast<size_t>(std::clamp(m_padProfile, 0, static_cast<int>(profiles.size()) - 1))];
        const std::wstring exe = chosen.exe;
        static const std::wstring kAsEverywhere = L"\x02everywhere";
        std::wstring current = b.action;
        if (chosen.custom) {
            const std::wstring everywhere = PadMap().Action(L"global", b.layer, b.button, b.when);
            extras.push_back({ L"", L"As everywhere", everywhere.empty() ? std::wstring(L"Nothing") : Engine::Actions::Title(everywhere),
                               L"What this button does in every other app", kAsEverywhere });
            if (current.empty()) current = kAsEverywhere;
        }
        if (!exe.empty() && exe != L"wincast") {
            // the same knowledge the layout AI gets, without reading the window live (earlier reads are remembered)
            const auto known = Engine::AppKnowledge::Quick(exe, WindowOfApp(exe, m_services.previousWindow ? m_services.previousWindow() : nullptr));
            const auto& list = known.shortcuts;
            const std::wstring& source = known.source;
            const std::wstring app = AppTitleFor(exe);
            for (const auto& s : list)
                extras.push_back({ app + L" \u00B7 " + s.group, s.name, PrettyChord(s.keys), s.context.empty() ? std::wstring() : L"In " + s.context, L"keys:" + s.keys });
            note = list.empty() ? L"No shortcuts known for " + app + L": open it, then Wincast, to read its menus; or record keys below"
                                : L"From " + source + (list.size() > 250 ? L"" : L". Type to search them");
        }
        m_pickExtrasNote = note;   // before OpenPicker builds the rows, so the selection lands on the right one
        OpenPicker(title, current, true, [this, profileId, b](const std::wstring& id) {
            auto& c = ConfigManager::Instance().GetMutableConfig();
            if (id == kAsEverywhere) {
                // forget this app's change and its own binding for the button: the everywhere one applies again
                auto overrides = Engine::Pad::ParseOverrides(c.controllerBindingsJson);
                overrides.erase(Engine::Pad::OverrideKey(profileId, b.layer, b.button, b.when));
                c.controllerBindingsJson = Engine::Pad::SerializeOverrides(overrides);
                auto custom = Engine::Pad::ParseCustomProfiles(c.controllerProfilesJson);
                for (auto& p : custom) {
                    if (p.id != profileId) continue;
                    p.bindings.erase(std::remove_if(p.bindings.begin(), p.bindings.end(), [&](const Engine::Pad::Binding& x) {
                        return x.layer == b.layer && x.button == b.button && x.when == b.when; }), p.bindings.end());
                }
                c.controllerProfilesJson = Engine::Pad::SerializeCustomProfiles(custom);
                Commit(Change::Other);
                Toast(L"As everywhere");
                return;
            }
            auto m = PadMap();
            m.Set(profileId, b.layer, b.button, b.when, id);
            c.controllerBindingsJson = Engine::Pad::SerializeOverrides(m.GetOverrides());
            Commit(Change::Other);
            Toast(L"Saved: " + Engine::Actions::Title(id));
        }, std::move(extras));
        (void)dir;
        return true;
    }
    if (row.id >= kPadMacroBase && row.id < kPadMacroBase + 30) {
        OpenMacroEditor(row.id - kPadMacroBase);
        return true;
    }
    if (row.id >= kPadWedgeBase && row.id < kPadWedgeBase + Engine::Wheel::kMaxSlices) {
        const int w = row.id - kPadWedgeBase;
        const std::wstring current = PadMap().Wedge(profileId == L"global" ? L"" : profileId, w);
        OpenPicker(L"Wheel · " + Engine::Wheel::SliceName(w, ConfigManager::Instance().GetConfig().controllerWheelSlices), current, true, [this, profileId, w](const std::wstring& id) {
            auto m = PadMap();
            m.SetWedge(profileId, w, id);
            ConfigManager::Instance().GetMutableConfig().controllerBindingsJson = Engine::Pad::SerializeOverrides(m.GetOverrides());
            Commit(Change::Other);
            Toast(L"Saved: " + Engine::Actions::Title(id));
        });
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
        case kPadVibeTest: Engine::PadEngine::PlayCue(Pad::Haptics::Cue::Shortcut); return true;
        case kPadHintsAlways: cfg.controllerHintsAlways = !cfg.controllerHintsAlways; Commit(Change::Other); return true;
        case kPadStarter:
            cfg.controllerFullMap = !cfg.controllerFullMap;
            Commit(Change::Other);
            Toast(cfg.controllerFullMap ? L"The full map: LB moves around, RB edits, both for sound" : L"The basic map: A clicks, LB switches apps, RB copies and pastes");
            return true;
        case kPadAddApp: OpenAddApp(); return true;
        case kPadSuggested: {
            const Pad::Profile* sug = Pad::SuggestedFor(profiles[static_cast<size_t>(std::clamp(m_padProfile, 0, static_cast<int>(profiles.size()) - 1))].exe);
            if (!sug) return true;
            auto custom = Pad::ParseCustomProfiles(cfg.controllerProfilesJson);
            for (auto& p : custom) {
                if (p.id != profileId) continue;
                p.bindings = sug->bindings;
                p.pointLeft = sug->pointLeft;
                p.pointRight = sug->pointRight;
                p.editRight = sug->editRight;
            }
            cfg.controllerProfilesJson = Pad::SerializeCustomProfiles(custom);
            auto overrides = Pad::ParseOverrides(cfg.controllerBindingsJson);
            for (auto it = overrides.begin(); it != overrides.end();) it = it->first.rfind(profileId + L"/", 0) == 0 ? overrides.erase(it) : std::next(it);
            cfg.controllerBindingsJson = Pad::SerializeOverrides(overrides);
            Commit(Change::Other);
            Toast(L"Using Wincast's suggested buttons for " + sug->title);
            return true;
        }
        case kPadVideoRemote:
            cfg.controllerVideoRemote = !cfg.controllerVideoRemote;
            m_padProfile = 0;
            Commit(Change::Other);
            return true;
        case kPadSlideClicker:
            cfg.controllerSlideClicker = !cfg.controllerSlideClicker;
            m_padProfile = 0;
            Commit(Change::Other);
            return true;
        case kPadWheelButton: {
            static const wchar_t* const kWheelKeys[] = { L"view", L"l3", L"r3", L"p2" };
            cfg.controllerWheelButton = kWheelKeys[Wrap(std::max(0, IndexOf(kWheelKeys, cfg.controllerWheelButton)), dir, 4)];
            Commit(Change::Other);
            return true;
        }
        case kPadWheelPick: cfg.controllerWheelPickA = !cfg.controllerWheelPickA; Commit(Change::Other); return true;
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
            Toast(L"Removed: that app has the everywhere buttons again");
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
    rows.push_back(Row(RowKind::Button, kMacAddAction, L"Action", L"Add…",
                       L"Anything a button can do: open an app or a link, ask the AI, volume, a Wincast feature…"));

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
        case kMacAddAction: {
            if (full()) return true;
            // the same picker as every button, wheel slice and keyboard shortcut
            OpenPicker(L"Macro · add an action", L"", true, [this](const std::wstring& id) {
                namespace M = Engine::Pad::Macros;
                if (id.empty()) return;
                if (id.rfind(L"macro:", 0) == 0) { Toast(L"A macro can't run another macro"); return; }
                if (id == L"wincast_dwim" || Engine::Actions::IsDestructive(id)) { Toast(L"That one can't be a macro step"); return; }
                if (m_macroDraft.steps.size() >= M::kMaxSteps) return;
                M::Step st;
                if (id.rfind(L"keys:", 0) == 0) { st.kind = M::Step::Kind::Keys; st.value = id.substr(5); }
                else { st.kind = M::Step::Kind::Action; st.value = id; }
                m_macroDraft.steps.push_back(std::move(st));
                m_rows = BuildRows();
            });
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
            } else if (cfg.ollamaAutoStart && Engine::OllamaClient::InstalledLocally() && Engine::OllamaClient::HasModelFilesOnDisk()) {
                // Installed with models but not running yet: Wincast starts it on the first question
                note(L"Ollama is installed on this PC", L"Wincast starts it when you ask. Type /ai and a question; the first answer takes a moment");
            } else {
                note(Engine::OllamaClient::InstalledLocally() ? L"Ollama is installed but has no models yet"
                                                              : L"Ollama isn't installed yet",
                     status.empty() ? std::wstring(L"Ollama runs AI models on this PC: private and free") : status);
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

void SettingsController::AddProject(const std::wstring& folder) {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    const std::wstring path = Engine::Workspace::RealPath(Engine::FileOps::Normalize(folder));
    if (path.empty()) { Toast(L"Not a folder path: " + folder); return; }
    if (const std::wstring why = ProjectFolderProblem(path); !why.empty()) { Toast(why); return; }
    for (const auto& p : cfg.aiProjects) {
        if (Util::ToLowerW(Engine::Workspace::RealPath(p.path)) == Util::ToLowerW(path)) { Toast(L"Already a project"); return; }
    }
    if (cfg.aiProjects.size() >= 50) { Toast(L"That's the most projects (50)"); return; }
    cfg.aiProjects.push_back({ path, true });
    Commit(Change::Other);
    Toast(L"Added " + std::filesystem::path(path).filename().wstring() + L": ask the AI about it in the chat");
}

} // namespace Wincast::UI
