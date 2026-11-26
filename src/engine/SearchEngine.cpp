#include "engine/SearchEngine.h"
#include "engine/Calculator.h"
#include "engine/ChatStore.h"
#include "engine/ClipboardHistory.h"
#include "engine/Feedback.h"
#include "engine/Automation.h"
#include <map>
#include "engine/CurrencyConverter.h"
#include "engine/WebSearch.h"
#include "engine/WindowManager.h"
#include "engine/AppScanner.h"
#include "engine/EverythingIPC.h"
#include "engine/OllamaClient.h"
#include "engine/UsageStore.h"
#include "engine/SystemCommands.h"
#include "engine/Skills.h"
#include "engine/WindowsSearch.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <chrono>
#include <unordered_set>

namespace Wincast::Engine {

SearchEngine& SearchEngine::Instance() {
    // Intentionally leaked: the worker thread may still run while the process exits.
    static SearchEngine* s_instance = new SearchEngine();
    return *s_instance;
}

void SearchEngine::Initialize() {
    UsageStore::Instance().Load();
    CurrencyConverter::Instance().Initialize();
    AppScanner::Instance().StartScanAsync();
}

bool SearchEngine::IsAiQuery(std::wstring_view q, std::wstring* prompt) {
    if (q == L"/ai") {
        if (prompt) prompt->clear();
        return true;
    }
    if (q.size() > 4 && q.substr(0, 4) == L"/ai ") {
        if (prompt) *prompt = Util::TrimW(q.substr(4));
        return true;
    }
    return false;
}

std::vector<SearchResultItem> SearchEngine::Suggestions() {
    std::vector<SearchResultItem> results = AppScanner::Instance().Suggestions(6);
    auto winCmds = WindowManager::Instance().GetWindowCommands(L"");
    for (size_t i = 0; i < winCmds.size() && i < 3; ++i) results.push_back(winCmds[i]);
    return results;
}

std::vector<SearchResultItem> SearchEngine::Query(std::wstring_view searchText) {
    std::wstring q = Util::TrimW(searchText);
    std::vector<SearchResultItem> results;
    std::unordered_set<std::wstring> seenIds;

    const auto& config = ConfigManager::Instance().GetConfig();

    if (q.empty()) return results;

    // 1. Ollama AI prefix
    std::wstring prompt;
    if (IsAiQuery(q, &prompt)) {
        SearchResultItem item;
        item.id = L"ai_prompt";
        item.type = ItemType::OllamaPrompt;
        item.title = prompt.empty() ? L"Ask Wincast AI…" : (L"Ask AI: “" + prompt + L"”");
        // Say where the question goes: only Ollama keeps it on this PC
        item.subtitle = (config.aiProvider != L"ollama" ? L"Cloud AI (" + config.aiProvider + L")"
                         : OllamaClient::IsLocalEndpoint(config.ollamaEndpoint) ? std::wstring(L"Local AI via Ollama")
                                                                                 : std::wstring(L"Ollama on another computer")) +
                        L" • answers questions and can open apps, search the web, snap windows…";
        item.accessory = L"AI";
        item.iconGlyph = L"✨";
        item.executionArg = prompt;
        item.score = 2000;
        results.push_back(std::move(item));

        // Saved chats: the latest ones for "/ai", the ones mentioning the words typed after it otherwise
        for (const auto& chat : ChatStore::Match(ChatStore::List(), prompt, prompt.empty() ? 8 : 4)) {
            SearchResultItem c;
            c.id = L"chat:" + chat.id;
            c.type = ItemType::AiChat;
            c.title = chat.title;
            c.subtitle = ChatStore::FormatWhen(chat.updatedMs) + L" · " + std::to_wstring(chat.messages) +
                         (chat.messages == 1 ? L" message" : L" messages");
            c.accessory = L"Chat";
            c.executionArg = chat.id;
            c.score = 1000;
            results.push_back(std::move(c));
        }
        return results;
    }

    // 1b. "feedback <text>", "report a bug <text>", "suggestion <text>": send it to the developer (after a preview)
    //     Without the feedback service in this build, one row opens the website's support page instead.
    auto feedbackRows = Feedback::MatchQuery(q);
    if (!feedbackRows.empty() && !Feedback::Available()) {
        SearchResultItem web = feedbackRows.front();
        web.id = L"fb:web";
        web.executionArg.clear();
        web.title = L"Send feedback or report a bug on the Wincast website";
        web.subtitle = L"Enter opens the support page (GitHub issues or e-mail)";
        web.iconGlyph = L"🐞";
        feedbackRows = { std::move(web) };
    }
    for (auto& row : feedbackRows) {
        seenIds.insert(row.id);
        results.push_back(std::move(row));
    }

    // 1a. Clipboard history: "clip", "clip invoice"
    {
        std::wstring words;
        if (config.clipboardHistory && ClipboardHistory::IsClipQuery(q, &words)) {
            results = ClipboardHistory::Search(words);
            if (results.empty()) {
                SearchResultItem item;
                item.id = L"clip_empty";
                item.type = ItemType::SystemCommand;
                item.title = words.empty() ? L"Clipboard history is empty" : L"Nothing copied matches “" + words + L"”";
                item.subtitle = L"Text and files you copy show up here (kept encrypted on this PC; password managers' copies are skipped)";
                item.accessory = L"Clipboard";
                item.iconGlyph = L"📋";
                item.score = 1500;
                results.push_back(std::move(item));
            }
            return results;
        }
    }

    // 1b. "find <words>": search inside documents with the Windows Search index (results arrive later)
    {
        std::wstring text;
        if (config.enableWindowsSearch && WindowsSearch::IsContentQuery(q, &text)) {
            SearchResultItem item;
            item.id = L"content_search_hint";
            item.type = ItemType::SystemCommand;
            item.title = L"Searching inside your files for “" + text + L"”";
            item.subtitle = L"Windows Search • indexed folders, text inside documents";
            item.accessory = L"Find";
            item.iconGlyph = L"\U0001F50E";
            item.score = 2000;
            results.push_back(std::move(item));
            return results;
        }
    }

    // 1b2. "quit spotify" / "close chrome": running apps to close (only what you pick, and politely)
    {
        const std::wstring lower = Util::ToLowerW(q);
        for (const wchar_t* verb : { L"quit ", L"close ", L"kill " }) {
            if (lower.rfind(verb, 0) != 0 || lower.size() <= wcslen(verb)) continue;
            const std::wstring want = Util::TrimW(lower.substr(wcslen(verb)));
            std::map<std::wstring, std::pair<int, std::wstring>> apps;   // app -> windows, a title
            for (const auto& w : Automation::ListWindows()) {
                if (w.app.empty() || w.app == L"wincast") continue;
                if (w.app.find(want) == std::wstring::npos && Util::ToLowerW(w.title).find(want) == std::wstring::npos) continue;
                auto& a = apps[w.app];
                if (a.first++ == 0) a.second = w.title;
            }
            for (const auto& [app, info] : apps) {
                SearchResultItem item;
                item.id = L"quit:" + app;
                item.type = ItemType::SystemCommand;
                std::wstring name = app;
                if (!name.empty()) name[0] = static_cast<wchar_t>(towupper(name[0]));
                item.title = L"Quit " + name;
                item.subtitle = (info.first == 1 ? L"Closes “" + info.second + L"”" : L"Closes its " + std::to_wstring(info.first) + L" windows") +
                                L" · the app may ask to save";
                item.accessory = L"Running";
                item.iconGlyph = L"⏻️";
                item.score = 1900;
                results.push_back(std::move(item));
            }
            if (!results.empty()) return results;
            break;
        }
    }

    // 1c. The user's own commands ("amz red shoes"): a matching trigger wins over everything else
    {
        auto skills = Skills::Match(q);
        if (!skills.empty()) return skills;
    }

    // 2. Explicit web search prefix ("g ", "yt ", "gh " ...)
    if (auto webPrefix = WebSearch::MatchPrefix(q)) {
        results.push_back(*webPrefix);
        return results;
    }

    // 3. Calculator
    if (auto calc = Calculator::Evaluate(q)) {
        SearchResultItem item;
        item.id = L"calc_result";
        item.type = ItemType::MathResult;
        item.title = L"= " + calc->displayValue;
        item.subtitle = calc->description;
        item.accessory = L"Calculation";
        item.iconGlyph = L"🧮";
        item.executionArg = calc->displayValue;
        item.score = 1100;
        seenIds.insert(item.id);
        results.push_back(std::move(item));
    }

    // 4. Currency conversion
    if (auto curr = CurrencyConverter::Instance().Convert(q)) {
        SearchResultItem item;
        item.id = L"currency_result";
        item.type = ItemType::CurrencyResult;
        item.title = curr->displayValue;
        item.subtitle = curr->subtitle;
        item.accessory = L"Currency";
        item.iconGlyph = L"💱";
        item.executionArg = Util::FormatNumberWithCommas(curr->toAmount, curr->toAmount < 1.0 ? 6 : 2) + L" " + curr->toCode;
        item.score = 1050;
        seenIds.insert(item.id);
        results.push_back(std::move(item));
    }

    // 5. Window management actions
    for (auto& cmd : WindowManager::Instance().GetWindowCommands(q)) {
        if (cmd.score > 150 && seenIds.insert(cmd.id).second) {
            results.push_back(std::move(cmd));
        }
    }

    // 5b. Wincast's own settings panel ("wincast", "hotkeys", "preferences"...)
    {
        static const wchar_t* aliases[] = {
            L"wincast", L"wincast settings", L"preferences", L"hotkeys", L"hotkey", L"shortcuts", L"keyboard shortcuts",
            L"options", L"customize", L"customise", L"wincast config"
        };
        int best = 0;
        for (const wchar_t* alias : aliases) best = std::max(best, Util::FuzzyScore(q, alias));
        if (best >= 600 && seenIds.insert(L"wincast_settings").second) {
            SearchResultItem item;
            item.id = L"wincast_settings";
            item.type = ItemType::SystemCommand;
            item.title = L"Wincast Settings";
            item.subtitle = L"Shortcuts, AI, theme, search and more";
            item.accessory = L"Wincast";
            item.iconGlyph = L"⚙️";
            item.score = best >= 800 ? best + 100 : best - 150;
            results.push_back(std::move(item));
        }
    }

    // 5b'. Quitting Wincast itself
    {
        const std::wstring lower = Util::ToLowerW(q);
        if (lower == L"quit wincast" || lower == L"exit wincast" || lower == L"close wincast" || lower == L"stop wincast") {
            SearchResultItem item;
            item.id = L"wincast_quit";
            item.type = ItemType::SystemCommand;
            item.title = L"Quit Wincast";
            item.subtitle = L"The Windows key and your shortcuts go back to Windows until Wincast is started again";
            item.accessory = L"Wincast";
            item.iconGlyph = L"⏻";
            item.score = 3000;
            seenIds.insert(item.id);
            results.push_back(std::move(item));
        }
    }

    // 5c. Windows Settings pages, admin tools and system actions ("bluetooth", "task manager", "lock", "dark mode")
    for (auto& cmd : SystemCommands::Match(q, 3)) {
        if (seenIds.insert(cmd.id).second) results.push_back(std::move(cmd));
    }

    // 6. Apps, folders and indexed files
    for (auto& app : AppScanner::Instance().Search(q, static_cast<size_t>(config.maxResults))) {
        if (seenIds.insert(app.id).second) {
            results.push_back(std::move(app));
        }
    }

    // 7. Rank, trim, and always finish with the web fallback
    std::stable_sort(results.begin(), results.end());
    if (results.size() > static_cast<size_t>(config.maxResults)) {
        results.resize(static_cast<size_t>(config.maxResults));
    }
    results.push_back(WebSearch::CreateFallbackSearch(q));
    return results;
}

void SearchEngine::QueryFilesAsync(std::wstring query, uint64_t generation, FileCallback callback) {
    const auto& config = ConfigManager::Instance().GetConfig();
    if (!(config.enableEverythingIPC || config.enableWindowsSearch) || query.size() < 2) return;

    std::lock_guard lock(m_mutex);
    m_hasPending = true;
    m_pendingQuery = std::move(query);
    m_pendingGeneration = generation;
    m_pendingCallback = std::move(callback);
    if (!m_workerStarted) { // a detached std::thread is never joinable again, so track it ourselves
        m_workerStarted = true;
        std::thread([this]() { FileWorker(); }).detach();
    }
    m_cv.notify_one();
}

void SearchEngine::FileWorker() {
    for (;;) {
        std::wstring query;
        uint64_t generation = 0;
        FileCallback callback;
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [this] { return m_hasPending; });
            // Debounce: let fast typing settle so only the last keystroke hits the index
            for (;;) {
                uint64_t seen = m_pendingGeneration;
                if (m_cv.wait_for(lock, std::chrono::milliseconds(90), [&] { return m_pendingGeneration != seen; })) continue;
                break;
            }
            query = std::move(m_pendingQuery);
            generation = m_pendingGeneration;
            callback = std::move(m_pendingCallback);
            m_hasPending = false;
        }

        const auto& config = ConfigManager::Instance().GetConfig();
        std::vector<SearchResultItem> files;
        std::wstring contentText;
        // A newer keystroke cancels the query in flight
        auto superseded = [this]() {
            std::lock_guard lock(m_mutex);
            return m_hasPending;
        };
        // The index is queried by a short-lived helper process: loading OLE DB would add ~25 MB to the launcher for good
        if (config.enableWindowsSearch && WindowsSearch::IsContentQuery(Util::TrimW(query), &contentText)) {
            files = WindowsSearch::SearchInHelper(contentText, WindowsSearch::Mode::Content, 12, superseded);
        } else if (config.enableEverythingIPC && EverythingIPC::Instance().IsAvailable()) {
            files = EverythingIPC::Instance().Search(query, 8);
        } else if (config.enableWindowsSearch) {
            // No Everything: the index Windows keeps for File Explorer is the whole-PC file search
            files = WindowsSearch::SearchInHelper(query, WindowsSearch::Mode::Name, 8, superseded);
        }
        if (!files.empty() && callback) callback(generation, std::move(files));
    }
}

} // namespace Wincast::Engine
