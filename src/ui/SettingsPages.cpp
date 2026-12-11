// Settings: the feature pages (Appearance, Clipboard, Snippets, Writing tools, Windows, Screen text), the AI overview
// and its sections, rows made from the settings table, Settings search, and About's health check and settings files.
// The older pages and the input handling are in SettingsController.cpp.

#include "ui/SettingsController.h"
#include "ui/SettingsIds.h"
#include "ui/Themes.h"
#include "SettingsSchema.h"
#include "Config.h"
#include "Version.h"
#include "engine/ChatStore.h"
#include "engine/ClipboardHistory.h"
#include "engine/CloudAi.h"
#include "engine/McpClient.h"
#include "engine/OllamaClient.h"
#include "engine/Permissions.h"
#include "engine/SearchHistory.h"
#include "engine/SecretStore.h"
#include "engine/ShellIntegration.h"
#include "engine/Snippets.h"
#include "engine/Skills.h"
#include "hotkey/HotkeyManager.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace Wincast::UI {

using namespace SettingsIds;

namespace {

constexpr wchar_t kGlyphSparkle = 0xF4A5;
constexpr wchar_t kGlyphPaste = 0xE77F;
constexpr wchar_t kGlyphCode = 0xE943;
constexpr wchar_t kGlyphPen = 0xE70F;
constexpr wchar_t kGlyphWindow = 0xE737;
constexpr wchar_t kGlyphSelect = 0xE8B3;
constexpr wchar_t kGlyphSearch = 0xE721;
constexpr wchar_t kGlyphKeyboard = 0xE765;
constexpr wchar_t kGlyphColor = 0xE790;

const wchar_t* const kClipPresets[] = { L"Ctrl+Alt+V", L"Alt+Shift+V", L"Ctrl+Alt+H", L"" };

// The AI page's sections: each opens with the rows under these headings of BuildAiAll()
struct AiSection { const wchar_t* title; wchar_t glyph; const wchar_t* about; std::vector<std::wstring> headers; };
const std::vector<AiSection>& AiSections() {
    static const std::vector<AiSection> s = {
        { L"Provider and model", 0xE774, L"Which AI answers: on this PC or a cloud provider", { L"Provider", L"Model", L"Ollama" } },
        { L"What it may do", 0xE72E, L"Using your PC, when it asks first, apps and sites it never touches", { L"Assistant", L"Safety", L"Command line" } },
        { L"Speed", 0xEC4A, L"How much it plans and thinks before it acts", { L"Speed" } },
        { L"Connectors", 0xE71B, L"Other apps' tools the AI can use (MCP servers)", { L"Connectors" } },
        { L"Projects", 0xE8B7, L"Folders it works in like a developer", { L"Projects" } },
        { L"Personal", 0xE77B, L"What it knows about you, and how it answers", { L"About you", L"Answers" } },
        { L"Chats", 0xE8BD, L"Saving, cleaning up and the chat's text size", { L"Chats" } },
        { L"Files", 0xE8A5, L"File Explorer's right-click menu", { L"Files" } },
        { L"Permissions", 0xE8D7, L"What you said it may do again without asking", { L"Permissions" } },
    };
    return s;
}

int SchemaIndex(std::string_view key) {
    const auto& all = Schema::All();
    for (size_t i = 0; i < all.size(); ++i) if (all[i].key == key) return static_cast<int>(i);
    return -1;
}

const Schema::Setting* SchemaOf(int rowId) {
    const auto& all = Schema::All();
    if (rowId < kSchemaBase || rowId >= kSchemaBase + static_cast<int>(all.size())) return nullptr;
    return &all[static_cast<size_t>(rowId - kSchemaBase)];
}

SettingsController::Change ChangeFor(Schema::Apply a) {
    switch (a) {
        case Schema::Apply::Theme: return SettingsController::Change::Theme;
        case Schema::Apply::Activation: return SettingsController::Change::Activation;
        case Schema::Apply::Hotkeys: return SettingsController::Change::Hotkeys;
        case Schema::Apply::Layout: return SettingsController::Change::Layout;
        case Schema::Apply::Rendering: return SettingsController::Change::Rendering;
        default: return SettingsController::Change::Other;
    }
}

// A row for a setting of the table: its kind, value and help come from there
SettingsRow SchemaRow(std::string_view key) {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    const int i = SchemaIndex(key);
    if (i < 0) return Row(RowKind::Note, 0, L"Missing setting: " + Util::ToWide(std::string(key)));
    const Schema::Setting& s = Schema::All()[static_cast<size_t>(i)];
    SettingsRow r;
    r.id = kSchemaBase + i;
    r.label = s.label;
    r.hint = s.hint;
    switch (s.kind) {
        case Schema::Kind::Toggle:
            r.kind = RowKind::Toggle;
            r.on = Schema::IsOn(s, cfg);
            break;
        case Schema::Kind::Choice:
            r.kind = RowKind::Choice;
            r.value = Schema::ValueText(s, cfg);
            if (s.segmented) {
                for (const auto& o : Schema::OptionsOf(s)) r.options.push_back(o.label);
                r.optionIndex = std::max(0, Schema::IndexOf(s, cfg));
            }
            r.resettable = !Schema::IsDefault(s, cfg);
            break;
        case Schema::Kind::Number:
            r.kind = RowKind::Number;
            r.value = Schema::ValueText(s, cfg);
            r.resettable = !Schema::IsDefault(s, cfg);
            break;
    }
    return r;
}

// The feature switches shown in a page's hero: never turned on by "Reset this page"
bool IsFeatureSwitch(const std::string& key) {
    return key == "clipboard_history" || key == "snippets_enabled" || key == "enable_window_hotkeys" || key == "ai_save_chats";
}

uint32_t Hex(const D2D1_COLOR_F& c) {
    auto b = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return (b(c.r) << 16) | (b(c.g) << 8) | b(c.b);
}

std::vector<uint32_t> ThemeSwatches(const std::wstring& id, const std::wstring& accent, bool dark) {
    const ThemeColors t = Themes::Build(id, accent, nullptr, dark);
    return { Hex(t.windowBg), Hex(t.panelBg), Hex(t.text), Hex(t.accent) };
}

std::wstring Join(const std::vector<std::wstring>& items, const wchar_t* sep = L", ") {
    std::wstring s;
    for (const auto& i : items) s += (s.empty() ? L"" : sep) + i;
    return s;
}

std::vector<std::wstring> SplitList(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::wstring cur;
    auto flush = [&]() {
        std::wstring t = Util::TrimW(cur);
        cur.clear();
        if (t.empty() || Util::ToLowerW(t) == L"none") return;
        if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
    };
    for (wchar_t c : text) {
        if (c == L',' || c == L';' || c == L'\n') flush();
        else cur += c;
    }
    flush();
    return out;
}

std::wstring Plural(size_t n, const wchar_t* one, const wchar_t* many) { return std::to_wstring(n) + L" " + (n == 1 ? one : many); }

// The OCR languages to offer: automatic, then the languages in the Windows profile (OCR reads those)
std::vector<std::wstring> OcrLanguages() {
    std::vector<std::wstring> out = { L"" };
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        wchar_t buf[2048] = {};
        DWORD size = sizeof(buf) - sizeof(wchar_t), type = 0;
        if (RegQueryValueExW(key, L"Languages", nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS && type == REG_MULTI_SZ) {
            for (const wchar_t* p = buf; *p && out.size() < 12; p += wcslen(p) + 1) out.push_back(p);
        }
        RegCloseKey(key);
    }
    if (out.size() == 1) out.push_back(L"en-US");
    return out;
}

std::wstring LanguageName(const std::wstring& tag) {
    if (tag.empty()) return L"Automatic";
    wchar_t name[128] = {};
    if (GetLocaleInfoEx(tag.c_str(), LOCALE_SLOCALIZEDDISPLAYNAME, name, 128) > 0) return name;
    return tag;
}

bool KnownFolderPath(REFKNOWNFOLDERID id, std::wstring& out) {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &p)) || !p) return false;
    out = p;
    CoTaskMemFree(p);
    return true;
}

} // namespace

