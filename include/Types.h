#pragma once

#include <string>
#include <vector>
#include <windows.h>

namespace Wincast {

enum class ItemType {
    Application,
    File,
    WindowAction,
    MathResult,
    CurrencyResult,
    WebSearchResult,
    OllamaPrompt,
    SystemCommand,
    AiChat,          // a saved AI chat (listed under /ai); executionArg = its id
    ClipboardEntry,  // clipboard history ("clip"); id = "clip:<time>", executionArg = the text
    Emoji            // an emoji or symbol ("emoji heart", ":fire"); executionArg = the character(s), pasted on Enter
};

enum class WindowSnapType {
    LeftHalf,
    RightHalf,
    TopHalf,
    BottomHalf,
    Maximize,
    Minimize,
    Center,
    Restore,
    // Raycast-style layouts
    LeftThird, CenterThird, RightThird, LeftTwoThirds, RightTwoThirds,
    TopLeftQuarter, TopRightQuarter, BottomLeftQuarter, BottomRightQuarter,
    AlmostMaximize,      // 90% of the screen, centred
    ReasonableSize,      // 60% of the screen (at most 1025x900), centred
    NextDisplay, PreviousDisplay,
    ToggleOnTop
};

enum class ActionType {
    Open,
    OpenFolder,
    RunAsAdmin,
    CopyResult,
    CopyPath,
    CopyFullExpression,
    WebSearch,
    AskAi,
    Close,
    Delete,
    Pin,
    Alternate   // a row's second way of running (feedback without diagnostics...)
};

struct ActionItem {
    ActionType type;
    std::wstring title;
    std::wstring shortcut; // e.g. "↵", "Ctrl+Enter", "Ctrl+Shift+C"
};

struct SearchResultItem {
    std::wstring id;
    ItemType type = ItemType::Application;
    std::wstring title;
    std::wstring titleLower;     // Pre-lowered title used by the matcher (apps only)
    std::wstring subtitle;
    std::wstring accessory;      // e.g. "Application", "Calculation", "Window"
    std::wstring iconGlyph;      // Fallback symbol when no real icon is available
    std::wstring targetPath;     // For files/executables
    std::wstring executionArg;   // Arguments or URL or copy text
    int score = 0;               // Match ranking score
    std::wstring section;        // Heading the row is listed under ("Best match", "Apps & files"); empty = none
    bool isFolder = false;
    WindowSnapType snapType = WindowSnapType::Center;

    bool operator<(const SearchResultItem& other) const {
        return score > other.score; // Higher score first
    }
};

// A user-defined global shortcut, e.g. Ctrl+Shift+W -> open WhatsApp. The action is an id from the one action
// catalogue (engine/Actions.h), the same ids a controller button holds: "app:WhatsApp", "open:https://...",
// "ai:summarize my clipboard", "volume_up", "macro:m1", "keys:ctrl+b"...
struct HotkeyBinding {
    std::wstring keys;    // "Ctrl+Shift+W"
    std::wstring action;  // "app:WhatsApp"
    std::wstring label;   // optional display name
};

// A user-defined entry of the Writing Tools menu, e.g. "Reply politely" -> "Write a polite reply to this message."
struct TextCommandConfig {
    std::wstring name;
    std::wstring prompt;
};

// A text snippet: typing the trigger (":sig") anywhere replaces it with the text.
struct SnippetConfig {
    std::wstring trigger;
    std::wstring text;
};

struct AppConfig {
    std::wstring activationKey = L"Win"; // "Win", "Alt+Space", "Ctrl+Space"
    std::wstring theme = L"system";      // "system", "dark" or "light"
    bool darkMode = true;                // Legacy flag, used when "theme" is absent
    int windowWidth = 750;
    int windowHeight = 540;              // Maximum height of the expanded window
    bool gpuRendering = false;           // Draw on the GPU (uses ~45 MB more memory; no visible difference)
    bool glassBackground = true;         // Frosted backdrop drawn by Windows 11 (no memory of ours); off = solid background
    int maxResults = 12;
    std::wstring defaultSearchEngine = L"https://www.google.com/search?q={query}";

