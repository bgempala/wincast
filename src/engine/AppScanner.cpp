#include "engine/AppScanner.h"
#include "engine/UsageStore.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include "utils/ClipboardUtil.h"
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <filesystem>
#include <thread>
#include <algorithm>
#include <unordered_set>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

namespace Wincast::Engine {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxIndexedFiles = 40000;

bool IsSkippedDirectory(const std::wstring& nameLower) {
    static const wchar_t* skip[] = {
        L"node_modules", L".git", L".svn", L"__pycache__", L".venv", L"venv", L"$recycle.bin",
        L"appdata", L".cache", L".gradle", L".idea", L".vs"
    };
    for (const wchar_t* s : skip) {
        if (nameLower == s) return true;
    }
    return false;
}

} // namespace

bool AppScanner::IsExcludedBy(const std::wstring& path, const std::vector<std::wstring>& rules) {
    if (rules.empty() || path.empty()) return false;
    const std::wstring lower = Util::ToLowerW(path);
    for (const auto& raw : rules) {
        std::wstring rule = Util::ToLowerW(Util::TrimW(raw));
        while (!rule.empty() && (rule.back() == L'\\' || rule.back() == L'/')) rule.pop_back();
        if (rule.empty()) continue;
        for (auto& c : rule) if (c == L'/') c = L'\\';
        if (rule.find(L':') != std::wstring::npos) {   // a full path: that folder and everything in it
            if (lower == rule || lower.rfind(rule + L"\\", 0) == 0) return true;
            continue;
        }
        const bool wildcard = rule.find_first_of(L"*?") != std::wstring::npos;
        // every part of the path is checked: "build" leaves out ...\build\ wherever it is
        size_t start = 0;
        while (start <= lower.size()) {
            size_t end = lower.find(L'\\', start);
            if (end == std::wstring::npos) end = lower.size();
            const std::wstring part = lower.substr(start, end - start);
            if (!part.empty() && (wildcard ? PathMatchSpecW(part.c_str(), rule.c_str()) != FALSE : part == rule)) return true;
            start = end + 1;
        }
    }
    return false;
}

bool AppScanner::IsExcluded(const std::wstring& path) {
    return IsExcludedBy(path, ConfigManager::Instance().GetConfig().indexExcludes);
}

bool AppScanner::ScanResult::AddApp(SearchResultItem item) {
    item.titleLower = Util::ToLowerW(item.title);
    if (item.titleLower.empty() || item.titleLower.rfind(L"uninstall ", 0) == 0) return false;
    if (!titles.insert(item.titleLower).second) return false;
    apps.push_back(std::move(item));
    return true;
}

void AppScanner::ScanResult::AddFile(const std::wstring& path, bool isFolder) {
    FileEntry e;
    e.path = path;
    size_t slash = path.find_last_of(L'\\');
    e.nameStart = static_cast<uint16_t>(slash == std::wstring::npos ? 0 : std::min<size_t>(slash + 1, 65535));
    e.isFolder = isFolder;
    files.push_back(std::move(e));
}

AppScanner& AppScanner::Instance() {
    static AppScanner s_instance;
    return s_instance;
}

AppScanner::AppScanner() = default;

void AppScanner::StartScanAsync() {
    bool expected = false;
    if (!m_isScanning.compare_exchange_strong(expected, true)) return;
    std::thread([this]() {
        ScanWorker();
        m_lastScan = std::chrono::steady_clock::now();
        m_isScanning = false;
        m_initialScanComplete = true;
    }).detach();
}

void AppScanner::RescanIfStale(std::chrono::minutes maxAge) {
    if (!m_initialScanComplete || m_isScanning) return;
    if (std::chrono::steady_clock::now() - m_lastScan > maxAge) {
        StartScanAsync();
    }
}

