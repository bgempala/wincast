#include "engine/Checkpoints.h"
#include "engine/ProjectRun.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>

namespace Wincast::Engine::Checkpoints {

namespace fs = std::filesystem;

namespace {
std::mutex g_mutex;          // the checkpoint files
std::mutex g_rootMutex;      // g_testRoot only (Root() is called while g_mutex is held)
std::wstring g_testRoot;

std::wstring TaskDir(const std::wstring& task) {
    std::wstring safe;
    for (wchar_t c : task) safe += (iswalnum(c) || c == L'-' || c == L'_') ? c : L'_';
    return Root() + L"\\" + safe;
}

struct Entry {
    wchar_t kind = L'F';       // F file, G git snapshot
    std::wstring a, b, c, d;   // F: index, existed (0/1), path; G: repo, head, stash, untracked-list file
};

std::vector<Entry> ReadManifest(const std::wstring& dir) {
    std::vector<Entry> out;
    std::ifstream in(dir + L"\\manifest.txt", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto parts = Util::SplitW(Util::ToWide(line), L'\t');
        if (parts.size() < 4 || parts[0].size() != 1) continue;
        Entry e;
        e.kind = parts[0][0];
        e.a = parts[1];
        e.b = parts[2];
        e.c = parts[3];
        if (parts.size() > 4) e.d = parts[4];
        out.push_back(std::move(e));
    }
    return out;
}

bool Append(const std::wstring& dir, const std::wstring& line) {
    std::ofstream out(dir + L"\\manifest.txt", std::ios::binary | std::ios::app);
    if (!out) return false;
    out << Util::ToUtf8(line) << "\n";
    return static_cast<bool>(out);
}

bool Git(const std::wstring& repo, const std::wstring& args, std::wstring& out, int timeoutMs = 20000) {
    DWORD code = 1;
    if (!ProjectRun::Capture(L"git -c core.quotepath=off -C " + ProjectRun::QuoteArg(repo) + L" " + args, repo, timeoutMs, out, &code)) return false;
    return code == 0;
}

std::set<std::wstring> SplitNul(const std::wstring& text) {
    std::set<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : text) {
        if (c == L'\0' || c == L'\n') { if (!cur.empty()) out.insert(cur); cur.clear(); }
        else if (c != L'\r') cur += c;
    }
    if (!cur.empty()) out.insert(cur);
    return out;
}

bool HasRecycleBin(const std::wstring& path) {
    if (path.size() < 3 || path[1] != L':') return false;
    const std::wstring root = path.substr(0, 3);
    if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) return false;
    SHQUERYRBINFO info = { sizeof(info) };
    return SUCCEEDED(SHQueryRecycleBinW(root.c_str(), &info));
}
} // namespace

std::wstring Root() {
    {
        std::lock_guard lock(g_rootMutex);
        if (!g_testRoot.empty()) return g_testRoot;
    }
    return Util::GetLocalDataDir() + L"\\checkpoints";
}

void SetRootForTest(const std::wstring& root) {
    std::lock_guard lock(g_rootMutex);
    g_testRoot = root;
}

std::wstring NewTaskId(const std::wstring& chat, int turn) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[64];
    swprintf_s(buf, L"%04d%02d%02d-%02d%02d%02d-", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring tag;
    for (wchar_t c : chat) if (iswalnum(c) && tag.size() < 8) tag += c;
    if (tag.empty()) tag = L"chat";
    return buf + tag + L"-" + std::to_wstring(turn);
}