    // Ollama / AI
    std::wstring ollamaEndpoint = L"http://127.0.0.1:11434";
    std::wstring ollamaModel;            // Empty = pick an installed model automatically
    bool ollamaAutoStart = true;         // Launch `ollama serve` when the endpoint is local and down
    bool ollamaGpuOnly = true;           // Offload every layer to the GPU (num_gpu = 999); CPU inference is far too slow
    bool ollamaThink = false;            // Let reasoning models "think" before answering (slower)
    int ollamaNumCtx = 8192;             // Context window in tokens; chat history is trimmed to fit. Never under 8K: the tool prompt alone is ~4.5K
    int ollamaKeepAliveMinutes = 10;     // How long Ollama keeps the model in memory after the last answer (0 = unload at once)
    bool enableAiActions = true;         // Let the AI perform tasks (open apps, snap windows...)
    // "auto": does what you ask and asks first only before serious steps (sending, deleting, anything after it read
    // text you didn't write); "always": every step that changes something waits for your Enter. Reading never asks.
    // Some things are never possible whatever this says (deleting files, shutting down, typing into terminals...).
    std::wstring aiPermission = L"auto";
    bool aiSaveChats = true;
    // The AI's sandboxed command line (run_command): PowerShell in a locked-down work folder. Off until the user turns it
    // on, because it can read the user's files and reach the network.
    bool aiCommandLine = false;             // Keep AI chats on this PC (%APPDATA%\Wincast\chats) so /ai can reopen them
    // Extra folders the AI may sort, move and rename in (besides Desktop, Documents, Downloads, Pictures, Videos, Music,
    // OneDrive). System and program folders, AppData and code repositories stay off limits whatever is listed here.
    std::vector<std::wstring> aiFolders;
    // Project folders (code, websites, writing...) the AI may work in like a developer: read and search everything,
    // write and edit files (each change saved first, so a task can be undone), and, when `commands` is on, run builds
    // and tests there. .git internals, secrets and Wincast's own folders stay off limits.
    struct AiProject { std::wstring path; bool commands = true; };
    std::vector<AiProject> aiProjects;
    // How the safety model decides in a project: "careful" asks before anything that changes files outside the
    // AI's own edits, "balanced" asks only when a step is risky or doesn't fit what you asked, "hands_off" asks
    // only before destructive or outward steps. Hard limits apply in every mode.
    std::wstring aiProjectMode = L"balanced";

    // Which AI answers: "ollama" (local, default), "openai", "anthropic", "gemini", "openrouter", "custom" (any
    // OpenAI-compatible server) or "claude_code" (the Claude Code app on this PC, with Wincast's tools only).
    // Keys are kept encrypted for this Windows account in %APPDATA%\Wincast\keys.dat, never in this file.
    std::wstring aiProvider = L"ollama";
    std::wstring cloudModel;             // model for the cloud providers; empty = the provider's default / first listed
    std::wstring cloudBaseUrl;           // "custom": e.g. http://127.0.0.1:1234/v1 (LM Studio)
    std::wstring claudeCodePath;         // empty = look in %USERPROFILE%\.local\bin and on PATH

    // Connectors: other programs' tools (MCP servers) the AI may use, in the same shape as Claude Desktop's
    // "mcpServers": {"name": {"command": "...", "args": [...], "env": {...}}} plus Wincast's own keys "enabled",
    // "trust" ("ask" = code and irreversible steps ask first; "trusted" = only irreversible steps ask), "allow"
    // (tools the user unblocked), "only" (offer just these tools) and "timeout" (seconds). Kept as the JSON text.
    std::string mcpServersJson = "{}";

    // Clipboard history (type "clip" in Wincast, or the shortcut): text you copy, kept encrypted on this PC
    bool clipboardHistory = true;
    std::wstring clipboardHotkey = L"Ctrl+Alt+V";

    // Writing tools: select text in any app, press the shortcut, pick Rewrite / Summarize / ...
    std::wstring writingHotkey = L"Alt+Shift+W";   // empty = off; if another program owns it, a free alternative is picked
    std::vector<TextCommandConfig> textCommands;
    std::wstring folderJumpHotkey = L"Ctrl+Alt+J"; // in an Open / Save dialog: jump to a folder open in Explorer; empty = off
    std::wstring ocrHotkey = L"Alt+Shift+T";       // drag a rectangle on screen and read the text in it; empty = off
    std::wstring ocrLanguage;                      // OCR language tag such as "en-US"; empty = your Windows languages

    // Text snippets (":date" -> today's date). Off by default: while on, Wincast watches what you type for triggers.
    bool snippetsEnabled = false;
    std::vector<SnippetConfig> snippets;

    bool enableEverythingIPC = true;
    bool enableWindowsSearch = true;     // Use the Windows Search index for files when Everything isn't there, and for "find <text>"
    bool enableWindowHotkeys = true;
    bool gameMode = true;                // Leave the Win key to Windows while a full-screen game / presentation is running
    // First run: a fresh install shows the welcome (how to open Wincast, AI, privacy, start with Windows). Until the user
    // picks it there, the Windows key is left alone and clipboard history stays off. Existing settings files count as done.
    bool welcomeDone = true;
    std::wstring lastVersion;            // the version that last ran: a newer one offers "What's new" once
    bool trayIcon = true;                // Icon in the notification area: open, pause shortcuts, settings, feedback, quit

