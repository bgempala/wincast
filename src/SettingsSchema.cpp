#include "SettingsSchema.h"
#include "engine/OllamaClient.h"
#include "ui/Themes.h"
#include "utils/StringUtil.h"
#include <algorithm>

namespace Wincast::Schema {

namespace {

Setting Toggle(std::string key, std::wstring page, std::wstring label, std::wstring hint, bool AppConfig::* f, Apply apply = Apply::Other) {
    Setting s;
    s.key = std::move(key); s.page = std::move(page); s.label = std::move(label); s.hint = std::move(hint);
    s.kind = Kind::Toggle; s.flag = f; s.apply = apply;
    return s;
}
Setting TextChoice(std::string key, std::wstring page, std::wstring label, std::wstring hint, std::wstring AppConfig::* f,
                   std::vector<Option> options, Apply apply = Apply::Other, bool segmented = false) {
    Setting s;
    s.key = std::move(key); s.page = std::move(page); s.label = std::move(label); s.hint = std::move(hint);
    s.kind = Kind::Choice; s.text = f; s.options = std::move(options); s.apply = apply; s.segmented = segmented;
    return s;
}
Setting NumberChoice(std::string key, std::wstring page, std::wstring label, std::wstring hint, int AppConfig::* f,
                     std::vector<Option> options, Apply apply = Apply::Other) {
    Setting s;
    s.key = std::move(key); s.page = std::move(page); s.label = std::move(label); s.hint = std::move(hint);
    s.kind = Kind::Choice; s.number = f; s.options = std::move(options); s.apply = apply;
    return s;
}
Option N(int n, std::wstring label) { Option o; o.number = n; o.label = std::move(label); return o; }
Option T(std::wstring v, std::wstring label) { Option o; o.value = std::move(v); o.label = std::move(label); return o; }

std::vector<Option> ThemeOptions(bool dark) {
    std::vector<Option> out;
    for (const auto& t : UI::Themes::ForMode(dark)) out.push_back(T(t.id, t.name));
    return out;
}

const AppConfig& Defaults() { static const AppConfig d{}; return d; }

std::vector<Setting> Build() {
    std::vector<Setting> v;
    // ---- Appearance
    {
        auto s = TextChoice("theme", L"appearance", L"Mode", L"System follows your Windows light / dark setting", &AppConfig::theme,
                            { T(L"system", L"System"), T(L"dark", L"Dark"), T(L"light", L"Light") }, Apply::Theme, true);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    {
        auto s = TextChoice("dark_theme", L"appearance", L"Dark theme", L"Used while Wincast is dark", &AppConfig::darkTheme, {}, Apply::Theme);
        s.moreOptions = [] { return ThemeOptions(true); };
        v.push_back(std::move(s));
    }
    {
        auto s = TextChoice("light_theme", L"appearance", L"Light theme", L"Used while Wincast is light", &AppConfig::lightTheme, {}, Apply::Theme);
        s.moreOptions = [] { return ThemeOptions(false); };
        v.push_back(std::move(s));
    }
    {
        std::vector<Option> accents;
        for (const auto& a : UI::Themes::Accents()) accents.push_back(T(a.id, a.name));
        v.push_back(TextChoice("accent_color", L"appearance", L"Accent colour",
                               L"Switches, the caret and focus. Automatic: Graphite follows Windows, other themes keep their own",
                               &AppConfig::accentColor, accents, Apply::Theme));
    }
    v.push_back(TextChoice("interface_size", L"appearance", L"Interface size", L"Text, rows and the window grow together",
                           &AppConfig::interfaceSize, { T(L"small", L"Small"), T(L"medium", L"Medium"), T(L"large", L"Large"), T(L"larger", L"Larger") },
                           Apply::Layout, true));
    v.push_back(TextChoice("reduce_motion", L"appearance", L"Motion", L"Sliding and fading. System follows Windows' animation effects setting",
                           &AppConfig::reduceMotion, { T(L"system", L"System"), T(L"on", L"Less"), T(L"off", L"Full") }, Apply::Other, true));
    {
        auto s = Toggle("glass_background", L"appearance", L"Frosted glass", L"Windows blurs what is behind the window", &AppConfig::glassBackground, Apply::Theme);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    // Christmas: the theme, then what comes with it (the rows below it grey out while it's off)
    v.push_back(Toggle("christmas_theme", L"appearance", L"Christmas theme",
                       L"Evergreen while Wincast is dark, Snowfall while it's light. Your own theme picks come back when it's off",
                       &AppConfig::christmasTheme, Apply::Theme));
    v.push_back(Toggle("snow", L"appearance", L"Snow",
                       L"Falls, settles on buttons and keys, and moves when you type, move between options or move the mouse",
                       &AppConfig::snow, Apply::Theme));
    v.push_back(TextChoice("snow_amount", L"appearance", L"Snow amount", L"How many flakes fall at once", &AppConfig::snowAmount,
                           { T(L"light", L"Light"), T(L"medium", L"Medium"), T(L"heavy", L"Heavy") }, Apply::Theme, true));
    v.push_back(Toggle("fairy_lights", L"appearance", L"Fairy lights", L"Twinkling lights along the top of the window",
                       &AppConfig::fairyLights, Apply::Theme));
    v.push_back(TextChoice("after_christmas", L"appearance", L"After Christmas",
                           L"On 7 January: go back to your usual theme, or keep the Christmas one",
                           &AppConfig::afterChristmas, { T(L"switch", L"Go back"), T(L"keep", L"Keep") }, Apply::Theme, true));
    {
        auto s = Toggle("gpu_rendering", L"appearance", L"Draw with the GPU",
                        L"Looks identical. Off keeps Wincast at about 12 MB; on adds about 45 MB for the graphics driver",
                        &AppConfig::gpuRendering, Apply::Rendering);
        s.legacy = true;
        v.push_back(std::move(s));
    }

    // ---- General
    v.push_back(TextChoice("open_on_screen", L"general", L"Open on", L"Which screen Wincast appears on", &AppConfig::openOnScreen,
                           { T(L"active", L"The app's screen"), T(L"mouse", L"The mouse's screen"), T(L"primary", L"Main screen") }, Apply::Layout));
    v.push_back(NumberChoice("fresh_after_seconds", L"general", L"Start fresh", L"Reopening sooner brings back your last search",
                             &AppConfig::freshAfterSeconds,
                             { N(0, L"Every time"), N(30, L"After 30 s"), N(90, L"After 90 s"), N(300, L"After 5 min"), N(-1, L"Never") }));
    v.push_back(TextChoice("escape_behavior", L"general", L"Escape", L"What Esc does while something is typed", &AppConfig::escapeBehavior,
                           { T(L"clear", L"Clear, then close"), T(L"close", L"Close at once") }));
    {
        auto s = Toggle("tray_icon", L"general", L"Icon in the notification area", L"Open, pause shortcuts, Settings, feedback, quit", &AppConfig::trayIcon);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    {
        auto s = Toggle("game_mode", L"general", L"Game mode", L"Leaves the Windows key to Windows while a full-screen game or presentation runs", &AppConfig::gameMode);
        s.legacy = true;
        v.push_back(std::move(s));
    }

    // ---- Search
    v.push_back(Toggle("search_apps", L"search", L"Apps", L"Installed apps and Start menu shortcuts", &AppConfig::searchApps));
    v.push_back(Toggle("search_files", L"search", L"Files and folders", L"From Everything or Windows Search", &AppConfig::searchFiles));
    v.push_back(Toggle("search_calculator", L"search", L"Calculator", L"Maths and units as you type: 12% of 80, 5 km in mi", &AppConfig::searchCalculator));
    v.push_back(Toggle("search_currency", L"search", L"Currency", L"100 usd in inr (rates fetched once a day)", &AppConfig::searchCurrency));
    v.push_back(Toggle("search_emoji", L"search", L"Emoji and symbols", L"emoji heart, :fire, symbol arrow. Enter pastes it into your app", &AppConfig::searchEmoji));
    v.push_back(Toggle("search_settings_pages", L"search", L"Windows settings pages", L"Bluetooth, Display, Sound…", &AppConfig::searchSettingsPages));
    v.push_back(Toggle("search_system_commands", L"search", L"System commands", L"Lock, sleep, empty the Recycle Bin, volume…", &AppConfig::searchSystemCommands));
    v.push_back(Toggle("files_first", L"search", L"Files before apps", L"When both match, list files first", &AppConfig::filesFirst));
    v.push_back(Toggle("search_history", L"search", L"Search history", L"Up arrow in an empty box brings back what you searched", &AppConfig::searchHistory));
    v.push_back(NumberChoice("calc_decimals", L"search", L"Decimal places", L"How the calculator rounds its answers", &AppConfig::calcDecimals,
                             { N(-1, L"Automatic"), N(0, L"0"), N(2, L"2"), N(4, L"4"), N(6, L"6"), N(10, L"10") }));
    v.push_back(TextChoice("home_currency", L"search", L"Your currency", L"\"100 usd\" alone converts to this", &AppConfig::homeCurrency,
                           { T(L"", L"From your region"), T(L"USD", L"US dollar"), T(L"EUR", L"Euro"), T(L"GBP", L"Pound"), T(L"INR", L"Indian rupee"),
                             T(L"JPY", L"Yen"), T(L"CNY", L"Yuan"), T(L"CAD", L"Canadian dollar"), T(L"AUD", L"Australian dollar"),
                             T(L"CHF", L"Swiss franc"), T(L"SGD", L"Singapore dollar"), T(L"AED", L"UAE dirham") }));

    // ---- Clipboard
    {
        auto s = Toggle("clipboard_history", L"clipboard", L"Clipboard history", L"Everything you copy, searchable. Kept encrypted on this PC", &AppConfig::clipboardHistory);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    v.push_back(NumberChoice("clipboard_keep_days", L"clipboard", L"Keep history for", L"Pinned items stay until you unpin them",
                             &AppConfig::clipboardKeepDays, { N(1, L"1 day"), N(7, L"1 week"), N(30, L"1 month"), N(0, L"Until removed") }));
    v.push_back(NumberChoice("clipboard_max_items", L"clipboard", L"Keep at most", L"The oldest go first",
                             &AppConfig::clipboardMaxItems, { N(50, L"50 items"), N(100, L"100 items"), N(300, L"300 items"), N(1000, L"1,000 items") }));

    // ---- Snippets
    {
        auto s = Toggle("snippets_enabled", L"snippets", L"Text snippets", L"Type a keyword anywhere and it becomes your text", &AppConfig::snippetsEnabled);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    v.push_back(TextChoice("snippet_expand", L"snippets", L"Expand", L"After a space lets you type words that start with a keyword",
                           &AppConfig::snippetExpand, { T(L"immediately", L"Right away"), T(L"space", L"After a space") }, Apply::Other, true));

    // ---- Hyper key (Caps Lock as several modifiers)
    v.push_back(TextChoice("hyper_key", L"hotkeys", L"Caps Lock as Hyper", L"Held, Caps Lock presses several modifier keys at once, so Hyper shortcuts never clash with apps",
                           &AppConfig::hyperKey,
                           { T(L"off", L"Off"), T(L"all", L"Ctrl+Alt+Shift+Win"), T(L"meh", L"Ctrl+Alt+Shift") }, Apply::Hotkeys));
    v.push_back(TextChoice("hyper_tap", L"hotkeys", L"Caps Lock tapped alone", L"What a quick press without another key does",
                           &AppConfig::hyperTap,
                           { T(L"caps_lock", L"Caps Lock, as before"), T(L"escape", L"Escape"), T(L"none", L"Nothing") }, Apply::Hotkeys));

    // ---- Writing tools
    v.push_back(TextChoice("writing_enter", L"writing", L"Enter", L"What Enter does with a finished result", &AppConfig::writingEnter,
                           { T(L"replace", L"Replace the selection"), T(L"copy", L"Copy it") }));

    // ---- Window snapping
    {
        auto s = Toggle("enable_window_hotkeys", L"windows", L"Window snapping shortcuts", L"Alt+Win+arrows, Alt+Win+C and the layouts in search",
                        &AppConfig::enableWindowHotkeys);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    v.push_back(NumberChoice("snap_gap", L"windows", L"Gap between windows", L"Space left between snapped windows", &AppConfig::snapGap,
                             { N(0, L"None"), N(4, L"4 px"), N(8, L"8 px"), N(12, L"12 px"), N(16, L"16 px") }, Apply::Other));
    v.push_back(NumberChoice("snap_edge_gap", L"windows", L"Gap from the screen edge", L"Space kept around the screen", &AppConfig::snapEdgeGap,
                             { N(0, L"None"), N(4, L"4 px"), N(8, L"8 px"), N(16, L"16 px"), N(24, L"24 px") }, Apply::Other));
    v.push_back(Toggle("snap_cycle", L"windows", L"Cycle sizes", L"The same half again makes it ⅔, then ⅓", &AppConfig::snapCycle));

    // ---- Screen text
    v.push_back(TextChoice("ocr_after", L"screen", L"After reading", L"What happens with the text from the area you drag", &AppConfig::ocrAfter,
                           { T(L"show", L"Show it"), T(L"copy", L"Copy it"), T(L"ai", L"Ask the AI about it") }));

    // ---- AI
    v.push_back(TextChoice("ai_answer_length", L"ai", L"Answer length", L"How much the AI writes by default", &AppConfig::aiAnswerLength,
                           { T(L"short", L"Short"), T(L"normal", L"Normal"), T(L"detailed", L"Detailed") }, Apply::Other, true));
    v.push_back(TextChoice("ai_creativity", L"ai", L"Creativity", L"Precise sticks to facts; creative varies its wording", &AppConfig::aiCreativity,
                           { T(L"precise", L"Precise"), T(L"balanced", L"Balanced"), T(L"creative", L"Creative") }, Apply::Other, true));
    v.push_back(Toggle("ai_memory", L"ai", L"Memory", L"Say \"remember …\" and the AI keeps it for later chats, on this PC", &AppConfig::aiMemory));
    {
        auto s = Toggle("ai_save_chats", L"ai", L"Save chats", L"AI chats, writing tools and screen text, kept on this PC. Type /ai to continue them", &AppConfig::aiSaveChats);
        s.legacy = true;
        v.push_back(std::move(s));
    }
    v.push_back(NumberChoice("ai_chat_retention_days", L"ai", L"Delete saved chats", L"Older chats are removed when Wincast starts", &AppConfig::aiChatRetentionDays,
                             { N(0, L"Never"), N(7, L"After a week"), N(30, L"After a month"), N(90, L"After 3 months") }));
    v.push_back(NumberChoice("ai_fresh_chat_minutes", L"ai", L"New chat", L"Coming back to /ai after this long starts a new chat", &AppConfig::aiFreshChatMinutes,
                             { N(0, L"Never"), N(5, L"After 5 min"), N(15, L"After 15 min"), N(60, L"After an hour") }));
    v.push_back(TextChoice("chat_text_size", L"ai", L"Chat text size", L"Only the chat; Interface size scales everything",
                           &AppConfig::chatTextSize, { T(L"small", L"Small"), T(L"medium", L"Medium"), T(L"large", L"Large") }, Apply::Other, true));
    v.push_back(TextChoice("ai_step_detail", L"ai", L"Show steps", L"What the chat shows while the AI works", &AppConfig::aiStepDetail,
                           { T(L"detailed", L"Every step"), T(L"summary", L"A summary") }, Apply::Other, true));
    v.push_back(Toggle("ai_notify_done", L"ai", L"Tell me when it's done", L"A Windows notification when a task finishes while Wincast is hidden", &AppConfig::aiNotifyDone));
    v.push_back(Toggle("ai_background", L"ai", L"Work in the background", L"Clicks and fills in boxes without bringing the app to the front, so you can keep "
                       L"working. Keys, Enter and mouse steps wait until you pause, and your window comes back when it's done", &AppConfig::aiBackground));
    v.push_back(Toggle("ai_progress_card", L"ai", L"Show progress while it works", L"A small card in the corner while Wincast is hidden: the app, a "
                       L"picture of it and the last steps, with Take over and Stop", &AppConfig::aiProgressCard));
    v.push_back(Toggle("ai_web", L"ai", L"Let the AI read the web", L"It can search (Bing, DuckDuckGo) and read public pages to answer. What it reads can't make it act without asking", &AppConfig::aiWeb));
    {
        auto s = TextChoice("ai_helper", L"ai", L"Helper AI", L"Writes plans for longer tasks and makes controller layouts. Same as chat uses the AI above; "
                            L"another one gets those requests (and their text)", &AppConfig::aiHelper, { T(L"", L"Same as chat") });
        s.moreOptions = [] {
            std::vector<Option> out;
            for (const auto& [value, label] : Engine::OllamaClient::HelperChoices()) if (!value.empty()) out.push_back(T(value, label));
            return out;
        };
        v.push_back(std::move(s));
    }
    v.push_back(Toggle("ai_planner", L"ai", L"Plan first", L"For longer tasks the helper AI writes a short plan before the chat starts. Only with a helper AI "
                       L"apart from the chat's; one request per task", &AppConfig::aiPlanner));
    v.push_back(Toggle("gemini_native", L"ai", L"Gemini's own connection", L"Talk to Gemini through Google's own API instead of its OpenAI-compatible one", &AppConfig::geminiNative));
    v.push_back(TextChoice("gemini_thinking", L"ai", L"Gemini thinking", L"How long Gemini thinks before each step. Low is the fastest; higher can plan better but a step takes much longer",
                           &AppConfig::geminiThinking, { T(L"low", L"Low"), T(L"medium", L"Medium"), T(L"high", L"High"), T(L"auto", L"Model default") }));
    return v;
}

} // namespace

const std::vector<Setting>& All() {
    static const std::vector<Setting> all = Build();
    return all;
}

const Setting* Find(std::string_view key) {
    for (const auto& s : All()) if (s.key == key) return &s;
    return nullptr;
}

std::vector<const Setting*> OnPage(const std::wstring& page) {
    std::vector<const Setting*> out;
    for (const auto& s : All()) if (s.page == page) out.push_back(&s);
    return out;
}

std::vector<Option> OptionsOf(const Setting& s) {
    if (s.moreOptions) {
        auto extra = s.moreOptions();
        std::vector<Option> all = s.options;
        all.insert(all.end(), extra.begin(), extra.end());
        return all;
    }
    return s.options;
}

int IndexOf(const Setting& s, const AppConfig& c) {
    if (s.kind != Kind::Choice) return -1;
    const auto opts = OptionsOf(s);
    for (size_t i = 0; i < opts.size(); ++i) {
        if (s.text && c.*(s.text) == opts[i].value) return static_cast<int>(i);
        if (s.number && c.*(s.number) == opts[i].number) return static_cast<int>(i);
    }
    return -1;
}

std::wstring ValueText(const Setting& s, const AppConfig& c) {
    switch (s.kind) {
        case Kind::Toggle: return IsOn(s, c) ? L"On" : L"Off";
        case Kind::Number: return std::to_wstring(c.*(s.number)) + s.unit;
        case Kind::Choice: {
            const auto opts = OptionsOf(s);
            const int i = IndexOf(s, c);
            if (i >= 0) return opts[static_cast<size_t>(i)].label;
            if (s.text) return c.*(s.text);
            return std::to_wstring(c.*(s.number));
        }
    }
    return {};
}

bool IsOn(const Setting& s, const AppConfig& c) { return s.flag && c.*(s.flag); }

void Pick(const Setting& s, AppConfig& c, int index) {
    const auto opts = OptionsOf(s);
    if (opts.empty() || index < 0 || index >= static_cast<int>(opts.size())) return;
    if (s.text) c.*(s.text) = opts[static_cast<size_t>(index)].value;
    if (s.number) c.*(s.number) = opts[static_cast<size_t>(index)].number;
}

void Step(const Setting& s, AppConfig& c, int dir) {
    switch (s.kind) {
        case Kind::Toggle: if (s.flag) c.*(s.flag) = !(c.*(s.flag)); break;
        case Kind::Number: if (s.number) c.*(s.number) = std::clamp(c.*(s.number) + dir * s.step, s.min, s.max); break;
        case Kind::Choice: {
            const int n = static_cast<int>(OptionsOf(s).size());
            if (n == 0) break;
            const int cur = std::max(0, IndexOf(s, c));
            Pick(s, c, ((cur + dir) % n + n) % n);
            break;
        }
    }
}

void Reset(const Setting& s, AppConfig& c) {
    const AppConfig& d = Defaults();
    if (s.flag) c.*(s.flag) = d.*(s.flag);
    if (s.text) c.*(s.text) = d.*(s.text);
    if (s.number) c.*(s.number) = d.*(s.number);
}

bool IsDefault(const Setting& s, const AppConfig& c) {
    const AppConfig& d = Defaults();
    if (s.flag) return c.*(s.flag) == d.*(s.flag);
    if (s.text) return c.*(s.text) == d.*(s.text);
    if (s.number) return c.*(s.number) == d.*(s.number);
    return true;
}

const std::vector<ListSetting>& Lists() {
    static const std::vector<ListSetting> lists = {
        { "fallback_actions", &AppConfig::fallbackActions, 6 },
        { "index_excludes", &AppConfig::indexExcludes, 100 },
        { "clipboard_ignore_apps", &AppConfig::clipboardIgnoreApps, 100 },
        { "ai_always_allow", &AppConfig::aiAlwaysAllow, 100 },
        { "ai_blocked", &AppConfig::aiBlocked, 200 },
    };
    return lists;
}

void Load(const Util::JsonValue& root, AppConfig& c) {
    for (const auto& s : All()) {
        if (s.legacy || !root.contains(s.key)) continue;
        const auto& v = root[s.key];
        if (s.flag && v.is_bool()) c.*(s.flag) = v.as_bool();
        if (s.text && v.is_string()) c.*(s.text) = Util::ToWide(v.as_string());
        if (s.number && v.is_number()) c.*(s.number) = v.as_int();
    }
    for (const auto& l : Lists()) {
        if (!root.contains(l.key) || !root[l.key].is_array()) continue;
        auto& out = c.*(l.field);
        out.clear();
        const auto& arr = root[l.key];
        for (size_t i = 0; i < arr.size() && out.size() < l.maxItems; ++i) {
            if (!arr[i].is_string()) continue;
            std::wstring item = Util::TrimW(Util::ToWide(arr[i].as_string()));
            if (!item.empty() && std::find(out.begin(), out.end(), item) == out.end()) out.push_back(item);
        }
    }
    if (root.contains("ai_about_me") && root["ai_about_me"].is_string()) c.aiAboutMe = Util::ToWide(root["ai_about_me"].as_string()).substr(0, 2000);
    if (root.contains("aliases") && root["aliases"].is_object()) {
        c.aliases.clear();
        for (const auto& [k, val] : root["aliases"].as_object()) {
            if (!val.is_string() || c.aliases.size() >= 200) continue;
            AppConfig::Alias a{ Util::ToLowerW(Util::TrimW(Util::ToWide(k))), Util::TrimW(Util::ToWide(val.as_string())) };
            if (!a.alias.empty() && !a.target.empty()) c.aliases.push_back(std::move(a));
        }
    }
    Normalize(c);
}

void Save(const AppConfig& c, Util::JsonValue& root) {
    for (const auto& s : All()) {
        if (s.legacy) continue;
        if (s.flag) root[s.key] = c.*(s.flag);
        if (s.text) root[s.key] = Util::ToUtf8(c.*(s.text));
        if (s.number) root[s.key] = c.*(s.number);
    }
    for (const auto& l : Lists()) {
        Util::JsonValue::ArrayType arr;
        for (const auto& item : c.*(l.field)) arr.emplace_back(Util::ToUtf8(item));
        root[l.key] = arr;
    }
    root["ai_about_me"] = Util::ToUtf8(c.aiAboutMe);
    root.as_object().erase("writing_model");   // gone: writing tools use the chat's AI (Settings > AI)
    Util::JsonValue::ObjectType aliases;
    for (const auto& a : c.aliases) aliases[Util::ToUtf8(a.alias)] = Util::JsonValue(Util::ToUtf8(a.target));
    root["aliases"] = Util::JsonValue(aliases);
}

void Normalize(AppConfig& c) {
    for (const auto& s : All()) {
        if (s.kind == Kind::Number && s.number) c.*(s.number) = std::clamp(c.*(s.number), s.min, s.max);
        if (s.kind == Kind::Choice && !s.moreOptions && IndexOf(s, c) < 0) Reset(s, c);
    }
    static const std::vector<std::wstring> fallbacks = { L"web", L"ai", L"files" };
    auto& f = c.fallbackActions;
    f.erase(std::remove_if(f.begin(), f.end(), [](const std::wstring& x) { return std::find(fallbacks.begin(), fallbacks.end(), x) == fallbacks.end(); }), f.end());
}

} // namespace Wincast::Schema