SettingsRow SchemaRowFor(std::string_view key) { return SchemaRow(key); }

namespace {
std::wstring ProviderAndModel(const AppConfig& cfg) {
    const std::wstring model = cfg.aiProvider == L"ollama" ? (cfg.ollamaModel.empty() ? std::wstring() : Engine::OllamaClient::DisplayName(cfg.ollamaModel))
                                                           : cfg.cloudModel;
    std::wstring value = Engine::CloudAi::DisplayName(cfg.aiProvider) + (model.empty() ? L"" : L" · " + model);
    if (value.size() > 34) value = value.substr(0, 33) + L"…";
    return value;
}
} // namespace

SettingsRow AiLinkRow(const std::wstring& hint, bool helper) {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    std::wstring value = helper ? Engine::OllamaClient::HelperName() : ProviderAndModel(cfg);
    if (value.size() > 34) value = value.substr(0, 33) + L"…";
    SettingsRow r = Row(RowKind::Link, kAiSettingsLink, helper ? L"Helper AI" : L"AI", value, hint);
    r.glyph = 0xE774;
    return r;
}

const wchar_t* AiSectionTitle(int section) {
    const auto& s = AiSections();
    return section >= 0 && section < static_cast<int>(s.size()) ? s[static_cast<size_t>(section)].title : L"";
}
int AiSectionCount() { return static_cast<int>(AiSections().size()); }

// The AI section that holds rows under `header` (-1: none)
int AiSectionOfHeader(const std::wstring& header) {
    const auto& s = AiSections();
    for (size_t i = 0; i < s.size(); ++i)
        for (const auto& h : s[i].headers) if (h == header) return static_cast<int>(i);
    return -1;
}

// ---- Pages ------------------------------------------------------------------------------------