void AppScanner::WaitForInitialScan() {
    while (!m_initialScanComplete) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

namespace {

void ResolveShortcut(const std::wstring& lnkPath, AppScanner::ScanResult& scan) {
    IShellLinkW* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&psl);
    if (FAILED(hr)) return;

    IPersistFile* ppf = nullptr;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (void**)&ppf))) {
        if (SUCCEEDED(ppf->Load(lnkPath.c_str(), STGM_READ))) {
            wchar_t targetPath[MAX_PATH] = { 0 };
            WIN32_FIND_DATAW wfd = { 0 };
            psl->GetPath(targetPath, MAX_PATH, &wfd, SLGP_UNCPRIORITY);

            wchar_t desc[MAX_PATH] = { 0 };
            psl->GetDescription(desc, MAX_PATH);

            SearchResultItem item;
            item.id = lnkPath;
            item.type = ItemType::Application;
            item.title = fs::path(lnkPath).stem().wstring();
            item.subtitle = (desc[0] != L'\0') ? desc : (targetPath[0] != L'\0' ? targetPath : lnkPath);
            item.accessory = L"App";
            item.iconGlyph = L"🚀";
            // Launching the .lnk keeps its own arguments, working directory and environment.
            item.targetPath = lnkPath;
            item.score = 250;
            scan.AddApp(std::move(item));
        }
        ppf->Release();
    }
    psl->Release();
}

void ScanShortcuts(const std::wstring& directory, bool recursive, AppScanner::ScanResult& scan) {
    std::error_code ec;
    if (!fs::exists(directory, ec)) return;

    auto handle = [&](const fs::path& path) {
        if (Util::ToLowerW(path.extension().wstring()) == L".lnk") {
            ResolveShortcut(path.wstring(), scan);
        }
    };

    if (recursive) {
        fs::recursive_directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code fec;
            if (it->is_regular_file(fec)) handle(it->path());
        }
    } else {
        fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code fec;
            if (it->is_regular_file(fec)) handle(it->path());
        }
    }
}

void IndexUwpApps(AppScanner::ScanResult& scan) {
    IShellFolder* pDesktop = nullptr;
    if (FAILED(SHGetDesktopFolder(&pDesktop))) return;

    PIDLIST_ABSOLUTE pidlApps = nullptr;
    ULONG chEaten = 0;
    ULONG attributes = 0;
    HRESULT hr = pDesktop->ParseDisplayName(nullptr, nullptr, const_cast<PWSTR>(L"shell:AppsFolder"), &chEaten, &pidlApps, &attributes);
    if (FAILED(hr) || !pidlApps) {
        pDesktop->Release();
        return;
    }

    IShellFolder* pAppsFolder = nullptr;
    hr = pDesktop->BindToObject(pidlApps, nullptr, IID_IShellFolder, reinterpret_cast<void**>(&pAppsFolder));
    if (SUCCEEDED(hr) && pAppsFolder) {
        IEnumIDList* pEnum = nullptr;
        if (SUCCEEDED(pAppsFolder->EnumObjects(nullptr, SHCONTF_NONFOLDERS, &pEnum)) && pEnum) {
            PITEMID_CHILD child = nullptr;
            while (pEnum->Next(1, &child, nullptr) == S_OK && child) {
                STRRET strDisplay = { STRRET_WSTR };
                STRRET strParsing = { STRRET_WSTR };
                if (SUCCEEDED(pAppsFolder->GetDisplayNameOf(child, SHGDN_NORMAL, &strDisplay)) &&
                    SUCCEEDED(pAppsFolder->GetDisplayNameOf(child, SHGDN_FORPARSING, &strParsing))) {
                    wchar_t displayName[MAX_PATH] = { 0 };
                    wchar_t parsingName[MAX_PATH] = { 0 };
                    StrRetToBufW(&strDisplay, child, displayName, MAX_PATH);
                    StrRetToBufW(&strParsing, child, parsingName, MAX_PATH);

                    std::wstring name(displayName);
                    std::wstring aumid(parsingName);

                    if (!name.empty() && !aumid.empty()) {
                        SearchResultItem item;
                        item.id = L"uwp_" + aumid;
                        item.type = ItemType::Application;
                        item.title = name;
                        item.subtitle = L"Windows App";
                        item.accessory = L"App";
                        item.iconGlyph = L"🚀";
                        item.targetPath = L"explorer.exe";
                        item.executionArg = L"shell:AppsFolder\\" + aumid;
                        item.score = 260;
                        scan.AddApp(std::move(item));
                    }
                }
                CoTaskMemFree(child);
            }
            pEnum->Release();
        }
        pAppsFolder->Release();
    }
    CoTaskMemFree(pidlApps);
    pDesktop->Release();
}

