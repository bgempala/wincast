#include "Config.h"
#include "SettingsSchema.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include "Version.h"
#include "engine/AiTools.h"
#include "engine/Actions.h"
#include "engine/SecretStore.h"
#include "engine/Wheel.h"
#include <algorithm>
#include <fstream>
#include <filesystem>

namespace Wincast {

ConfigManager& ConfigManager::Instance() {
    static ConfigManager s_instance;
    return s_instance;
}

ConfigManager::ConfigManager() {
    SetDefaults();
}

void ConfigManager::SetDefaults() {
    m_config = AppConfig{};

    m_webEngines = {
        { L"g",    { L"g",    L"Google",         L"https://www.google.com/search?q={query}" } },
        { L"yt",   { L"yt",   L"YouTube",        L"https://www.youtube.com/results?search_query={query}" } },
        { L"gh",   { L"gh",   L"GitHub",         L"https://github.com/search?q={query}" } },
        { L"wiki", { L"wiki", L"Wikipedia",      L"https://en.wikipedia.org/wiki/Special:Search?search={query}" } },
        { L"w",    { L"w",    L"Wikipedia",      L"https://en.wikipedia.org/wiki/Special:Search?search={query}" } },
        { L"ddg",  { L"ddg",  L"DuckDuckGo",     L"https://duckduckgo.com/?q={query}" } },
        { L"b",    { L"b",    L"Bing",           L"https://www.bing.com/search?q={query}" } },
        { L"maps", { L"maps", L"Google Maps",    L"https://www.google.com/maps/search/{query}" } },
        { L"so",   { L"so",   L"Stack Overflow", L"https://stackoverflow.com/search?q={query}" } },
        { L"r",    { L"r",    L"Reddit",         L"https://www.reddit.com/search/?q={query}" } }
    };
}

std::wstring ConfigManager::GetConfigFilePath() const {
    return Util::ResolveUserFile(L"config.json");
}

bool ConfigManager::Load() {
    std::wstring filePath = GetConfigFilePath();
    std::ifstream file(std::filesystem::path(filePath), std::ios::binary);
    if (!file.is_open()) {
        // A fresh install: nothing changes how Windows behaves until the welcome asks (the Store requires that consent)
        m_config.welcomeDone = false;
        m_config.activationKey = L"Alt+Space";
        m_config.clipboardHistory = false;
        m_config.lastVersion = Util::ToWide(WINCAST_VERSION_STRING);
        Save();
        return true;
    }

    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto parsed = Util::JsonValue::parse(content);
    if (!parsed || !parsed->is_object()) {
        return false;
    }

    const auto& root = *parsed;
    auto str = [&](const char* key, std::wstring& out) {
        if (root.contains(key) && root[key].is_string()) out = Util::ToWide(root[key].as_string());
    };
    auto flag = [&](const char* key, bool& out) {
        if (root.contains(key) && root[key].is_bool()) out = root[key].as_bool(out);
    };
    auto num = [&](const char* key, int& out) {
        if (root.contains(key) && root[key].is_number()) out = root[key].as_int(out);
    };

    str("activation_key", m_config.activationKey);
    flag("dark_mode", m_config.darkMode);
    m_config.theme = m_config.darkMode ? L"dark" : L"light";
    if (!root.contains("dark_mode")) m_config.theme = L"system";
    str("theme", m_config.theme);
    num("window_width", m_config.windowWidth);
    num("window_height", m_config.windowHeight);
    flag("gpu_rendering", m_config.gpuRendering);
    flag("glass_background", m_config.glassBackground);
    num("max_results", m_config.maxResults);
    str("default_search_engine", m_config.defaultSearchEngine);
    str("ollama_endpoint", m_config.ollamaEndpoint);
    str("ollama_model", m_config.ollamaModel);
    flag("ollama_autostart", m_config.ollamaAutoStart);
    flag("ollama_gpu_only", m_config.ollamaGpuOnly);
    flag("ollama_think", m_config.ollamaThink);
    num("ollama_num_ctx", m_config.ollamaNumCtx);
    // 4K was the default before 0.9.4 and is saved in old configs, but Wincast's tool prompt alone is ~4.5K tokens
    if (m_config.ollamaNumCtx < 8192) m_config.ollamaNumCtx = 8192;
    num("ollama_keep_alive_minutes", m_config.ollamaKeepAliveMinutes);
    flag("ai_actions", m_config.enableAiActions);
    if (root.contains("ai_permission")) {
        str("ai_permission", m_config.aiPermission);
    } else if (root.contains("ai_confirm_automation") && root["ai_confirm_automation"].is_bool()) {
        // older configs: "ask before it controls an app" on -> ask before everything, off -> ask before serious steps
        m_config.aiPermission = root["ai_confirm_automation"].as_bool() ? L"always" : L"auto";
    }
    flag("ai_save_chats", m_config.aiSaveChats);
    flag("ai_command_line", m_config.aiCommandLine);
    flag("welcome_done", m_config.welcomeDone);
    str("last_version", m_config.lastVersion);
    num("christmas_offered", m_config.christmasOffered);   // Themes::ApplyChristmasSeason's memory
    num("christmas_ended", m_config.christmasEnded);
    Engine::Ai::Tools::SetCommandLineEnabled(m_config.aiCommandLine);
    if (root.contains("ai_folders") && root["ai_folders"].is_array()) {
        m_config.aiFolders.clear();
        for (size_t i = 0; i < root["ai_folders"].size(); ++i) {
            if (root["ai_folders"][i].is_string()) m_config.aiFolders.push_back(Util::ToWide(root["ai_folders"][i].as_string()));
        }
    }
    if (root.contains("ai_projects") && root["ai_projects"].is_array()) {
        m_config.aiProjects.clear();
        const auto& arr = root["ai_projects"];
        for (size_t i = 0; i < arr.size(); ++i) {
            AppConfig::AiProject p;
            if (arr[i].is_string()) p.path = Util::ToWide(arr[i].as_string());
            else if (arr[i].is_object()) {
                if (arr[i]["path"].is_string()) p.path = Util::ToWide(arr[i]["path"].as_string());
                if (arr[i]["commands"].is_bool()) p.commands = arr[i]["commands"].as_bool();
            }
            if (!p.path.empty()) m_config.aiProjects.push_back(std::move(p));
        }
    }
    str("ai_project_mode", m_config.aiProjectMode);
    if (m_config.aiProjectMode != L"careful" && m_config.aiProjectMode != L"balanced" && m_config.aiProjectMode != L"hands_off") m_config.aiProjectMode = L"balanced";
    str("ai_provider", m_config.aiProvider);
    str("cloud_model", m_config.cloudModel);
    str("cloud_base_url", m_config.cloudBaseUrl);
    str("claude_code_path", m_config.claudeCodePath);
    if (root.contains("mcp_servers") && root["mcp_servers"].is_object()) m_config.mcpServersJson = root["mcp_servers"].serialize(false);
    flag("clipboard_history", m_config.clipboardHistory);
    str("clipboard_hotkey", m_config.clipboardHotkey);
    flag("enable_everything_ipc", m_config.enableEverythingIPC);
    flag("enable_windows_search", m_config.enableWindowsSearch);
    flag("enable_window_hotkeys", m_config.enableWindowHotkeys);
    flag("game_mode", m_config.gameMode);
    flag("tray_icon", m_config.trayIcon);
    str("controller_mode", m_config.controllerMode);
    if (m_config.controllerMode != L"ask" && m_config.controllerMode != L"on" && m_config.controllerMode != L"off") m_config.controllerMode = L"ask";
    flag("controller_game_aside", m_config.controllerGameAside);
    if (root.contains("controller_never_apps") && root["controller_never_apps"].is_array()) {
        m_config.controllerNeverApps.clear();
        for (size_t i = 0; i < root["controller_never_apps"].size(); ++i) {
            if (root["controller_never_apps"][i].is_string()) m_config.controllerNeverApps.push_back(Util::ToWide(root["controller_never_apps"][i].as_string()));
        }
    }
    num("controller_pointer_speed", m_config.controllerPointerSpeed);
    num("controller_accel", m_config.controllerAccel);
    num("controller_scroll_speed", m_config.controllerScrollSpeed);
    num("controller_deadzone", m_config.controllerDeadzone);
    num("controller_hold_ms", m_config.controllerHoldMs);
    num("controller_hint_ms", m_config.controllerHintMs);
    flag("controller_rumble", m_config.controllerRumble);
    flag("controller_dpad_lockout", m_config.controllerDpadLockout);
    flag("controller_deadzone_auto", m_config.controllerDeadzoneAuto);
    flag("controller_kinetic", m_config.controllerKinetic);
    str("controller_paddle_left", m_config.controllerPaddleLeft);
    str("controller_paddle_right", m_config.controllerPaddleRight);
    str("controller_big_screen", m_config.controllerBigScreen);
    if (root.contains("controller_profiles") && root["controller_profiles"].is_array()) m_config.controllerProfilesJson = root["controller_profiles"].serialize(false);
    if (root.contains("controller_haptics")) num("controller_haptics", m_config.controllerHaptics);
    else if (!m_config.controllerRumble) m_config.controllerHaptics = 0;   // the older on / off switch
    m_config.controllerHaptics = std::clamp(m_config.controllerHaptics, 0, 3);
    if (root.contains("controller_stats") && root["controller_stats"].is_object()) m_config.controllerStatsJson = root["controller_stats"].serialize(false);
    flag("controller_practice_done", m_config.controllerPracticeDone);
    if (root.contains("controller_always_apps") && root["controller_always_apps"].is_array()) {
        m_config.controllerAlwaysApps.clear();
        const auto& arr = root["controller_always_apps"];
        for (size_t i = 0; i < arr.size() && i < 100; ++i) if (arr[i].is_string()) m_config.controllerAlwaysApps.push_back(Util::ToWide(arr[i].as_string()));
    }
    num("controller_idle_minutes", m_config.controllerIdleMinutes);
    m_config.controllerIdleMinutes = std::clamp(m_config.controllerIdleMinutes, 0, 120);
    num("controller_wheel_slices", m_config.controllerWheelSlices);
    m_config.controllerWheelSlices = Engine::Wheel::ClampSlices(m_config.controllerWheelSlices);
    // 0.9.1 split "Starter layouts" (the full map and app profiles together): the map choice carries over, app
    // profiles became ones you add per app
    if (root.contains("controller_full_map")) flag("controller_full_map", m_config.controllerFullMap);
    else flag("controller_starter_layouts", m_config.controllerFullMap);
    flag("controller_video_remote", m_config.controllerVideoRemote);
    flag("controller_slide_clicker", m_config.controllerSlideClicker);
    str("controller_wheel_button", m_config.controllerWheelButton);
    flag("controller_wheel_pick_a", m_config.controllerWheelPickA);
    flag("controller_hints_always", m_config.controllerHintsAlways);
    flag("desktop_wheel", m_config.desktopWheelEnabled);
    str("desktop_wheel_keys", m_config.desktopWheelKeys);
    if (Engine::Actions::ParseChord(m_config.desktopWheelKeys).size() < 2) m_config.desktopWheelKeys = L"ctrl+alt+space";   // needs a modifier
    num("desktop_wheel_slices", m_config.desktopWheelSlices);
    m_config.desktopWheelSlices = Engine::Wheel::ClampSlices(m_config.desktopWheelSlices);
    if (root.contains("desktop_wheel_actions") && root["desktop_wheel_actions"].is_array()) {
        m_config.desktopWheel.clear();
        const auto& arr = root["desktop_wheel_actions"];
        for (size_t i = 0; i < arr.size() && i < static_cast<size_t>(Engine::Wheel::kMaxSlices); ++i)
            m_config.desktopWheel.push_back(arr[i].is_string() ? Util::ToWide(arr[i].as_string()) : std::wstring());
    }
    if (root.contains("controller_macros") && root["controller_macros"].is_array()) m_config.controllerMacrosJson = root["controller_macros"].serialize(false);
    m_config.controllerPointerSpeed = std::clamp(m_config.controllerPointerSpeed, 1, 10);
    m_config.controllerAccel = std::clamp(m_config.controllerAccel, 1, 10);
    m_config.controllerScrollSpeed = std::clamp(m_config.controllerScrollSpeed, 1, 10);
    m_config.controllerDeadzone = std::clamp(m_config.controllerDeadzone, 5, 40);
    m_config.controllerHoldMs = std::clamp(m_config.controllerHoldMs, 250, 1000);
    m_config.controllerHintMs = std::clamp(m_config.controllerHintMs, 0, 2000);
    if (root.contains("controller_bindings") && root["controller_bindings"].is_object()) m_config.controllerBindingsJson = root["controller_bindings"].serialize(false);
    num("index_depth", m_config.indexDepth);

    if (root.contains("index_folders") && root["index_folders"].is_array()) {
        m_config.indexFolders.clear();
        for (size_t i = 0; i < root["index_folders"].size(); ++i) {
            if (root["index_folders"][i].is_string()) {
                m_config.indexFolders.push_back(Util::ToWide(root["index_folders"][i].as_string()));
            }
        }
    }

    flag("snippets_enabled", m_config.snippetsEnabled);
    if (root.contains("snippets") && root["snippets"].is_array()) {
        m_config.snippets.clear();
        for (size_t i = 0; i < root["snippets"].size(); ++i) {
            const auto& item = root["snippets"][i];
            SnippetConfig s;
            s.trigger = Util::ToWide(item["trigger"].as_string());
            s.text = Util::ToWide(item["text"].as_string());
            if (!s.trigger.empty() && !s.text.empty()) m_config.snippets.push_back(std::move(s));
        }
    }
    str("writing_hotkey", m_config.writingHotkey);
    str("folder_jump_hotkey", m_config.folderJumpHotkey);
    str("ocr_hotkey", m_config.ocrHotkey);
    str("ocr_language", m_config.ocrLanguage);
    if (root.contains("text_commands") && root["text_commands"].is_array()) {
        m_config.textCommands.clear();
        for (size_t i = 0; i < root["text_commands"].size(); ++i) {
            const auto& item = root["text_commands"][i];
            TextCommandConfig c;
            c.name = Util::ToWide(item["name"].as_string());
            c.prompt = Util::ToWide(item["prompt"].as_string());
            if (!c.name.empty() && !c.prompt.empty()) m_config.textCommands.push_back(std::move(c));
        }
    }

    if (root.contains("hotkeys") && root["hotkeys"].is_array()) {
        m_config.hotkeys.clear();
        for (size_t i = 0; i < root["hotkeys"].size(); ++i) {
            const auto& item = root["hotkeys"][i];
            HotkeyBinding b;
            b.keys = Util::ToWide(item["keys"].as_string());
            b.action = Util::ToWide(item["action"].as_string());
            // saved by an older Wincast: a type and a target, converted to the action they meant
            if (b.action.empty())
                b.action = Engine::Actions::FromLegacyBinding(Util::ToWide(item["type"].as_string()), Util::ToWide(item["target"].as_string()));
            b.label = Util::ToWide(item["label"].as_string());
            if (!b.keys.empty() && !b.action.empty()) m_config.hotkeys.push_back(std::move(b));
        }
    }

    if (root.contains("web_engines") && root["web_engines"].is_array()) {
        m_webEngines.clear();
        for (size_t i = 0; i < root["web_engines"].size(); ++i) {
            const auto& item = root["web_engines"][i];
            WebEngine engine;
            engine.prefix = Util::ToLowerW(Util::ToWide(item["prefix"].as_string()));
            engine.name = Util::ToWide(item["name"].as_string());
            engine.urlTemplate = Util::ToWide(item["url"].as_string());
            if (!engine.prefix.empty() && !engine.urlTemplate.empty()) {
                m_webEngines[engine.prefix] = engine;
            }
        }
    }

    Schema::Load(root, m_config);

    // 0.9.4: "Plan with Gemini" (a local chat only) became the helper AI. Whoever had it working keeps Gemini writing plans.
    if (!root.contains("ai_helper") && m_config.aiPlanner && m_config.aiProvider == L"ollama" && !Engine::SecretStore::GetKey(L"gemini").empty())
        m_config.aiHelper = L"gemini";

    // Keep hand-edited values sane
    m_config.windowWidth = std::clamp(m_config.windowWidth, 480, 1600);
    m_config.windowHeight = std::clamp(m_config.windowHeight, 240, 1200);
    m_config.maxResults = std::clamp(m_config.maxResults, 1, 50);
    m_config.indexDepth = std::clamp(m_config.indexDepth, 1, 6);
    m_config.ollamaNumCtx = std::clamp(m_config.ollamaNumCtx, 2048, 32768);
    m_config.ollamaKeepAliveMinutes = std::clamp(m_config.ollamaKeepAliveMinutes, 0, 120);
    m_config.aiPermission = Util::ToLowerW(Util::TrimW(m_config.aiPermission));
    if (m_config.aiPermission != L"always") m_config.aiPermission = L"auto";
    m_config.aiProvider = Util::ToLowerW(Util::TrimW(m_config.aiProvider));
    {
        static const wchar_t* providers[] = { L"ollama", L"openai", L"anthropic", L"gemini", L"openrouter", L"custom", L"claude_code" };
        if (std::none_of(std::begin(providers), std::end(providers), [&](const wchar_t* p) { return m_config.aiProvider == p; }))
            m_config.aiProvider = L"ollama";
    }
    while (!m_config.cloudBaseUrl.empty() && m_config.cloudBaseUrl.back() == L'/') m_config.cloudBaseUrl.pop_back();
    while (!m_config.ollamaEndpoint.empty() && m_config.ollamaEndpoint.back() == L'/') {
        m_config.ollamaEndpoint.pop_back();
    }
    if (m_config.ollamaEndpoint.empty()) m_config.ollamaEndpoint = L"http://127.0.0.1:11434";

    return true;
}

bool ConfigManager::Save() {
    Util::JsonValue root(Util::JsonValue::ObjectType{});
    root["activation_key"] = Util::ToUtf8(m_config.activationKey);
    root["theme"] = Util::ToUtf8(m_config.theme);
    root["window_width"] = m_config.windowWidth;
    root["window_height"] = m_config.windowHeight;
    root["gpu_rendering"] = m_config.gpuRendering;
    root["glass_background"] = m_config.glassBackground;
    root["max_results"] = m_config.maxResults;
    root["default_search_engine"] = Util::ToUtf8(m_config.defaultSearchEngine);
    root["ollama_endpoint"] = Util::ToUtf8(m_config.ollamaEndpoint);
    root["ollama_model"] = Util::ToUtf8(m_config.ollamaModel);
    root["ollama_autostart"] = m_config.ollamaAutoStart;
    root["ollama_gpu_only"] = m_config.ollamaGpuOnly;
    root["ollama_think"] = m_config.ollamaThink;
    root["ollama_num_ctx"] = m_config.ollamaNumCtx;
    root["ollama_keep_alive_minutes"] = m_config.ollamaKeepAliveMinutes;
    root["ai_actions"] = m_config.enableAiActions;
    root["ai_permission"] = Util::ToUtf8(m_config.aiPermission);
    root["ai_save_chats"] = m_config.aiSaveChats;
    root["ai_command_line"] = m_config.aiCommandLine;
    root["welcome_done"] = m_config.welcomeDone;
    root["last_version"] = Util::ToUtf8(m_config.lastVersion);
    root["christmas_offered"] = m_config.christmasOffered;
    root["christmas_ended"] = m_config.christmasEnded;
    {
        Util::JsonValue::ArrayType aiFolders;
        for (const auto& f : m_config.aiFolders) aiFolders.emplace_back(Util::ToUtf8(f));
        root["ai_folders"] = aiFolders;
    }
    {
        Util::JsonValue::ArrayType projects;
        for (const auto& p : m_config.aiProjects) {
            Util::JsonValue::ObjectType o;
            o["path"] = Util::ToUtf8(p.path);
            o["commands"] = p.commands;
            projects.emplace_back(Util::JsonValue(o));
        }
        root["ai_projects"] = projects;
    }
    root["ai_project_mode"] = Util::ToUtf8(m_config.aiProjectMode);
    root["ai_provider"] = Util::ToUtf8(m_config.aiProvider);
    root["cloud_model"] = Util::ToUtf8(m_config.cloudModel);
    root["cloud_base_url"] = Util::ToUtf8(m_config.cloudBaseUrl);
    root["claude_code_path"] = Util::ToUtf8(m_config.claudeCodePath);
    if (auto servers = Util::JsonValue::parse(m_config.mcpServersJson); servers && servers->is_object()) root["mcp_servers"] = *servers;
    else root["mcp_servers"] = Util::JsonValue(Util::JsonValue::ObjectType{});
    root["clipboard_history"] = m_config.clipboardHistory;
    root["clipboard_hotkey"] = Util::ToUtf8(m_config.clipboardHotkey);
    root["enable_everything_ipc"] = m_config.enableEverythingIPC;
    root["enable_windows_search"] = m_config.enableWindowsSearch;
    root["enable_window_hotkeys"] = m_config.enableWindowHotkeys;
    root["game_mode"] = m_config.gameMode;
    root["tray_icon"] = m_config.trayIcon;
    root["controller_mode"] = Util::ToUtf8(m_config.controllerMode);
    root["controller_game_aside"] = m_config.controllerGameAside;
    {
        Util::JsonValue::ArrayType never;
        for (const auto& a : m_config.controllerNeverApps) never.emplace_back(Util::ToUtf8(a));
        root["controller_never_apps"] = never;
    }
    root["controller_pointer_speed"] = m_config.controllerPointerSpeed;
    root["controller_accel"] = m_config.controllerAccel;
    root["controller_scroll_speed"] = m_config.controllerScrollSpeed;
    root["controller_deadzone"] = m_config.controllerDeadzone;
    root["controller_hold_ms"] = m_config.controllerHoldMs;
    root["controller_hint_ms"] = m_config.controllerHintMs;
    root["controller_rumble"] = m_config.controllerRumble;
    root["controller_dpad_lockout"] = m_config.controllerDpadLockout;
    root["controller_deadzone_auto"] = m_config.controllerDeadzoneAuto;
    root["controller_kinetic"] = m_config.controllerKinetic;
    root["controller_paddle_left"] = Util::ToUtf8(m_config.controllerPaddleLeft);
    root["controller_paddle_right"] = Util::ToUtf8(m_config.controllerPaddleRight);
    root["controller_big_screen"] = Util::ToUtf8(m_config.controllerBigScreen);
    root["controller_haptics"] = m_config.controllerHaptics;
    if (auto st = Util::JsonValue::parse(m_config.controllerStatsJson); st && st->is_object()) root["controller_stats"] = *st;
    root["controller_practice_done"] = m_config.controllerPracticeDone;
    {
        Util::JsonValue::ArrayType always;
        for (const auto& a : m_config.controllerAlwaysApps) always.emplace_back(Util::ToUtf8(a));
        root["controller_always_apps"] = always;
    }
    root["controller_idle_minutes"] = m_config.controllerIdleMinutes;
    root["controller_wheel_slices"] = m_config.controllerWheelSlices;
    root["controller_full_map"] = m_config.controllerFullMap;
    root["controller_video_remote"] = m_config.controllerVideoRemote;
    root["controller_slide_clicker"] = m_config.controllerSlideClicker;
    root["controller_wheel_button"] = Util::ToUtf8(m_config.controllerWheelButton);
    root["controller_wheel_pick_a"] = m_config.controllerWheelPickA;
    root["controller_hints_always"] = m_config.controllerHintsAlways;
    root["desktop_wheel"] = m_config.desktopWheelEnabled;
    root["desktop_wheel_keys"] = Util::ToUtf8(m_config.desktopWheelKeys);
    root["desktop_wheel_slices"] = m_config.desktopWheelSlices;
    if (!m_config.desktopWheel.empty()) {
        Util::JsonValue::ArrayType wheel;
        for (const auto& a : m_config.desktopWheel) wheel.emplace_back(Util::ToUtf8(a));
        root["desktop_wheel_actions"] = wheel;
    }
    if (auto pr = Util::JsonValue::parse(m_config.controllerProfilesJson); pr && pr->is_array()) root["controller_profiles"] = *pr;
    else root["controller_profiles"] = Util::JsonValue(Util::JsonValue::ArrayType{});
    if (auto m = Util::JsonValue::parse(m_config.controllerMacrosJson); m && m->is_array()) root["controller_macros"] = *m;
    else root["controller_macros"] = Util::JsonValue(Util::JsonValue::ArrayType{});
    if (auto b = Util::JsonValue::parse(m_config.controllerBindingsJson); b && b->is_object()) root["controller_bindings"] = *b;
    else root["controller_bindings"] = Util::JsonValue(Util::JsonValue::ObjectType{});
    root["index_depth"] = m_config.indexDepth;

    Util::JsonValue::ArrayType folders;
    for (const auto& f : m_config.indexFolders) folders.emplace_back(Util::ToUtf8(f));
    root["index_folders"] = folders;

    root["snippets_enabled"] = m_config.snippetsEnabled;
    Util::JsonValue::ArrayType snippetsArr;
    for (const auto& s : m_config.snippets) {
        Util::JsonValue::ObjectType o;
        o["trigger"] = Util::ToUtf8(s.trigger);
        o["text"] = Util::ToUtf8(s.text);
        snippetsArr.emplace_back(o);
    }
    root["snippets"] = snippetsArr;
    root["writing_hotkey"] = Util::ToUtf8(m_config.writingHotkey);
    root["folder_jump_hotkey"] = Util::ToUtf8(m_config.folderJumpHotkey);
    root["ocr_hotkey"] = Util::ToUtf8(m_config.ocrHotkey);
    root["ocr_language"] = Util::ToUtf8(m_config.ocrLanguage);
    Util::JsonValue::ArrayType commandsArr;
    for (const auto& c : m_config.textCommands) {
        Util::JsonValue::ObjectType o;
        o["name"] = Util::ToUtf8(c.name);
        o["prompt"] = Util::ToUtf8(c.prompt);
        commandsArr.emplace_back(o);
    }
    root["text_commands"] = commandsArr;

    Util::JsonValue::ArrayType hotkeysArr;
    for (const auto& b : m_config.hotkeys) {
        Util::JsonValue::ObjectType o;
        o["keys"] = Util::ToUtf8(b.keys);
        o["action"] = Util::ToUtf8(b.action);
        o["label"] = Util::ToUtf8(b.label);
        hotkeysArr.emplace_back(o);
    }
    root["hotkeys"] = hotkeysArr;

    Util::JsonValue::ArrayType enginesArr;
    for (const auto& [prefix, engine] : m_webEngines) {
        Util::JsonValue::ObjectType engineObj;
        engineObj["prefix"] = Util::ToUtf8(engine.prefix);
        engineObj["name"] = Util::ToUtf8(engine.name);
        engineObj["url"] = Util::ToUtf8(engine.urlTemplate);
        enginesArr.emplace_back(engineObj);
    }
    root["web_engines"] = enginesArr;

    Schema::Save(m_config, root);

    std::string jsonStr = root.serialize(true);

    auto writeTo = [&](const std::wstring& path) {
        std::ofstream file(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        if (!file.is_open()) return false;
        file.write(jsonStr.data(), static_cast<std::streamsize>(jsonStr.size()));
        return file.good();
    };

    return writeTo(GetConfigFilePath());
}

void ConfigManager::RemoveWebEngine(const std::wstring& prefix) {
    m_webEngines.erase(prefix);
}

void ConfigManager::AddOrUpdateWebEngine(const WebEngine& engine) {
    if (!engine.prefix.empty()) {
        m_webEngines[engine.prefix] = engine;
    }
}

} // namespace Wincast