    // Game controller (an Xbox-style / XInput pad): "ask" shows a card when one connects, "on" takes control at
    // once, "off" leaves controllers alone. Hold View + Menu to take or hand back control.
    std::wstring controllerMode = L"ask";
    bool controllerGameAside = true;      // step aside while a game is in front (games read the pad too)
    std::vector<std::wstring> controllerNeverApps;  // programs (exe names) the controller never controls
    int controllerPointerSpeed = 6;       // 1-10
    int controllerAccel = 5;              // 1-10: how much more the pointer speeds up towards a full push
    int controllerScrollSpeed = 4;        // 1-10
    int controllerDeadzone = 18;          // % of stick travel ignored around the centre (5-40), when not automatic
    bool controllerDeadzoneAuto = true;   // measure the resting sticks and set the dead zone just above their drift
    bool controllerKinetic = true;        // a flicked right stick keeps scrolling and slows down
    int controllerHoldMs = 450;           // a press this long counts as a hold (250-1000)
    int controllerHintMs = 300;           // show what the buttons do after holding a layer this long (0 = never)
    bool controllerRumble = true;
    bool controllerDpadLockout = true;    // a D-pad direction held makes the pad ignore diagonals
    std::wstring controllerPaddleLeft;    // what the back paddles send, as button ids ("l3", "l3+r3+a"); empty = not set up
    std::wstring controllerPaddleRight;
    std::string controllerMacrosJson = "[]";
    std::wstring controllerBigScreen = L"auto";
    std::string controllerProfilesJson = "[]";
    int controllerHaptics = 2;                    // vibration: 0 off, 1 low, 2 normal, 3 strong
    std::string controllerStatsJson = "{}";       // how often each layer was used (counts only): hints wait longer as you learn
    bool controllerPracticeDone = false;          // the one-minute practice ran (or was skipped)
    std::vector<std::wstring> controllerAlwaysApps;   // programs never treated as games (the user said so)
    int controllerWheelSlices = 8;                // slices on the controller's wheel (4-12)
    bool controllerFullMap = false;               // the full intent map (Go / Edit / Control / Paddle layers); off = the basic map
    bool controllerVideoRemote = false;           // a full-screen video turns the buttons into a remote (A plays, triggers seek)
    bool controllerSlideClicker = false;          // a PowerPoint slide show turns the buttons into a clicker
    std::wstring controllerWheelButton = L"view"; // what opens the wheel: "view", "r3", "p1", "p2", "lbrb"
    bool controllerWheelPickA = false;            // pick a slice with A (true) or by letting go of the wheel button
    bool controllerHintsAlways = true;            // the layer card shows after the delay even while other buttons are held
    // The wheel for keyboard and mouse: hold the shortcut, move the mouse (or arrows) to a slice, let go to run it
    bool desktopWheelEnabled = true;
    std::wstring desktopWheelKeys = L"ctrl+alt+space";   // the chord held to show it (Actions chord syntax)
    int desktopWheelSlices = 8;
    std::vector<std::wstring> desktopWheel;           // action ids, slice 0 at the top, clockwise; empty = defaults
    int controllerIdleMinutes = 10;               // hand control back after this long untouched (0 = never)    // custom app profiles (made by Wincast's AI): see Pad::ParseCustomProfiles   // "auto" (a TV-sized monitor), "on", "off": bigger overlay, pointer ring   // [{"id":"m1","name":"...","steps":[{"keys":"ctrl+s"},{"wait":200},...]}]         // a short buzz when control changes
    std::string controllerBindingsJson = "{}";  // only the user's changes to the button map (see PadProfiles.h)

    std::vector<std::wstring> indexFolders; // Empty = Desktop, Downloads, Documents, Pictures, Music, Videos
    int indexDepth = 3;

    std::vector<HotkeyBinding> hotkeys;