void IndexSystemApps(AppScanner::ScanResult& scan) {
    struct SysApp { const wchar_t* name; const wchar_t* path; const wchar_t* desc; };
    static const SysApp sysApps[] = {
        { L"Settings", L"ms-settings:", L"Windows Settings" },
        { L"Calculator", L"calc.exe", L"Windows Calculator" },
        { L"Notepad", L"notepad.exe", L"Text Editor" },
        { L"Task Manager", L"taskmgr.exe", L"System Monitor" },
        { L"Terminal", L"wt.exe", L"Windows Terminal" },
        { L"Command Prompt", L"cmd.exe", L"Windows Command Shell" },
        { L"PowerShell", L"powershell.exe", L"Windows PowerShell" },
        { L"File Explorer", L"explorer.exe", L"Browse Files and Folders" },
        { L"Paint", L"mspaint.exe", L"Drawing tool" },
        { L"Registry Editor", L"regedit.exe", L"Windows Registry" },
        { L"Control Panel", L"control.exe", L"System Control Panel" },
        { L"Snipping Tool", L"snippingtool.exe", L"Screen Capture" }
    };

    for (const auto& app : sysApps) {
        SearchResultItem item;
        item.id = std::wstring(L"sys_") + app.name;
        item.type = ItemType::Application;
        item.title = app.name;
        item.subtitle = app.desc;
        item.accessory = L"System";
        item.iconGlyph = L"⚙️";
        item.targetPath = app.path;
        item.score = 300;
        scan.AddApp(std::move(item)); // skipped when a real app of the same name was found
    }
}

void IndexFolder(const std::wstring& root, int maxDepth, AppScanner::ScanResult& scan) {
    std::error_code ec;
    if (root.empty() || !fs::exists(root, ec)) return;
    const std::vector<std::wstring> excludes = ConfigManager::Instance().GetConfig().indexExcludes;

    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (scan.files.size() >= kMaxIndexedFiles) return;

        std::error_code fec;
        if (it->is_directory(fec)) {
            if (IsSkippedDirectory(Util::ToLowerW(it->path().filename().wstring()))
                || AppScanner::IsExcludedBy(it->path().filename().wstring(), excludes) || AppScanner::IsExcludedBy(it->path().wstring(), excludes)) {
                it.disable_recursion_pending();
                continue;
            }
            if (it.depth() + 1 >= maxDepth) it.disable_recursion_pending();
            scan.AddFile(it->path().wstring(), true);
        } else if (it->is_regular_file(fec)) {
            const auto name = it->path().filename().wstring();
            if (!name.empty() && name[0] != L'.' && Util::ToLowerW(it->path().extension().wstring()) != L".lnk" && !AppScanner::IsExcludedBy(name, excludes)) {
                scan.AddFile(it->path().wstring(), false);
            }
        }
    }
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) && path) result = path;
    CoTaskMemFree(path);
    return result;
}

} // namespace

void AppScanner::ScanWorker() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // Indexing must never slow down whatever you are doing: lowest CPU, disk and memory priority
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

    ScanResult scan;

    // Start Menu shortcuts first: they win over UWP / system duplicates of the same name.
    ScanShortcuts(KnownFolder(FOLDERID_Programs), true, scan);
    ScanShortcuts(KnownFolder(FOLDERID_CommonPrograms), true, scan);
    IndexUwpApps(scan);
    IndexSystemApps(scan);
    ScanShortcuts(KnownFolder(FOLDERID_Desktop), false, scan);
    ScanShortcuts(KnownFolder(FOLDERID_PublicDesktop), false, scan);

    const auto& config = ConfigManager::Instance().GetConfig();
    std::vector<std::wstring> roots = config.indexFolders;
    if (roots.empty()) {
        for (const KNOWNFOLDERID* id : { &FOLDERID_Desktop, &FOLDERID_Downloads, &FOLDERID_Documents,
                                         &FOLDERID_Pictures, &FOLDERID_Music, &FOLDERID_Videos }) {
            roots.push_back(KnownFolder(*id));
        }
    }
    for (const auto& root : roots) {
        IndexFolder(root, config.indexDepth, scan);
    }

    {
        std::unique_lock lock(m_mutex);
        m_apps = std::move(scan.apps);
        m_files = std::move(scan.files);
        m_files.shrink_to_fit();
    }

    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);

    // Trim idle working set memory to keep the footprint small.
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

    CoUninitialize();
}