std::vector<SettingsRow> SettingsController::ResetPageRows() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    int changed = 0;
    for (const Schema::Setting* s : Schema::OnPage(PageOfTab(m_tab)))
        if (!IsFeatureSwitch(s->key) && !Schema::IsDefault(*s, cfg)) ++changed;
    std::vector<SettingsRow> rows;
    rows.push_back(CardBreak());
    const bool confirming = changed > 0 && GetTickCount64() < m_resetPageUntil;
    SettingsRow r = Row(RowKind::Button, kResetPage, L"Reset this page", L"Reset",
                        confirming ? L"Press Enter again to put " + Plural(static_cast<size_t>(changed), L"setting", L"settings") + L" back as Wincast came"
                        : changed == 0 ? std::wstring(L"Everything here is as Wincast came")
                                       : Plural(static_cast<size_t>(changed), L"setting differs", L"settings differ") + L" from how Wincast came. Lists you made stay");
    r.tone = confirming ? 3 : 0;
    r.enabled = changed > 0;
    rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAppearance() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    // Christmas: first on the page during the season (it may have been turned on for you), after "Look" otherwise
    auto christmas = [&] {
        rows.push_back(HeaderRow(L"Christmas"));
        rows.push_back(SchemaRow("christmas_theme"));
        for (const char* key : { "snow", "snow_amount", "fairy_lights", "after_christmas" }) {
            SettingsRow r = SchemaRow(key);
            if (!cfg.christmasTheme) {
                r.enabled = false;
                r.hint = L"Comes with the Christmas theme";
            } else if (std::string_view(key) == "snow_amount" && !cfg.snow) {
                r.enabled = false;
            }
            rows.push_back(std::move(r));
        }
    };
    SYSTEMTIME today{};
    GetLocalTime(&today);
    const bool season = Themes::InChristmasSeason(today.wYear, today.wMonth, today.wDay);
    if (season) christmas();
    rows.push_back(HeaderRow(L"Theme"));
    rows.push_back(SchemaRow("theme"));
    for (bool dark : { true, false }) {
        SettingsRow r = SchemaRow(dark ? "dark_theme" : "light_theme");
        const std::wstring& id = dark ? cfg.darkTheme : cfg.lightTheme;
        r.swatches = ThemeSwatches(id, cfg.accentColor, dark);
        if (const Themes::Info* info = Themes::Find(id)) r.hint = info->description + (dark ? L" · used while Wincast is dark" : L" · used while Wincast is light");
        else { r.hint = L"Not found (the file was removed?): Graphite is used instead"; r.tone = 2; }
        if (cfg.christmasTheme) r.hint = L"Comes back when the Christmas theme is off. Picking one here turns Christmas off";
        rows.push_back(std::move(r));
    }
    {
        SettingsRow r = SchemaRow("accent_color");
        const bool darkNow = !Themes::LightNow(cfg.theme);
        r.swatches = { ThemeSwatches(Themes::ActiveId(cfg, !darkNow), cfg.accentColor, darkNow).back() };
        rows.push_back(std::move(r));
    }
    rows.push_back(Row(RowKind::Button, kThemesFolder, L"Your own themes", L"Open folder",
                       L"Copy a theme into a .json file in this folder and it joins the lists above. README.txt there shows how"));

    rows.push_back(HeaderRow(L"Look"));
    rows.push_back(SchemaRow("interface_size"));
    rows.push_back(SchemaRow("reduce_motion"));
    {
        SettingsRow glass = SchemaRow("glass_background");
        const bool lightNow = Themes::LightNow(cfg.theme);
        const ThemeColors now = Themes::Build(Themes::ActiveId(cfg, lightNow), cfg.accentColor, nullptr, !lightNow);
        if (now.solid) { glass.enabled = false; glass.hint = L"This theme is always solid, for the clearest text"; }
        rows.push_back(std::move(glass));
    }
    rows.push_back(SchemaRow("gpu_rendering"));
    if (!season) christmas();

    rows.push_back(HeaderRow(L"Window"));
    rows.push_back(Row(RowKind::Number, kWidth, L"Window width", std::to_wstring(cfg.windowWidth)));
    rows.push_back(Row(RowKind::Number, kHeight, L"Largest window height", std::to_wstring(cfg.windowHeight), L"How tall the results list may grow"));
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildClipboard() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    const auto& status = Hotkey::HotkeyManager::Instance().ClipboardStatus();
    std::vector<SettingsRow> rows;
    SettingsRow hero = HeroRow(kGlyphPaste, L"Clipboard history",
                               L"Everything you copy, searchable: type “clip” or press " +
                                   (cfg.clipboardHotkey.empty() ? std::wstring(L"your shortcut") : cfg.clipboardHotkey) +
                                   L". Encrypted on this PC; password managers' copies are skipped",
                               kSchemaBase + SchemaIndex("clipboard_history"), cfg.clipboardHistory);
    if (!status.message.empty()) { hero.hint = status.message; hero.tone = status.registered ? 2 : 3; }
    rows.push_back(std::move(hero));
    const bool on = cfg.clipboardHistory;

    rows.push_back(HeaderRow(L"History"));
    {
        SettingsRow key = Row(RowKind::Choice, kClipKey, L"Shortcut", cfg.clipboardHotkey.empty() ? std::wstring(L"Off") : cfg.clipboardHotkey,
                              L"Opens the history from any app");
        key.resettable = cfg.clipboardHotkey != AppConfig{}.clipboardHotkey;
        key.enabled = on;
        rows.push_back(std::move(key));
    }
    for (const char* k : { "clipboard_keep_days", "clipboard_max_items" }) {
        SettingsRow r = SchemaRow(k);
        r.enabled = on;
        rows.push_back(std::move(r));
    }

    rows.push_back(HeaderRow(L"Privacy"));
    {
        SettingsRow ignore = Row(RowKind::Text, kClipIgnore, L"Never record copies from",
                                 cfg.clipboardIgnoreApps.empty() ? std::wstring(L"None") : Join(cfg.clipboardIgnoreApps),
                                 L"App names, separated by commas, e.g. keepass, banking. Password managers are skipped anyway");
        ignore.enabled = on;
        rows.push_back(std::move(ignore));
    }
    {
        const size_t count = Engine::ClipboardHistory::All().size();
        const bool confirming = count > 0 && GetTickCount64() < m_clearClipUntil;
        SettingsRow clear = Row(RowKind::Button, kClearClipboard, L"Clear clipboard history", L"Clear",
                                confirming ? L"Press Enter again to delete " + Plural(count, L"item", L"items") + L" (pinned ones stay)"
                                           : count == 0 ? std::wstring(L"Nothing kept yet") : Plural(count, L"item", L"items") + L" kept");
        clear.tone = confirming ? 3 : 0;
        clear.enabled = count > 0;
        rows.push_back(std::move(clear));
    }
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildSnippets() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    rows.push_back(HeroRow(kGlyphCode, L"Text snippets",
                           L"Type a keyword anywhere and it becomes your text. While on, Wincast watches for keywords: never stored, never in terminals or password boxes",
                           kSchemaBase + SchemaIndex("snippets_enabled"), cfg.snippetsEnabled));
    rows.push_back(HeaderRow(L"Expanding"));
    rows.push_back(SchemaRow("snippet_expand"));

    rows.push_back(HeaderRow(L"Your snippets", kSnippetAdd));
    if (cfg.snippets.empty())
        rows.push_back(EmptyRow(kGlyphCode, L"No snippets of your own yet",
                                L"Add a keyword and its text, like  :addr  12 Park Street. {date}, {time} and {clipboard} fill themselves in"));
    for (size_t i = 0; i < cfg.snippets.size() && i < 200; ++i) {
        const auto& sn = cfg.snippets[i];
        rows.push_back(Row(RowKind::Text, kSnippetBase + static_cast<int>(i), sn.trigger, Engine::ClipboardHistory::Preview(sn.text, 60),
                           L"Enter edits · Del removes"));
    }
    rows.push_back(Row(RowKind::Text, kSnippetAdd, L"Add a snippet", L"", L"The keyword, a space, then the text:  :sig Best regards"));

    rows.push_back(HeaderRow(L"Built in"));
    std::wstring builtIn;
    for (const auto& sn : Engine::Snippets::All()) {
        const bool mine = std::any_of(cfg.snippets.begin(), cfg.snippets.end(), [&](const SnippetConfig& c) { return c.trigger == sn.trigger; });
        if (!mine) builtIn += (builtIn.empty() ? L"" : L"   ") + sn.trigger;
    }
    rows.push_back(Row(RowKind::Note, 0, builtIn.empty() ? std::wstring(L"None") : builtIn, L"", L""));
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildWriting() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    const auto& status = Hotkey::HotkeyManager::Instance().WritingStatus();
    std::vector<SettingsRow> rows;
    rows.push_back(HeroRow(kGlyphPen, L"Rewrite text anywhere",
                           L"Select text in any app and press the shortcut: rewrite, fix, shorten, translate, or a command of your own"));
    rows.push_back(HeaderRow(L"Using it"));
    {
        SettingsRow key = Row(RowKind::Choice, kWritingKey, L"Shortcut", cfg.writingHotkey.empty() ? std::wstring(L"Off") : cfg.writingHotkey,
                              !status.message.empty() ? status.message : std::wstring(L"Off turns writing tools off"));
        if (!status.message.empty()) key.tone = status.registered ? 2 : 3;
        key.resettable = cfg.writingHotkey != AppConfig{}.writingHotkey;
        rows.push_back(std::move(key));
    }
    rows.push_back(SchemaRow("writing_enter"));
    rows.push_back(AiLinkRow(L"The same AI as the chat, with what it may do and your Personal settings. Change it in Settings › AI"));

    rows.push_back(HeaderRow(L"Your commands", kWritingCmdAdd));
    if (cfg.textCommands.empty())
        rows.push_back(EmptyRow(kGlyphPen, L"No commands of your own yet",
                                L"Add one with a name and what to do, like  Make it formal: rewrite this in a formal tone"));
    for (size_t i = 0; i < cfg.textCommands.size() && i < 100; ++i) {
        const auto& c = cfg.textCommands[i];
        rows.push_back(Row(RowKind::Text, kWritingCmdBase + static_cast<int>(i), c.name, Engine::ClipboardHistory::Preview(c.prompt, 60),
                           L"Enter edits · Del removes"));
    }
    rows.push_back(Row(RowKind::Text, kWritingCmdAdd, L"Add a command", L"", L"Its name, a colon, then what to do:  Emojify: add fitting emoji"));
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildWindows() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    rows.push_back(HeroRow(kGlyphWindow, L"Window snapping",
                           L"Alt+Win+arrows snap the window you're in; Alt+Win+C centres it. Layouts are in search too: type “left” or “thirds”",
                           kSchemaBase + SchemaIndex("enable_window_hotkeys"), cfg.enableWindowHotkeys));
    rows.push_back(HeaderRow(L"Snapping"));
    for (const char* k : { "snap_gap", "snap_edge_gap", "snap_cycle" }) rows.push_back(SchemaRow(k));
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildScreen() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    const auto& status = Hotkey::HotkeyManager::Instance().OcrStatus();
    std::vector<SettingsRow> rows;
    rows.push_back(HeroRow(kGlyphSelect, L"Read text on screen",
                           L"Press the shortcut and drag over anything: a picture, a video, an app. Then copy, translate or explain the text"));
    rows.push_back(HeaderRow(L"Using it"));
    {
        SettingsRow key = Row(RowKind::Choice, kOcrKey, L"Shortcut", cfg.ocrHotkey.empty() ? std::wstring(L"Off") : cfg.ocrHotkey,
                              !status.message.empty() ? status.message : std::wstring(L"Off turns it off"));
        if (!status.message.empty()) key.tone = status.registered ? 2 : 3;
        key.resettable = cfg.ocrHotkey != AppConfig{}.ocrHotkey;
        rows.push_back(std::move(key));
    }
    rows.push_back(SchemaRow("ocr_after"));
    rows.push_back(Row(RowKind::Choice, kOcrLanguage, L"Language", LanguageName(cfg.ocrLanguage),
                       L"Automatic reads the languages of your Windows profile. Add one in Windows Settings > Language to read it here"));
    rows.push_back(AiLinkRow(L"What you do with the text goes to the same AI as the chat. Change it in Settings › AI"));
    for (auto& r : ResetPageRows()) rows.push_back(std::move(r));
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAiOverview() {
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    std::vector<SettingsRow> rows;
    const std::wstring name = Engine::CloudAi::DisplayName(cfg.aiProvider);
    std::wstring status = cfg.aiProvider == L"ollama"      ? L"Runs on this PC with Ollama: private, free, no internet needed"
                          : cfg.aiProvider == L"claude_code" ? L"Your Claude Code app does the work, with Wincast's tools and safety rules"
                          : cfg.aiProvider == L"gemini"      ? L"Gemini's free tier may use what you send to improve Google's products, and people may read it. Keep private things out"
                                                             : L"Your messages, and what the AI reads on your PC, go to " + name;
    const int today = Engine::CloudAi::RequestsToday(cfg.aiProvider);
    if (cfg.aiProvider != L"ollama" && cfg.aiProvider != L"claude_code") {
        const int limit = Engine::CloudAi::FreeDailyLimit(cfg.aiProvider);
        if (limit > 0) status += L". About " + std::to_wstring(std::max(0, limit - today)) + L" of " + std::to_wstring(limit) + L" free requests left today";
        else if (today > 0) status += L". " + Plural(static_cast<size_t>(today), L"request", L"requests") + L" today";
    }
    SettingsRow hero = HeroRow(kGlyphSparkle, L"Using " + name, status);
    hero.tone = cfg.aiProvider == L"gemini" ? 2 : 0;
    rows.push_back(std::move(hero));
    rows.push_back(CardBreak());

    const auto& sections = AiSections();
    for (size_t i = 0; i < sections.size(); ++i) {
        std::wstring value;
        switch (i) {
            case 0: value = ProviderAndModel(cfg); break;
            case 1: value = !cfg.enableAiActions ? L"Answers only" : cfg.aiPermission == L"always" ? L"Asks every step" : L"Asks when it matters"; break;
            case 2: value = cfg.aiPlanner && !cfg.aiHelper.empty() ? L"Plans first" : L"Starts at once"; break;
            case 3: {
                size_t on = 0;
                for (const auto& s : Engine::McpClient::Servers()) on += s.enabled ? 1 : 0;
                value = on == 0 ? std::wstring(L"None") : std::to_wstring(on) + L" on";
                break;
            }
            case 4: value = cfg.aiProjects.empty() ? std::wstring(L"None") : Plural(cfg.aiProjects.size(), L"folder", L"folders"); break;
            case 5: value = cfg.aiMemory ? L"Memory on" : (cfg.aiAboutMe.empty() ? L"Not set" : L"About you set"); break;
            case 6: value = cfg.aiSaveChats ? Plural(static_cast<size_t>(Engine::ChatStore::Count()), L"saved", L"saved") : L"Not saved"; break;
            case 7: value = Util::IsPackaged() ? L"Coming soon" : Engine::ShellIntegration::IsInstalled(Util::GetExePath()) ? L"In the menu" : L"Off"; break;
            case 8: {   // Permissions (0.9.4)
                const size_t n = Engine::Permissions::All().size();
                value = n == 0 ? std::wstring(L"None remembered") : Plural(n, L"remembered", L"remembered");
                break;
            }
            default: break;
        }
        SettingsRow r = Row(RowKind::Link, kAiLinkBase + static_cast<int>(i), sections[i].title, value, sections[i].about);
        r.glyph = sections[i].glyph;
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<SettingsRow> SettingsController::BuildAi() {
    if (m_aiSub < 0 || m_aiSub >= AiSectionCount()) return BuildAiOverview();
    const auto& headers = AiSections()[static_cast<size_t>(m_aiSub)].headers;
    std::vector<SettingsRow> rows;
    bool take = false;
    for (auto& r : BuildAiAll()) {
        if (r.kind == RowKind::Header) take = std::find(headers.begin(), headers.end(), r.label) != headers.end();
        if (take) rows.push_back(std::move(r));
    }
    return rows;
}

// ---- Rows of these pages ----------------------------------------------------------------------

bool SettingsController::ActivateHub(const SettingsRow& row, int dir) {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();

    if (const Schema::Setting* s = SchemaOf(row.id)) {
        Schema::Step(*s, cfg, dir);
        // A theme picked for the other brightness would change nothing on screen (Aurora while Windows is light):
        // show it now by fixing Wincast to that brightness, and say how to follow Windows again
        if (s->key == "dark_theme" || s->key == "light_theme") {
            const bool pickedLight = s->key == "light_theme";
            // The Christmas theme covers both slots: a theme picked here wouldn't show until it's off
            if (cfg.christmasTheme) {
                cfg.christmasTheme = false;
                Toast(L"Christmas theme off, so your pick shows. Turn it back on under Christmas");
            }
            if (pickedLight != Themes::LightNow(cfg.theme)) {
                cfg.theme = pickedLight ? L"light" : L"dark";
                Toast(std::wstring(L"Mode set to ") + (pickedLight ? L"Light" : L"Dark") + L" so this theme shows. Mode: System follows Windows again");
            }
        }
        Commit(ChangeFor(s->apply));
        if (s->key == "interface_size") Toast(L"Interface size: " + Schema::ValueText(*s, cfg));
        return true;
    }
    if (row.id == kAiSettingsLink) {
        GoTo(kTabAi, 0);
        return true;
    }
    if (row.id >= kAiLinkBase && row.id < kAiLinkBase + 20) {
        m_aiSub = row.id - kAiLinkBase;
        m_selected = 0;
        m_scroll = 0.0f;
        m_rows = BuildRows();
        NormalizeSelection(1);
        return true;
    }
    auto cycle = [&](const auto& list, std::wstring& field) {
        const int n = static_cast<int>(std::size(list));
        int cur = -1;
        for (int i = 0; i < n; ++i) if (Util::ToLowerW(list[i]) == Util::ToLowerW(field)) cur = i;
        field = list[((cur < 0 ? 0 : cur + dir) % n + n) % n];
    };
    switch (row.id) {
        case kThemesFolder: {
            Themes::EnsureSample();
            ShellExecuteW(nullptr, L"open", Themes::Folder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            Toast(L"Your themes appear after you reopen Settings");
            return true;
        }
        case kResetPage: {
            if (GetTickCount64() >= m_resetPageUntil) {   // the first press only asks for a second one
                m_resetPageUntil = GetTickCount64() + 6000;
                m_rows = BuildRows();
                return true;
            }
            m_resetPageUntil = 0;
            int n = 0;
            for (const Schema::Setting* s : Schema::OnPage(PageOfTab(m_tab))) {
                if (IsFeatureSwitch(s->key) || Schema::IsDefault(*s, cfg)) continue;
                Schema::Reset(*s, cfg);
                ++n;
            }
            Commit(Change::Theme);
            if (m_services.changed) {
                m_services.changed(Change::Layout);
                m_services.changed(Change::Rendering);
                m_services.changed(Change::Activation);
            }
            Toast(Plural(static_cast<size_t>(n), L"setting", L"settings") + L" back as Wincast came");
            return true;
        }
        case kClipKey:
            cycle(kClipPresets, cfg.clipboardHotkey);
            Commit(Change::Activation);
            return true;
        case kClearClipboard: {
            if (GetTickCount64() >= m_clearClipUntil) {
                m_clearClipUntil = GetTickCount64() + 6000;
                m_rows = BuildRows();
                return true;
            }
            m_clearClipUntil = 0;
            const int n = Engine::ClipboardHistory::Clear();
            Toast(Plural(static_cast<size_t>(n), L"item", L"items") + L" deleted");
            RebuildRows();
            return true;
        }
        case kClipIgnore: BeginTextEdit(kClipIgnore, Join(cfg.clipboardIgnoreApps)); return true;
        case kFallbacks: BeginTextEdit(kFallbacks, Join(cfg.fallbackActions)); return true;
        case kIndexExcludes: BeginTextEdit(kIndexExcludes, Join(cfg.indexExcludes)); return true;
        case kAiAlwaysAllow: BeginTextEdit(kAiAlwaysAllow, Join(cfg.aiAlwaysAllow)); return true;
        case kAiBlocked: BeginTextEdit(kAiBlocked, Join(cfg.aiBlocked)); return true;
        case kAiAboutMe: BeginTextEdit(kAiAboutMe, cfg.aiAboutMe); return true;
        case kSnippetAdd: BeginTextEdit(kSnippetAdd, L""); return true;
        case kWritingCmdAdd: BeginTextEdit(kWritingCmdAdd, L""); return true;
        case kAliasAdd: BeginTextEdit(kAliasAdd, L""); return true;
        case kWebEngineAdd: BeginTextEdit(kWebEngineAdd, L""); return true;
        case kClearHistory: {
            const int n = Engine::SearchHistory::Clear();
            Toast(n == 0 ? std::wstring(L"No search history") : Plural(static_cast<size_t>(n), L"search", L"searches") + L" forgotten");
            RebuildRows();
            return true;
        }
        case kOpenMemory: {
            const std::wstring file = Util::GetDataDir() + L"\\memory.md";
            if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) { Toast(L"Nothing remembered yet"); return true; }
            ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return true;
        }
        case kOcrLanguage: {
            const auto langs = OcrLanguages();
            int cur = 0;
            for (size_t i = 0; i < langs.size(); ++i) if (Util::ToLowerW(langs[i]) == Util::ToLowerW(cfg.ocrLanguage)) cur = static_cast<int>(i);
            const int n = static_cast<int>(langs.size());
            cfg.ocrLanguage = langs[static_cast<size_t>(((cur + dir) % n + n) % n)];
            Commit(Change::Other);
            return true;
        }
        case kHealth: m_rows = BuildRows(); Toast(L"Checked again"); return true;
        case kUpdates:
            if (Util::IsPackaged()) ShellExecuteW(nullptr, L"open", L"ms-windows-store://downloadsandupdates", nullptr, nullptr, SW_SHOWNORMAL);
            else ShellExecuteW(nullptr, L"open", WINCAST_WEBSITE_URL L"#download", nullptr, nullptr, SW_SHOWNORMAL);
            return true;
        case kTour: OpenTour(); return true;
        case kWhatsNew:
            ShellExecuteW(nullptr, L"open", WINCAST_WEBSITE_URL L"changelog.html", nullptr, nullptr, SW_SHOWNORMAL);
            return true;
        case kExport: {
            std::wstring docs;
            if (!KnownFolderPath(FOLDERID_Documents, docs)) { Toast(L"Couldn't find your Documents folder"); return true; }
            SYSTEMTIME st{};
            GetLocalTime(&st);
            wchar_t date[32];
            swprintf_s(date, L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
            ConfigManager::Instance().Save();
            const std::wstring out = docs + L"\\Wincast settings " + date + L".json";
            if (CopyFileW(ConfigManager::Instance().GetConfigFilePath().c_str(), out.c_str(), FALSE)) {
                Toast(L"Saved to Documents: Wincast settings " + std::wstring(date) + L".json (API keys are never in it)");
                ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + out + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            } else {
                Toast(L"Couldn't save the file");
            }
            return true;
        }
        case kImport: {
            wchar_t file[MAX_PATH] = {};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = m_services.hwnd;
            ofn.lpstrFilter = L"Wincast settings (*.json)\0*.json\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&ofn)) return true;
            std::ifstream in(std::filesystem::path(file), std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            auto parsed = Util::JsonValue::parse(text);
            if (!parsed || !parsed->is_object() || !(parsed->contains("activation_key") || parsed->contains("theme") || parsed->contains("hotkeys"))) {
                Toast(L"That isn't a Wincast settings file");
                return true;
            }
            const std::wstring config = ConfigManager::Instance().GetConfigFilePath();
            CopyFileW(config.c_str(), (config + L".before-import").c_str(), FALSE);   // one step back, by hand
            if (!CopyFileW(file, config.c_str(), FALSE)) { Toast(L"Couldn't replace the settings file"); return true; }
            ConfigManager::Instance().Load();
            if (m_services.changed) {
                for (Change c : { Change::Theme, Change::Activation, Change::Layout, Change::Rendering, Change::Hotkeys }) m_services.changed(c);
            }
            m_rows = BuildRows();
            Toast(L"Settings imported (your old ones are in config.json.before-import)");
            return true;
        }
        default: break;
    }
    // AI > Permissions (0.9.4): revoke one remembered OK, or forget them all (a second press does it)
    if (row.id >= kGrantBase && row.id < kGrantBase + 200) {
        const auto grants = Engine::Permissions::All();
        // by its name as shown (the list may have changed order since it was drawn: a grant was just used)
        auto it = std::find_if(grants.begin(), grants.end(), [&](const Engine::Permissions::Grant& g) { return g.title == row.label; });
        if (it == grants.end() && static_cast<size_t>(row.id - kGrantBase) < grants.size()) it = grants.begin() + (row.id - kGrantBase);
        if (it != grants.end() && Engine::Permissions::Revoke(it->key)) Toast(L"Revoked. The AI asks again before this");
        RebuildRows();
        return true;
    }
    if (row.id == kGrantForgetAll) {
        if (Engine::Permissions::All().empty()) { Toast(L"Nothing remembered yet"); return true; }
        if (GetTickCount64() >= m_forgetGrantsUntil) {   // the first press only asks for a second one
            m_forgetGrantsUntil = GetTickCount64() + 6000;
            m_rows = BuildRows();
            return true;
        }
        m_forgetGrantsUntil = 0;
        const int n = Engine::Permissions::ForgetAll();
        Toast(Plural(static_cast<size_t>(n), L"permission", L"permissions") + L" forgotten. The AI asks as it did before");
        RebuildRows();
        return true;
    }
    // A list item: Enter edits it as one line
    if (row.id >= kSnippetBase && row.id < kSnippetBase + 200) {
        const size_t i = static_cast<size_t>(row.id - kSnippetBase);
        if (i < cfg.snippets.size()) BeginTextEdit(row.id, cfg.snippets[i].trigger + L" " + cfg.snippets[i].text);
        return true;
    }
    if (row.id >= kWritingCmdBase && row.id < kWritingCmdBase + 100) {
        const size_t i = static_cast<size_t>(row.id - kWritingCmdBase);
        if (i < cfg.textCommands.size()) BeginTextEdit(row.id, cfg.textCommands[i].name + L": " + cfg.textCommands[i].prompt);
        return true;
    }
    if (row.id >= kAliasBase && row.id < kAliasBase + 200) {
        const size_t i = static_cast<size_t>(row.id - kAliasBase);
        if (i < cfg.aliases.size()) BeginTextEdit(row.id, cfg.aliases[i].alias + L" " + cfg.aliases[i].target);
        return true;
    }
    if (row.id >= kWebEngineBase && row.id < kWebEngineBase + 100) {
        const auto& engines = ConfigManager::Instance().GetWebEngines();
        auto it = engines.begin();
        std::advance(it, std::min<size_t>(static_cast<size_t>(row.id - kWebEngineBase), engines.size()));
        if (it != engines.end()) BeginTextEdit(row.id, it->second.prefix + L" " + it->second.urlTemplate);
        return true;
    }
    return false;
}

bool SettingsController::CommitHubText(int id, const std::wstring& value, const std::wstring& raw) {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    auto firstWord = [](const std::wstring& v, std::wstring& head, std::wstring& rest) {
        const size_t sp = v.find_first_of(L" \t");
        head = Util::TrimW(v.substr(0, sp));
        rest = sp == std::wstring::npos ? std::wstring() : Util::TrimW(v.substr(sp + 1));
    };
    switch (id) {
        case kClipIgnore: {
            cfg.clipboardIgnoreApps.clear();
            for (auto a : SplitList(value)) {
                a = Util::ToLowerW(a);
                if (a.size() > 4 && a.compare(a.size() - 4, 4, L".exe") == 0) a.resize(a.size() - 4);
                if (!a.empty()) cfg.clipboardIgnoreApps.push_back(a);
            }
            Commit(Change::Other);
            return true;
        }
        case kFallbacks: {
            std::vector<std::wstring> picked;
            for (auto a : SplitList(Util::ToLowerW(value))) {
                if (a == L"web" || a == L"search the web") a = L"web";
                else if (a == L"ai" || a == L"ask ai" || a == L"ask the ai") a = L"ai";
                else if (a == L"files" || a == L"find files" || a == L"file") a = L"files";
                else { Toast(L"Unknown: " + a + L". Choose from web, ai, files"); continue; }
                if (std::find(picked.begin(), picked.end(), a) == picked.end()) picked.push_back(a);
            }
            cfg.fallbackActions = picked;
            Commit(Change::Other);
            return true;
        }
        case kIndexExcludes:
            cfg.indexExcludes = SplitList(value);
            Commit(Change::Other);
            Toast(L"Applies the next time the index is rebuilt");
            return true;
        case kAiAlwaysAllow: cfg.aiAlwaysAllow = SplitList(value); Commit(Change::Other); return true;
        case kAiBlocked: {
            cfg.aiBlocked.clear();
            for (auto a : SplitList(value)) cfg.aiBlocked.push_back(Util::ToLowerW(a));
            Commit(Change::Other);
            return true;
        }
        case kAiAboutMe: cfg.aiAboutMe = Util::TrimW(raw).substr(0, 2000); Commit(Change::Other); return true;
        default: break;
    }

    // Snippets: "keyword text"; editing a row to nothing removes it
    if (id == kSnippetAdd || (id >= kSnippetBase && id < kSnippetBase + 200)) {
        std::wstring trigger, text;
        firstWord(value, trigger, text);
        const bool adding = id == kSnippetAdd;
        const size_t index = adding ? cfg.snippets.size() : static_cast<size_t>(id - kSnippetBase);
        if (trigger.empty()) {
            if (!adding && index < cfg.snippets.size()) { cfg.snippets.erase(cfg.snippets.begin() + static_cast<std::ptrdiff_t>(index)); Commit(Change::Other); }
            return true;
        }
        if (text.empty()) { Toast(L"Add the text after the keyword:  " + trigger + L" your text"); return true; }
        if (trigger.size() < 2) { Toast(L"Use at least two characters, like :x"); return true; }
        for (size_t i = 0; i < cfg.snippets.size(); ++i)
            if (i != index && cfg.snippets[i].trigger == trigger) { Toast(trigger + L" is already a snippet"); return true; }
        if (adding) cfg.snippets.push_back({ trigger, text });
        else if (index < cfg.snippets.size()) cfg.snippets[index] = { trigger, text };
        Commit(Change::Other);
        if (adding) Toast(cfg.snippetsEnabled ? L"Added: type " + trigger + L" anywhere" : L"Added. Turn snippets on at the top to use it");
        return true;
    }
    // Writing commands: "Name: what to do"
    if (id == kWritingCmdAdd || (id >= kWritingCmdBase && id < kWritingCmdBase + 100)) {
        const bool adding = id == kWritingCmdAdd;
        const size_t index = adding ? cfg.textCommands.size() : static_cast<size_t>(id - kWritingCmdBase);
        if (value.empty()) {
            if (!adding && index < cfg.textCommands.size()) { cfg.textCommands.erase(cfg.textCommands.begin() + static_cast<std::ptrdiff_t>(index)); Commit(Change::Other); }
            return true;
        }
        const size_t colon = value.find(L':');
        if (colon == std::wstring::npos || colon == 0 || Util::TrimW(value.substr(colon + 1)).empty()) {
            Toast(L"Write it as  Name: what to do");
            return true;
        }
        TextCommandConfig c{ Util::TrimW(value.substr(0, colon)).substr(0, 40), Util::TrimW(value.substr(colon + 1)).substr(0, 1000) };
        if (adding) cfg.textCommands.push_back(c);
        else if (index < cfg.textCommands.size()) cfg.textCommands[index] = c;
        Commit(Change::Other);
        return true;
    }
    // Aliases: "alias what it finds"
    if (id == kAliasAdd || (id >= kAliasBase && id < kAliasBase + 200)) {
        std::wstring alias, target;
        firstWord(value, alias, target);
        alias = Util::ToLowerW(alias);
        const bool adding = id == kAliasAdd;
        const size_t index = adding ? cfg.aliases.size() : static_cast<size_t>(id - kAliasBase);
        if (alias.empty()) {
            if (!adding && index < cfg.aliases.size()) { cfg.aliases.erase(cfg.aliases.begin() + static_cast<std::ptrdiff_t>(index)); Commit(Change::Other); }
            return true;
        }
        if (target.empty()) { Toast(L"Add what it should find:  " + alias + L" photoshop"); return true; }
        for (size_t i = 0; i < cfg.aliases.size(); ++i)
            if (i != index && cfg.aliases[i].alias == alias) { Toast(alias + L" is already an alias"); return true; }
        if (adding) cfg.aliases.push_back({ alias, target });
        else if (index < cfg.aliases.size()) cfg.aliases[index] = { alias, target };
        Commit(Change::Other);
        if (adding) Toast(L"Type " + alias + L" in Wincast and " + target + L" comes first");
        return true;
    }
    // Web prefixes: "prefix https://...{query}..."
    if (id == kWebEngineAdd || (id >= kWebEngineBase && id < kWebEngineBase + 100)) {
        std::wstring prefix, url;
        firstWord(value, prefix, url);
        prefix = Util::ToLowerW(prefix);
        std::wstring old;
        if (id != kWebEngineAdd) {
            const auto& engines = ConfigManager::Instance().GetWebEngines();
            auto it = engines.begin();
            std::advance(it, std::min<size_t>(static_cast<size_t>(id - kWebEngineBase), engines.size()));
            if (it != engines.end()) old = it->first;
        }
        if (prefix.empty()) {
            if (!old.empty()) { ConfigManager::Instance().RemoveWebEngine(old); Commit(Change::Other); }
            return true;
        }
        if (Util::ToLowerW(url).rfind(L"http", 0) != 0 || url.find(L"{query}") == std::wstring::npos) {
            Toast(L"Give the address with {query} where the words go: " + prefix + L" https://site.com/search?q={query}");
            return true;
        }
        std::wstring name = url;   // "https://www.youtube.com/..." -> "youtube.com"
        if (size_t p = name.find(L"://"); p != std::wstring::npos) name = name.substr(p + 3);
        name = name.substr(0, name.find(L'/'));
        if (name.rfind(L"www.", 0) == 0) name = name.substr(4);
        if (!old.empty() && old != prefix) ConfigManager::Instance().RemoveWebEngine(old);
        for (const auto& [p, e] : ConfigManager::Instance().GetWebEngines())
            if (p == prefix && !old.empty() && old == prefix) name = e.name;   // editing keeps the name
        ConfigManager::Instance().AddOrUpdateWebEngine({ prefix, name, url });
        Commit(Change::Other);
        Toast(L"Type “" + prefix + L" something” to search " + name);
        return true;
    }
    return false;
}

bool SettingsController::DeleteHubRow(const SettingsRow& row) {
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    auto eraseAt = [&](auto& list, int base) {
        const size_t i = static_cast<size_t>(row.id - base);
        if (i >= list.size()) return false;
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
        Commit(Change::Other);
        Toast(L"Removed");
        return true;
    };
    if (row.id >= kSnippetBase && row.id < kSnippetBase + 200) return eraseAt(cfg.snippets, kSnippetBase);
    if (row.id >= kWritingCmdBase && row.id < kWritingCmdBase + 100) return eraseAt(cfg.textCommands, kWritingCmdBase);
    if (row.id >= kAliasBase && row.id < kAliasBase + 200) return eraseAt(cfg.aliases, kAliasBase);
    if (row.id >= kWebEngineBase && row.id < kWebEngineBase + 100) {
        const auto& engines = ConfigManager::Instance().GetWebEngines();
        auto it = engines.begin();
        std::advance(it, std::min<size_t>(static_cast<size_t>(row.id - kWebEngineBase), engines.size()));
        if (it == engines.end()) return false;
        const std::wstring prefix = it->first;
        ConfigManager::Instance().RemoveWebEngine(prefix);
        Commit(Change::Other);
        Toast(L"Removed the “" + prefix + L"” prefix");
        return true;
    }
    return false;
}

bool SettingsController::ResetRow(const SettingsRow& row) {
    if (!row.resettable || !row.enabled) return false;
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    const AppConfig defaults{};
    if (const Schema::Setting* s = SchemaOf(row.id)) {
        Schema::Reset(*s, cfg);
        Commit(ChangeFor(s->apply));
    } else if (row.id == kWritingKey) { cfg.writingHotkey = defaults.writingHotkey; Commit(Change::Activation); }
    else if (row.id == kOcrKey) { cfg.ocrHotkey = defaults.ocrHotkey; Commit(Change::Activation); }
    else if (row.id == kFolderJumpKey) { cfg.folderJumpHotkey = defaults.folderJumpHotkey; Commit(Change::Activation); }
    else if (row.id == kClipKey) { cfg.clipboardHotkey = defaults.clipboardHotkey; Commit(Change::Activation); }
    else if (row.id == kActivation) { cfg.activationKey = defaults.activationKey; Commit(Change::Activation); }
    else return false;
    Toast(row.label + L": back as Wincast came");
    return true;
}

// ---- Settings search --------------------------------------------------------------------------

namespace {
// Other words people use for a setting (matched as well as its label and help)
std::wstring KeywordsFor(const std::wstring& label) {
    static const std::pair<const wchar_t*, const wchar_t*> kWords[] = {
        { L"Interface size", L"font zoom scale bigger smaller text dpi" },
        { L"Motion", L"animation animations reduce motion" },
        { L"Frosted glass", L"blur transparency transparent mica acrylic" },
        { L"Accent colour", L"color highlight" },
        { L"Mode", L"dark light theme night" },
        { L"Start with Windows", L"startup boot login autostart" },
        { L"Open with", L"hotkey activation key launch shortcut" },
        { L"Icon in the notification area", L"tray system tray" },
        { L"Game mode", L"fullscreen full screen games presentation" },
        { L"Draw with the GPU", L"hardware acceleration graphics memory" },
        { L"Clipboard history", L"copy paste" },
        { L"Text snippets", L"expand abbreviation text replacement" },
        { L"Window snapping", L"snap layout tile arrange" },
        { L"Read text on screen", L"ocr screenshot" },
        { L"AI provider", L"openai gemini anthropic claude ollama openrouter model" },
        { L"API key", L"key token" },
        { L"Delete all saved chats", L"history privacy" },
        { L"Search history", L"recent up arrow" },
        { L"Web search engine", L"google bing duckduckgo" },
        { L"Creativity", L"temperature random precise creative" },
        { L"Answer length", L"verbose concise brief long short detailed" },
        { L"About you", L"name profile personal custom instructions" },
        { L"Memory", L"remember personal" },
        { L"Never touch", L"block blocked deny forbid apps sites" },
        { L"Never ask before", L"allow allowed trust permission" },
        { L"Forget all remembered OKs", L"permissions always allow approvals approved revoke ask again" },
        { L"Decimal places", L"rounding precision" },
        { L"Your currency", L"home local money" },
        { L"Leave out", L"exclude ignore skip index" },
        { L"Keep history for", L"retention days expire" },
        { L"Gap between windows", L"padding margin spacing" },
        { L"Gap from the screen edge", L"padding margin spacing" },
    };
    for (const auto& [l, w] : kWords) if (label == l) return w;
    return {};
}
} // namespace

void SettingsController::BuildSearchIndex() {
    m_searchIndex.clear();
    const int savedTab = m_tab, savedSub = m_aiSub;
    std::vector<int> seen;
    // Feature pages first, so a shortcut shown on its page and on Shortcuts is found on its page
    const int order[] = { kTabGeneral, kTabAppearance, kTabSearch, kTabAi, kTabClipboard, kTabSnippets, kTabWriting, kTabWindows, kTabScreen,
                          kTabHotkeys, kTabController, kTabWheel, kTabAbout };
    for (int tab : order) {
        m_tab = tab;
        m_aiSub = -1;
        std::vector<SettingsRow> rows;
        switch (tab) {
            case kTabGeneral: rows = BuildGeneral(); break;
            case kTabAppearance: rows = BuildAppearance(); break;
            case kTabSearch: rows = BuildSearch(); break;
            case kTabHotkeys: rows = BuildHotkeys(); break;
            case kTabAi: rows = BuildAiAll(); break;
            case kTabClipboard: rows = BuildClipboard(); break;
            case kTabSnippets: rows = BuildSnippets(); break;
            case kTabWriting: rows = BuildWriting(); break;
            case kTabWindows: rows = BuildWindows(); break;
            case kTabScreen: rows = BuildScreen(); break;
            case kTabController: rows = BuildController(); break;
            case kTabWheel: rows = BuildWheel(); break;
            default: rows = BuildAbout(); break;
        }
        std::wstring section;
        int aiSection = -1;
        for (const auto& r : rows) {
            if (r.kind == RowKind::Header) {
                section = r.label;
                if (tab == kTabAi && !r.label.empty()) aiSection = AiSectionOfHeader(r.label);
                continue;
            }
            if (r.id == 0 || !r.selectable() || r.id == kResetPage) continue;
            if (std::find(seen.begin(), seen.end(), r.id) != seen.end() && r.id < kHotkeyBase) {
                // the same setting on another page ("Writing tools" on Shortcuts is "Shortcut" on Writing tools): one hit, both names
                for (auto& earlier : m_searchIndex)
                    if (earlier.id == r.id && earlier.label != r.label) earlier.also += L" " + r.label;
                continue;
            }
            seen.push_back(r.id);
            SearchHit h;
            h.tab = tab;
            h.aiSection = tab == kTabAi ? aiSection : -1;
            h.id = r.id;
            h.label = r.label;
            h.hint = r.hint;
            h.page = kTabNames[tab];
            h.section = section;
            h.value = r.kind == RowKind::Toggle || r.kind == RowKind::Hero ? (r.on ? L"On" : L"Off") : r.value;
            m_searchIndex.push_back(std::move(h));
        }
    }
    m_tab = savedTab;
    m_aiSub = savedSub;
}

void SettingsController::SearchChanged() {
    m_searchHits.clear();
    const std::wstring q = Util::ToLowerW(Util::TrimW(m_search));
    if (!q.empty()) {
        std::vector<std::wstring> words;
        for (const auto& w : Util::SplitW(q, L' ')) if (!w.empty()) words.push_back(w);
        std::vector<std::pair<int, size_t>> scored;
        for (size_t i = 0; i < m_searchIndex.size(); ++i) {
            const auto& h = m_searchIndex[i];
            const std::wstring label = Util::ToLowerW(h.label);
            const std::wstring alt = Util::ToLowerW(Util::TrimW(h.also));
            const std::wstring all = label + L" " + alt + L" " + Util::ToLowerW(h.hint + L" " + h.page + L" " + h.section + L" " + KeywordsFor(h.label));
            bool every = true;
            for (const auto& w : words) every = every && all.find(w) != std::wstring::npos;
            if (!every) continue;
            auto scoreOf = [&](const std::wstring& name) {
                return name.rfind(q, 0) == 0 ? 0 : name.find(L" " + q) != std::wstring::npos ? 1 : name.find(q) != std::wstring::npos ? 2 : 3;
            };
            const int score = std::min(scoreOf(label), alt.empty() ? 3 : scoreOf(alt));
            scored.push_back({ score, i });
        }
        std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (size_t k = 0; k < scored.size() && k < 60; ++k) m_searchHits.push_back(m_searchIndex[scored[k].second]);
        // grouped by page, in sidebar order, best first inside each page
        std::stable_sort(m_searchHits.begin(), m_searchHits.end(), [](const SearchHit& a, const SearchHit& b) { return a.tab < b.tab; });
    }
    m_selected = 0;
    m_scroll = 0.0f;
    m_rows = BuildRows();
    NormalizeSelection(1);
}

void SettingsController::EndSearch() {
    m_searching = false;
    m_search.clear();
    m_searchHits.clear();
    m_searchIndex.clear();
}

std::vector<SettingsRow> SettingsController::BuildSearchResults() {
    std::vector<SettingsRow> rows;
    if (Util::TrimW(m_search).empty()) {
        rows.push_back(EmptyRow(kGlyphSearch, L"Search every setting", L"Type a word: theme, shortcut, clipboard, model, startup…"));
        return rows;
    }
    if (m_searchHits.empty()) {
        rows.push_back(EmptyRow(kGlyphSearch, L"No settings match “" + Util::TrimW(m_search) + L"”", L"Try another word, like theme, shortcut or clipboard"));
        return rows;
    }
    int lastTab = -1;
    for (size_t i = 0; i < m_searchHits.size(); ++i) {
        const auto& h = m_searchHits[i];
        if (h.tab != lastTab) {
            rows.push_back(HeaderRow(h.page));
            lastTab = h.tab;
        }
        std::wstring where = h.section;
        if (h.tab == kTabAi && h.aiSection >= 0) where = AiSectionTitle(h.aiSection);
        std::wstring hint = where.empty() ? h.hint : (h.hint.empty() ? where : where + L" · " + h.hint);
        std::wstring value = h.value;
        if (value.size() > 28) value = value.substr(0, 27) + L"…";
        rows.push_back(Row(RowKind::Link, kSearchBase + static_cast<int>(i), h.label, value, hint));
    }
    return rows;
}

void SettingsController::GoTo(int tab, int aiSection, int rowId) {
    if (m_searching) EndSearch();
    SetTab(tab);
    if (tab == kTabAi && aiSection >= 0) {
        m_aiSub = aiSection;
        m_rows = BuildRows();
        NormalizeSelection(1);
    }
    if (rowId == 0) return;
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        if (m_rows[static_cast<size_t>(i)].id == rowId && m_rows[static_cast<size_t>(i)].selectable()) { m_selected = i; break; }
    }
}

// ---- About: health -----------------------------------------------------------------------------

std::vector<std::wstring> SettingsHealthProblems() {
    std::vector<std::wstring> problems;
    const AppConfig& cfg = ConfigManager::Instance().GetConfig();
    auto& hk = Hotkey::HotkeyManager::Instance();
    int dead = 0;
    for (const auto& s : hk.Statuses()) dead += s.registered ? 0 : 1;
    if (dead > 0) problems.push_back(Plural(static_cast<size_t>(dead), L"shortcut isn't active", L"shortcuts aren't active") + L" (Shortcuts)");
    if (!cfg.writingHotkey.empty() && !hk.WritingStatus().message.empty() && !hk.WritingStatus().registered) problems.push_back(L"Writing tools' shortcut is taken");
    if (!cfg.ocrHotkey.empty() && !hk.OcrStatus().message.empty() && !hk.OcrStatus().registered) problems.push_back(L"Screen text's shortcut is taken");
    if (cfg.clipboardHistory && !hk.ClipboardStatus().message.empty() && !hk.ClipboardStatus().registered) problems.push_back(L"Clipboard history's shortcut is taken");
    if (GetFileAttributesW((Util::GetExeDir() + L"\\WincastOcr.exe").c_str()) == INVALID_FILE_ATTRIBUTES) problems.push_back(L"WincastOcr.exe is missing: screen text can't work");
    if (const Engine::CloudAi::Provider* p = Engine::CloudAi::Find(cfg.aiProvider))
        if (p->needsKey && !Engine::SecretStore::HasStoredKey(p->id) && Engine::SecretStore::Describe(p->id) == L"Not set")
            problems.push_back(L"No API key for " + Engine::CloudAi::DisplayName(cfg.aiProvider) + L" (AI)");
    const std::wstring dark = cfg.darkTheme, light = cfg.lightTheme;
    if (!Themes::Find(dark)) problems.push_back(L"Your dark theme isn't there any more");
    if (!Themes::Find(light)) problems.push_back(L"Your light theme isn't there any more");
    return problems;
}

std::vector<std::wstring> CloudModelListImpl();   // SettingsController.cpp: the provider's listed models
std::vector<std::wstring> SettingsController::CloudModelList() { return CloudModelListImpl(); }

} // namespace Wincast::UI