    // ---- Settings declared in SettingsSchema.cpp (loaded, saved, reset and listed from one table) ----
    // Appearance
    std::wstring darkTheme = L"graphite-dark";     // the theme used while Wincast is dark (Themes::All ids)
    std::wstring lightTheme = L"graphite-light";
    std::wstring accentColor = L"auto";            // auto / windows / theme / blue / violet / ... / #RRGGBB
    std::wstring interfaceSize = L"medium";        // small / medium / large / larger: everything scales together
    std::wstring reduceMotion = L"system";         // system / on / off
    // Christmas (Themes::ApplyChristmasSeason turns it on for the season for people still on Graphite)
    bool christmasTheme = false;                   // Evergreen while dark, Snowfall while light; the picks above come back when off
    bool snow = true;                              // flakes fall and settle (only over a Christmas theme)
    std::wstring snowAmount = L"medium";           // light / medium / heavy
    bool fairyLights = true;                       // twinkling lights along the top of the window
    std::wstring afterChristmas = L"switch";       // switch (back on 7 January) / keep
    int christmasOffered = 0;                      // the last season (its December's year) the theme was offered
    int christmasEnded = 0;                        // the last season switched back after 6 January
    // Opening Wincast
    std::wstring openOnScreen = L"active";         // active (the app you were in) / mouse / primary
    int freshAfterSeconds = 0;                     // reopening within this keeps the last search; 0 = always fresh, -1 = never
    std::wstring escapeBehavior = L"clear";        // clear (clear the search first) / close
    // Search
    bool searchApps = true, searchFiles = true, searchCalculator = true, searchCurrency = true;
    bool searchSettingsPages = true, searchSystemCommands = true;
    bool searchEmoji = true;                       // "emoji heart", ":fire", "symbol arrow"
    // Hyper key: Caps Lock held acts as several modifiers at once, so "Hyper+K" shortcuts can't clash with apps
    std::wstring hyperKey = L"off";                // off / all (Ctrl+Alt+Shift+Win) / meh (Ctrl+Alt+Shift)
    std::wstring hyperTap = L"caps_lock";          // Caps Lock pressed alone: caps_lock (toggles it as before) / escape / none
    bool filesFirst = false;                      // files before apps in the results
    std::vector<std::wstring> fallbackActions = { L"web", L"ai" };   // offered when nothing matches, in order
    bool searchHistory = true;                     // Up arrow in an empty box brings back recent searches
    std::vector<std::wstring> indexExcludes = { L"node_modules", L".git", L"*.tmp" };
    int calcDecimals = -1;                         // -1 = automatic
    std::wstring homeCurrency;                     // empty = from the Windows region
    // Shortcuts
    struct Alias { std::wstring alias, target; };
    std::vector<Alias> aliases;                    // typing the alias puts the target first ("ps" -> Photoshop)
    // Clipboard
    int clipboardKeepDays = 0;                     // 0 = until removed
    int clipboardMaxItems = 300;
    std::vector<std::wstring> clipboardIgnoreApps; // exe names whose copies are never recorded
    // Snippets
    std::wstring snippetExpand = L"immediately";   // immediately / space (after a space or punctuation)
    // Writing tools
    std::wstring writingEnter = L"replace";        // replace (the selection) / copy
    // Window snapping
    int snapGap = 0;                               // pixels between snapped windows
    int snapEdgeGap = 0;                           // pixels from the screen edge
    bool snapCycle = false;                        // the same half again: 1/2 -> 2/3 -> 1/3
    // Screen text
    std::wstring ocrAfter = L"show";               // show / copy / ai
    // AI
    std::wstring aiAboutMe;                        // always told to the AI
    bool aiMemory = false;                         // the AI may remember things you ask it to
    std::wstring aiAnswerLength = L"normal";       // short / normal / detailed
    std::wstring aiCreativity = L"balanced";       // precise / balanced / creative
    int aiChatRetentionDays = 0;                   // 0 = keep saved chats until deleted
    int aiFreshChatMinutes = 0;                    // reopening /ai after this long starts a new chat; 0 = never
    std::wstring chatTextSize = L"medium";         // small / medium / large
    std::vector<std::wstring> aiAlwaysAllow;       // tools that never ask first (still bound by the hard rules)
    std::vector<std::wstring> aiBlocked;           // apps (exe) and sites (domain) the AI never touches
    std::wstring aiStepDetail = L"detailed";       // detailed / summary
    bool aiNotifyDone = true;                      // a notification when a task finishes while Wincast is hidden
    bool aiBackground = true;                      // clicks and filled-in boxes go into apps behind the user's windows (UI Automation)
    bool aiProgressCard = true;                    // the task card in the corner while the AI works with Wincast hidden
    bool aiWeb = true;                             // the AI may search the web and read pages (look_up, read_page)
    bool aiPlanner = true;                         // the helper AI writes a short plan for longer tasks first (needs a helper AI apart from the chat's)
    std::wstring aiHelper;                         // the helper AI (planner, controller layouts): "" = the chat's own AI; "provider" or "provider:model"
    bool geminiNative = true;                      // talk to Gemini through its own API instead of its OpenAI-compatible one
    std::wstring geminiThinking = L"low";          // Gemini's thinking level: low / medium / high, or auto (the model's own default)
};

} // namespace Wincast