AppScanner::Stats AppScanner::GetStats() const {
    std::shared_lock lock(m_mutex);
    return { m_apps.size(), m_files.size() };
}

std::vector<SearchResultItem> AppScanner::SearchApps(std::wstring_view query, size_t maxCount) {
    std::wstring q = Util::ToLowerW(Util::TrimW(query));
    struct Hit { int score; size_t index; };
    std::vector<Hit> hits;

    std::shared_lock lock(m_mutex);
    auto& usage = UsageStore::Instance();
    for (size_t i = 0; i < m_apps.size(); ++i) {
        const auto& item = m_apps[i];
        int score = Util::FuzzyScoreLower(q, item.titleLower);
        if (score <= 50) {
            // Fall back to the description ("Windows Terminal" for wt.exe, etc.)
            score = std::max(score, Util::FuzzyScore(q, item.subtitle) / 2);
        }
        if (score > 100) {
            hits.push_back({ score + 50 + usage.Boost(item.id), i });
        }
    }

    size_t keep = std::min(maxCount, hits.size());
    std::partial_sort(hits.begin(), hits.begin() + keep, hits.end(),
                      [](const Hit& a, const Hit& b) { return a.score > b.score; });

    std::vector<SearchResultItem> out;
    out.reserve(keep);
    for (size_t i = 0; i < keep; ++i) {
        SearchResultItem copy = m_apps[hits[i].index];
        copy.score = hits[i].score;
        out.push_back(std::move(copy));
    }
    return out;
}

std::vector<SearchResultItem> AppScanner::Search(std::wstring_view query, size_t maxCount) {
    std::wstring q = Util::ToLowerW(Util::TrimW(query));
    if (q.empty()) return {};

    struct Hit { int score; size_t index; bool file; };
    std::vector<Hit> hits;

    std::shared_lock lock(m_mutex);
    auto& usage = UsageStore::Instance();
    const auto learned = usage.QueryBoosts(q); // what you picked for this search before
    auto learnedBoost = [&](const std::wstring& id) {
        auto it = learned.find(id);
        return it == learned.end() ? 0 : it->second;
    };

    std::unordered_set<size_t> matchedApps;
    for (size_t i = 0; i < m_apps.size(); ++i) {
        const auto& item = m_apps[i];
        int score = Util::FuzzyScoreLower(q, item.titleLower);
        if (score <= 50) {
            score = std::max(score, Util::FuzzyScore(q, item.subtitle) / 2);
        }
        if (score > 100) {
            hits.push_back({ score + 50 + usage.Boost(item.id) + learnedBoost(item.id), i, false });
            matchedApps.insert(i);
        }
    }

    // A query you've used before can act as an alias even when the text doesn't match the name
    // (typing "chat" for WhatsApp, once you've picked it that way).
    for (const auto& aliasId : usage.AliasIds(q)) {
        for (size_t i = 0; i < m_apps.size(); ++i) {
            if (m_apps[i].id == aliasId && !matchedApps.count(i)) {
                hits.push_back({ 150 + usage.Boost(aliasId) + learnedBoost(aliasId), i, false });
                break;
            }
        }
    }

    if (q.size() >= 2) {
        std::wstring nameLower;
        for (size_t i = 0; i < m_files.size(); ++i) {
            const auto& f = m_files[i];
            nameLower.assign(f.path, f.nameStart, std::wstring::npos);
            for (auto& c : nameLower) c = static_cast<wchar_t>(towlower(c));
            int score = Util::FuzzyScoreLower(q, nameLower);
            if (score > 100) {
                // Files rank below equally good application matches
                hits.push_back({ score - 100 + (f.isFolder ? 20 : 0) + usage.Boost(f.path) + learnedBoost(f.path), i, true });
            }
        }
    }

    size_t keep = std::min(maxCount, hits.size());
    std::partial_sort(hits.begin(), hits.begin() + keep, hits.end(),
                      [](const Hit& a, const Hit& b) { return a.score > b.score; });

    std::vector<SearchResultItem> out;
    out.reserve(keep);
    for (size_t i = 0; i < keep; ++i) {
        const Hit& h = hits[i];
        if (!h.file) {
            SearchResultItem copy = m_apps[h.index];
            copy.score = h.score;
            out.push_back(std::move(copy));
        } else {
            const FileEntry& f = m_files[h.index];
            SearchResultItem item;
            item.id = f.path;
            item.type = ItemType::File;
            item.title = f.path.substr(f.nameStart);
            item.subtitle = f.nameStart > 0 ? f.path.substr(0, f.nameStart - 1) : f.path;
            item.accessory = f.isFolder ? L"Folder" : L"File";
            item.iconGlyph = f.isFolder ? L"📁" : L"📄";
            item.targetPath = f.path;
            item.isFolder = f.isFolder;
            item.score = h.score;
            out.push_back(std::move(item));
        }
    }
    return out;
}

