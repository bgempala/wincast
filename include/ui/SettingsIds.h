#pragma once

// Shared by the Settings controller's source files (SettingsController.cpp, SettingsPages.cpp): which setting each row
// edits, the sidebar's pages, and small helpers to make rows. Not part of the public interface.

#include "ui/Renderer.h"
#include <string>
#include <string_view>
#include <vector>

namespace Wincast::UI::SettingsIds {

enum RowId {
    // General
    kTheme = 1, kActivation, kWidth, kHeight, kSnapKeys, kGpuRender, kWritingKey, kGameMode, kFolderJumpKey, kSnippets, kOcrKey, kGlass,
    // Search
    kMaxResults = 20, kDepth, kEverything, kDefaultEngine, kRebuild, kForget, kWinSearch,
    // AI
    kAiActions = 40, kAiConfirm, kModel, kGpu, kThink, kAutoStart, kEndpoint, kRefreshModels, kNumCtx, kKeepAlive, kShellMenu,
    kSaveChats, kClearChats, kCommandLine,
    kProvider = 140, kApiKey, kForgetKey, kCloudModel, kCloudModelText, kCloudBaseUrl, kFetchModels, kAiFolders, kUndoFiles, kClaudeCode,
    kClipboard, kMcpCopy, kMcpImport, kMcpAdd, kMcpRefresh, kProjectAdd, kProjectExplorer, kProjectMode,
    kProjectBase = 600,   // one row per project folder (up to 50)
    kMcpBase = 500,   // one row per connector (up to 100)
    // About
    kOpenConfig = 60, kOpenData, kReload, kSendFeedback, kWebsite, kPrivacy, kLicenses, kOpenLogs, kTrayIcon,
    // Controller
    kPadMode = 200, kPadGameAside, kPadNever, kPadPointer, kPadAccel, kPadScroll, kPadDeadzone, kPadHold, kPadHints, kPadRumble,
    kPadWake, kPadProfile, kPadLayer, kPadReset, kPadDpadLockout, kPadDeadzoneAuto, kPadKinetic, kPadBigScreen, kPadProfileDelete, kPadMakeLayout, kPadHaptics, kPadPractice, kPadIdle, kPadAlways,
    kPadStarter, kPadVibeTest, kPadHintsAlways, kPadWheelButton, kPadWheelPick,   // 224-228 (kWheelFor is 230)
    kPadBindBase = 300,   // one row per button binding (up to 60)
    kPadWedgeBase = 380,  // the wheel's slices (up to 12)
    // Wheel tab
    kWheelFor = 230, kWheelEnabled, kWheelKeys, kWheelSlices, kWheelCopy, kWheelReset,
    kWheelSliceBase = 240,   // one row per slice (up to 12)
    // First-run welcome
    kWelcomeKey = 400, kWelcomeOllama, kWelcomeStartup, kWelcomeNext,
    // Controller: paddles and macros
    kPadPaddleLeft = 410, kPadPaddleRight, kPadMacroNew,
    kPadMacroBase = 420,  // one row per macro (up to 30)
    kMacName = 460, kMacAddKeys, kMacAddText, kMacWaitLen, kMacAddWait, kMacAddAction, kMacSave, kMacDelete, kMacCancel,
    kMacStepBase = 600,   // one row per step (up to 40)
    kLayoutRowBase = 700, // the AI layout preview: one row per proposal (up to 24)
    kLayoutSave = 760, kLayoutCancel,
    kPickKeys = 770,      // the action picker: record a key combination
    kPickApp, kPickOpen, kPickAsk, kPickSearch, kPickSkill, kPickSnap,   // ...open an app / a link, ask the AI, search, a skill, move the window
    kPickBase = 800,      // ...and one row per action (up to 190; stays below kHotkeyBase)
    // Shortcut editor
    kEdType = 80, kEdCapture, kEdSave, kEdDelete, kEdCancel,
    // Hotkey list
    kAddHotkey = 99, kHotkeyBase = 1000,   // one row per shortcut (up to 999)