bool SaveFile(const std::wstring& task, const std::wstring& file, std::wstring& error) {
    std::lock_guard lock(g_mutex);
    const std::wstring dir = TaskDir(task);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto entries = ReadManifest(dir);
    const std::wstring want = Util::ToLowerW(file);
    for (const auto& e : entries) if (e.kind == L'F' && Util::ToLowerW(e.c) == want) return true;   // already saved in this task
    const std::wstring index = std::to_wstring(entries.size() + 1);
    const DWORD a = GetFileAttributesW(file.c_str());
    const bool exists = a != INVALID_FILE_ATTRIBUTES;
    if (exists && (a & FILE_ATTRIBUTE_DIRECTORY)) { error = L"it's a folder"; return false; }
    if (exists && !CopyFileW(file.c_str(), (dir + L"\\" + index + L".bak").c_str(), FALSE)) {
        error = L"couldn't save a copy first (error " + std::to_wstring(GetLastError()) + L"), so nothing was changed";
        return false;
    }
    if (!Append(dir, L"F\t" + index + L"\t" + (exists ? L"1" : L"0") + L"\t" + file)) {
        error = L"couldn't write the checkpoint list, so nothing was changed";
        return false;
    }
    return true;
}

bool SaveRepo(const std::wstring& task, const std::wstring& repoRoot, std::wstring& error) {
    std::wstring head, stash, untracked;
    if (!Git(repoRoot, L"rev-parse HEAD", head)) { error = L"git isn't available here"; return false; }
    head = Util::TrimW(head);
    if (!Git(repoRoot, L"stash create", stash)) { error = L"git stash create failed"; return false; }
    stash = Util::TrimW(stash);   // empty when nothing was changed
    if (!Git(repoRoot, L"ls-files --others --exclude-standard", untracked)) { error = L"git ls-files failed"; return false; }
    std::lock_guard lock(g_mutex);
    const std::wstring dir = TaskDir(task);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::wstring listName = L"untracked-" + std::to_wstring(ReadManifest(dir).size() + 1) + L".txt";
    {
        std::ofstream out(dir + L"\\" + listName, std::ios::binary);
        out << Util::ToUtf8(untracked);
    }
    if (!Append(dir, L"G\t" + repoRoot + L"\t" + head + L"\t" + (stash.empty() ? L"-" : stash) + L"\t" + listName)) {
        error = L"couldn't write the checkpoint list";
        return false;
    }
    return true;
}

bool HasCheckpoints(const std::wstring& task) {
    std::lock_guard lock(g_mutex);
    return !ReadManifest(TaskDir(task)).empty();
}