std::vector<SearchResultItem> AppScanner::AllApps() const {
    std::vector<SearchResultItem> out;
    {
        std::shared_lock lock(m_mutex);
        out = m_apps;
    }
    std::sort(out.begin(), out.end(), [](const SearchResultItem& a, const SearchResultItem& b) { return a.titleLower < b.titleLower; });
    return out;
}

std::vector<SearchResultItem> AppScanner::Suggestions(size_t maxCount) {
    std::vector<SearchResultItem> out;
    std::unordered_set<std::wstring> seen;

    std::shared_lock lock(m_mutex);
    for (const auto& id : UsageStore::Instance().TopIds(maxCount * 3)) {
        for (const auto& app : m_apps) {
            if (app.id == id && seen.insert(app.id).second) {
                out.push_back(app);
                break;
            }
        }
        if (out.size() >= maxCount) return out;
    }

    // Pad with well-known apps so a fresh install still shows something useful.
    static const wchar_t* defaults[] = { L"file explorer", L"settings", L"terminal", L"notepad", L"calculator", L"task manager", L"paint", L"control panel" };
    for (const wchar_t* name : defaults) {
        for (const auto& app : m_apps) {
            if (app.titleLower == name && seen.insert(app.id).second) {
                out.push_back(app);
                break;
            }
        }
        if (out.size() >= maxCount) break;
    }
    return out;
}

bool AppScanner::ExecuteItem(const SearchResultItem& item, ActionType action) {
    if (item.targetPath.empty()) return false;

    auto shellOk = [](HINSTANCE res) { return reinterpret_cast<INT_PTR>(res) > 32; };

    switch (action) {
        case ActionType::Open: {
            bool ok = shellOk(ShellExecuteW(nullptr, L"open", item.targetPath.c_str(),
                item.executionArg.empty() ? nullptr : item.executionArg.c_str(), nullptr, SW_SHOWNORMAL));
            if (ok) UsageStore::Instance().Record(item.id);
            return ok;
        }
        case ActionType::RunAsAdmin: {
            bool ok = shellOk(ShellExecuteW(nullptr, L"runas", item.targetPath.c_str(),
                item.executionArg.empty() ? nullptr : item.executionArg.c_str(), nullptr, SW_SHOWNORMAL));
            if (ok) UsageStore::Instance().Record(item.id);
            return ok;
        }
        case ActionType::OpenFolder: {
            std::wstring param = L"/select,\"" + item.targetPath + L"\"";
            return shellOk(ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL));
        }
        case ActionType::CopyPath:
            return Util::CopyToClipboard(item.targetPath);
        default:
            return false;
    }
}

} // namespace Wincast::Engine