    // ---- Rows made from the settings table (SettingsSchema): kSchemaBase + the setting's position in Schema::All()
    kSchemaBase = 5000,
    kSearchBase = 6000,       // Settings search: one row per result (up to 200)
    kAiLinkBase = 6300,       // AI overview: one row per section (up to 20)
    kAliasBase = 6400,        // Shortcuts > Aliases: one row per alias (up to 200)
    kSnippetBase = 6700,      // Snippets: one row per snippet (up to 200)
    kWritingCmdBase = 7000,   // Writing tools: one row per command of yours (up to 100)
    kWebEngineBase = 7200,    // Search > Web prefixes: one row per prefix (up to 100)
    // single rows of the newer pages
    kThemesFolder = 7400, kResetPage, kClearClipboard, kClipKey, kAliasAdd, kSnippetAdd, kWritingCmdAdd, kWebEngineAdd, kAiSettingsLink,
    kOcrLanguage, kFallbacks, kIndexExcludes, kClipIgnore, kAiAboutMe, kAiAlwaysAllow, kAiBlocked, kClearHistory, kHealth, kUpdates,
    kWhatsNew, kExport, kImport, kOpenMemory, kAiQuota, kTour,
    // Controller > Apps (0.9.1)
    kPadAddApp = 7450, kPadSuggested, kPadVideoRemote, kPadSlideClicker,
    kPickExtraBase = 7600,    // the action picker's app shortcuts / apps to add: one row per entry (up to 300)
    // AI > Permissions (0.9.4): the remembered OKs
    kGrantForgetAll = 7900,
    kGrantBase = 7910,        // one row per remembered OK (up to 200)
};

// The sidebar: pages in order, with the group label drawn above a page ("" = none)
const wchar_t* const kTabNames[] = { L"General", L"Appearance", L"Search", L"Shortcuts",
                                     L"AI", L"Clipboard", L"Snippets", L"Writing tools", L"Windows", L"Screen text", L"Controller", L"Wheel",
                                     L"About" };
const wchar_t* const kTabGroups[] = { L"", L"", L"", L"", L"Features", L"", L"", L"", L"", L"", L"", L"", L"Wincast" };
constexpr int kTabCount = 13;
constexpr int kTabGeneral = 0;
constexpr int kTabAppearance = 1;
constexpr int kTabSearch = 2;
constexpr int kTabHotkeys = 3;
constexpr int kTabAi = 4;
constexpr int kTabClipboard = 5;
constexpr int kTabSnippets = 6;
constexpr int kTabWriting = 7;
constexpr int kTabWindows = 8;
constexpr int kTabScreen = 9;
constexpr int kTabController = 10;
constexpr int kTabWheel = 11;
constexpr int kTabAbout = 12;

// The page each settings-table key belongs to (Schema::Setting::page) -> its tab
inline int TabOfPage(const std::wstring& page) {
    if (page == L"general") return kTabGeneral;
    if (page == L"appearance") return kTabAppearance;
    if (page == L"search") return kTabSearch;
    if (page == L"shortcuts") return kTabHotkeys;
    if (page == L"ai") return kTabAi;
    if (page == L"clipboard") return kTabClipboard;
    if (page == L"snippets") return kTabSnippets;
    if (page == L"writing") return kTabWriting;
    if (page == L"windows") return kTabWindows;
    if (page == L"screen") return kTabScreen;
    return -1;
}
inline const wchar_t* PageOfTab(int tab) {
    switch (tab) {
        case kTabGeneral: return L"general";
        case kTabAppearance: return L"appearance";
        case kTabSearch: return L"search";
        case kTabHotkeys: return L"shortcuts";
        case kTabAi: return L"ai";
        case kTabClipboard: return L"clipboard";
        case kTabSnippets: return L"snippets";
        case kTabWriting: return L"writing";
        case kTabWindows: return L"windows";
        case kTabScreen: return L"screen";
        default: return L"";
    }
}

inline SettingsRow Row(RowKind kind, int id, std::wstring label, std::wstring value = L"", std::wstring hint = L"") {
    SettingsRow r;
    r.kind = kind;
    r.id = id;
    r.label = std::move(label);
    r.value = std::move(value);
    r.hint = std::move(hint);
    return r;
}

inline SettingsRow ToggleRow(int id, std::wstring label, bool on, std::wstring hint = L"", bool enabled = true) {
    SettingsRow r = Row(RowKind::Toggle, id, std::move(label), L"", std::move(hint));
    r.on = on;
    r.enabled = enabled;
    return r;
}

// A page's top: its icon, name and what it does; `toggleId` != 0 puts the feature's on / off switch there
inline SettingsRow HeroRow(wchar_t glyph, std::wstring title, std::wstring text, int toggleId = 0, bool on = false) {
    SettingsRow r = Row(RowKind::Hero, toggleId, std::move(title), L"", std::move(text));
    r.glyph = glyph;
    r.on = on;
    return r;
}

// An empty list: a soft card with an icon, what the list is for and how to add the first one
inline SettingsRow EmptyRow(wchar_t glyph, std::wstring title, std::wstring text) {
    SettingsRow r = Row(RowKind::Empty, 0, std::move(title), L"", std::move(text));
    r.glyph = glyph;
    return r;
}

// A section heading; `addId` != 0 draws "+ Add" on its right that clicks like that row
inline SettingsRow HeaderRow(std::wstring label, int addId = 0) {
    SettingsRow r = Row(RowKind::Header, addId, std::move(label));
    return r;
}

// Rows grouped in a card without a heading above them
inline SettingsRow CardBreak() { return Row(RowKind::Header, 0, L""); }

} // namespace Wincast::UI::SettingsIds

namespace Wincast::UI {
// The AI page's sections (SettingsPages.cpp)
const wchar_t* AiSectionTitle(int section);
int AiSectionCount();
int AiSectionOfHeader(const std::wstring& header);
// A row for a setting of the settings table (SettingsSchema), by its config.json key
SettingsRow SchemaRowFor(std::string_view key);
// One AI: a page whose feature uses the AI (Writing tools, Screen text, Controller) shows which one and links to
// Settings > AI instead of keeping AI settings of its own. `helper`: the feature runs on the helper AI.
SettingsRow AiLinkRow(const std::wstring& hint, bool helper = false);
// About > Health: what isn't working, in words ("" none)
std::vector<std::wstring> SettingsHealthProblems();
} // namespace Wincast::UI