bool WasUndone(const std::wstring& task) {
    return GetFileAttributesW((TaskDir(task) + L"\\undone").c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring UndoReport::Summary() const {
    std::wstring s;
    if (restored) s += L"put back " + std::to_wstring(restored) + L" file" + (restored == 1 ? L"" : L"s");
    if (removed) s += (s.empty() ? L"" : L", ") + std::wstring(L"moved ") + std::to_wstring(removed) + L" new file" + (removed == 1 ? L"" : L"s") + L" to the Recycle Bin";
    if (s.empty()) s = L"nothing needed changing";
    if (!problems.empty()) {
        s += L". Not undone: ";
        for (size_t i = 0; i < problems.size() && i < 5; ++i) s += (i ? L"; " : L"") + problems[i];
    }
    return s;
}

UndoReport Undo(const std::wstring& task) {
    UndoReport r;
    std::vector<Entry> entries;
    std::wstring dir;
    {
        std::lock_guard lock(g_mutex);
        dir = TaskDir(task);
        entries = ReadManifest(dir);
    }
    if (WasUndone(task)) { r.problems.push_back(L"this task was already undone"); return r; }
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        const Entry& e = *it;
        if (e.kind == L'F') {
            const std::wstring& path = e.c;
            if (e.b == L"1") {
                std::error_code ec;
                fs::create_directories(fs::path(path).parent_path(), ec);
                SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
                if (CopyFileW((dir + L"\\" + e.a + L".bak").c_str(), path.c_str(), FALSE)) ++r.restored;
                else r.problems.push_back(fs::path(path).filename().wstring() + L" (error " + std::to_wstring(GetLastError()) + L")");
            } else if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring err;
                if (Recycle(path, err)) ++r.removed;
                else r.problems.push_back(fs::path(path).filename().wstring() + L" (" + err + L")");
            }
        } else if (e.kind == L'G') {
            const std::wstring& repo = e.a;
            std::wstring head;
            if (!Git(repo, L"rev-parse HEAD", head)) { r.problems.push_back(L"the command's changes (git isn't available)"); continue; }
            if (Util::TrimW(head) != e.b) {
                r.problems.push_back(L"the command's changes: it made commits or switched branches (git log shows them)");
                continue;
            }
            const std::wstring source = e.c == L"-" ? e.b : e.c;
            std::wstring out;
            if (!Git(repo, L"restore --source=" + source + L" --worktree -- .", out, 60000)) {
                r.problems.push_back(L"the command's changes (git restore failed: " + Util::TrimW(out).substr(0, 120) + L")");
                continue;
            }
            ++r.restored;
            // files the command made that git doesn't ignore: to the Recycle Bin
            std::ifstream in(dir + L"\\" + e.d, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            const auto before = SplitNul(Util::ToWide(ss.str()));
            std::wstring nowText;
            if (Git(repo, L"ls-files --others --exclude-standard", nowText)) {
                for (const auto& rel : SplitNul(nowText)) {
                    if (before.count(rel)) continue;
                    std::wstring p = repo + L"\\" + rel;
                    for (auto& c : p) if (c == L'/') c = L'\\';
                    std::wstring err;
                    if (Recycle(p, err)) ++r.removed;
                    else r.problems.push_back(rel + L" (" + err + L")");
                }
            }
        }
    }
    std::ofstream(dir + L"\\undone") << "1";
    return r;
}

void Prune(int maxDays, unsigned long long maxBytes) {
    std::error_code ec;
    const std::wstring root = Root();
    if (!fs::is_directory(root, ec)) return;
    struct Task { fs::path path; fs::file_time_type time; unsigned long long bytes = 0; };
    std::vector<Task> tasks;
    for (const auto& d : fs::directory_iterator(root, ec)) {
        if (!d.is_directory(ec) || d.is_symlink(ec)) continue;
        Task t{ d.path(), d.last_write_time(ec) };
        for (const auto& f : fs::directory_iterator(d.path(), ec)) if (f.is_regular_file(ec)) t.bytes += f.file_size(ec);
        tasks.push_back(std::move(t));
    }
    std::sort(tasks.begin(), tasks.end(), [](const Task& a, const Task& b) { return a.time > b.time; });   // newest first
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24 * maxDays);
    unsigned long long kept = 0;
    for (const auto& t : tasks) {
        kept += t.bytes;
        if (t.time < cutoff || kept > maxBytes) fs::remove_all(t.path, ec);   // only our own copies, never the user's files
    }
}

bool Recycle(const std::wstring& path, std::wstring& error) {
    {
        // tests: their files in the temp folder are deleted, so the user's Recycle Bin doesn't fill with test files
        std::lock_guard lock(g_rootMutex);
        std::error_code ec;
        std::wstring temp = fs::temp_directory_path(ec).wstring();
        wchar_t longTemp[MAX_PATH] = {};
        if (const DWORD n = GetLongPathNameW(temp.c_str(), longTemp, MAX_PATH); n > 0 && n < MAX_PATH) temp = longTemp;   // TEMP is often 8.3
        temp = Util::ToLowerW(temp);
        if (!g_testRoot.empty() && !temp.empty() && Util::ToLowerW(path).rfind(temp, 0) == 0) {
            if (DeleteFileW(path.c_str())) return true;
            error = L"couldn't delete the test file";
            return false;
        }
    }
    if (!HasRecycleBin(path)) { error = L"that drive has no Recycle Bin, and the AI never deletes permanently"; return false; }
    std::wstring from = path;
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    const int rc = SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) { error = L"Windows refused (code " + std::to_wstring(rc) + L")"; return false; }
    return true;
}

} // namespace Wincast::Engine::Checkpoints
