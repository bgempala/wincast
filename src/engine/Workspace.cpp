#include "engine/Workspace.h"
#include "engine/FileOps.h"
#include "Config.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>

namespace Wincast::Engine::Workspace {

namespace {
std::mutex g_mutex;
std::vector<Project> g_test;

std::wstring Lower(const std::wstring& s) { return Util::ToLowerW(s); }

std::wstring StripSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    return p;
}

std::wstring FullPath(const std::wstring& path) {
    wchar_t buf[4096];
    const DWORD n = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buf)), buf, nullptr);
    if (n == 0 || n >= std::size(buf)) return {};
    std::wstring out(buf, n);
    for (auto& c : out) if (c == L'/') c = L'\\';
    return StripSlash(out);
}

// The final path of an existing file or folder (links followed)
std::wstring FinalPath(const std::wstring& existing) {
    HANDLE h = CreateFileW(existing.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    wchar_t buf[4096];
    const DWORD n = GetFinalPathNameByHandleW(h, buf, static_cast<DWORD>(std::size(buf)), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (n == 0 || n >= std::size(buf)) return {};
    std::wstring out(buf, n);
    if (out.rfind(L"\\\\?\\UNC\\", 0) == 0) return {};   // a network share
    if (out.rfind(L"\\\\?\\", 0) == 0) out = out.substr(4);
    return StripSlash(out);
}

bool IsUnderOrSame(const std::wstring& path, const std::wstring& root) {
    const std::wstring p = Lower(path), r = Lower(root);
    if (p == r) return true;
    return p.size() > r.size() && p.compare(0, r.size(), r) == 0 && (p[r.size()] == L'\\' || r.back() == L'\\');
}
} // namespace

std::wstring RealPath(const std::wstring& path) {
    std::wstring p = Util::TrimW(path);
    while (p.size() >= 2 && ((p.front() == L'"' && p.back() == L'"') || (p.front() == L'\'' && p.back() == L'\''))) p = p.substr(1, p.size() - 2);
    if (p.empty()) return {};
    for (auto& c : p) if (c == L'/') c = L'\\';
    if (p.rfind(L"\\\\", 0) == 0) return {};   // UNC and \\?\ paths
    if (!(p.size() >= 3 && iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\')) return {};
    const std::wstring full = FullPath(p);
    if (full.empty()) return {};
    // Follow links in the deepest part that exists; the rest (a file about to be made) is appended as written
    std::wstring existing = full, rest;
    for (int i = 0; i < 256 && GetFileAttributesW(existing.c_str()) == INVALID_FILE_ATTRIBUTES; ++i) {
        const size_t slash = existing.find_last_of(L'\\');
        if (slash == std::wstring::npos || slash < 2) return {};
        rest = existing.substr(slash) + rest;
        existing = existing.substr(0, slash);
        if (existing.size() == 2) existing += L'\\';
    }
    const std::wstring real = FinalPath(existing);
    if (real.empty()) return {};
    std::wstring out = StripSlash(real) + rest;
    if (out.size() >= 2 && out[1] == L':') out[0] = static_cast<wchar_t>(towupper(out[0]));
    return out;
}

void SetForTest(std::vector<Project> projects) {
    std::lock_guard lock(g_mutex);
    g_test = std::move(projects);
}

std::vector<Project> All() {
    {
        std::lock_guard lock(g_mutex);
        if (!g_test.empty()) return g_test;
    }
    std::vector<Project> out;
    for (const auto& p : ConfigManager::Instance().GetConfig().aiProjects) {
        const std::wstring real = RealPath(p.path);
        const DWORD a = real.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(real.c_str());
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY) || real.size() <= 3) continue;   // never a whole drive
        Project pr;
        pr.path = real;
        pr.name = real.substr(real.find_last_of(L'\\') + 1);
        pr.commands = p.commands;
        out.push_back(std::move(pr));
    }
    return out;
}

bool Any() { return !All().empty(); }

std::optional<Project> Find(const std::wstring& path) {
    const std::wstring real = RealPath(path);
    if (real.empty()) return std::nullopt;
    std::optional<Project> best;
    for (const auto& p : All()) {   // the deepest project wins (a project inside another)
        if (IsUnderOrSame(real, p.path) && (!best || p.path.size() > best->path.size())) best = p;
    }
    return best;
}

std::optional<Project> ByName(const std::wstring& nameOrPath) {
    const std::wstring want = Lower(Util::TrimW(nameOrPath));
    if (want.empty()) return std::nullopt;
    for (const auto& p : All()) if (Lower(p.name) == want) return p;
    if (auto p = Find(nameOrPath)) return p;
    for (const auto& p : All()) if (Lower(p.name).find(want) != std::wstring::npos) return p;
    return std::nullopt;
}

std::wstring Resolve(const std::wstring& arg, const std::wstring& root) {
    std::wstring p = Util::TrimW(arg);
    while (p.size() >= 2 && ((p.front() == L'"' && p.back() == L'"') || (p.front() == L'\'' && p.back() == L'\''))) p = p.substr(1, p.size() - 2);
    for (auto& c : p) if (c == L'/') c = L'\\';
    const bool absolute = (p.size() >= 3 && iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\') || p.rfind(L"\\\\", 0) == 0;
    if (absolute) return p;
    if (root.empty()) return {};
    if (p.empty() || p == L".") return root;
    if (p.rfind(L".\\", 0) == 0) p = p.substr(2);
    return root + L"\\" + p;
}

std::wstring Forbidden(const std::wstring& realPath, bool write) {
    const std::wstring l = Lower(realPath) + L"\\";
    if (l.find(L"\\.git\\") != std::wstring::npos) {
        // reading .git internals is allowed only for the plain-text files that help (HEAD, config without secrets is
        // still config): keep it simple, git status / log through commands is the way
        return L"it's inside .git (the repository's own data); use git commands instead";
    }
    if (const FileOps::Check c = FileOps::CanRead(realPath); !c.ok) return c.reason;
    // Wincast's own data and program folder
    wchar_t buf[MAX_PATH] = {};
    for (const wchar_t* var : { L"APPDATA", L"LOCALAPPDATA" }) {
        const DWORD n = GetEnvironmentVariableW(var, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH && l.find(Lower(std::wstring(buf, n)) + L"\\wincast\\") == 0) return L"it's Wincast's own data";
    }
    if (write) {
        const std::wstring exe = Lower(StripSlash(Util::GetExeDir())) + L"\\";
        if (!exe.empty() && l.find(exe) == 0) return L"it's where Wincast itself is installed";
    }
    return {};
}

bool IsSkippedDir(const std::wstring& name) {
    static const std::set<std::wstring> skip = { L".git", L".hg", L".svn", L"node_modules", L"build", L"out", L"bin", L"obj", L".vs", L".vscode-test",
                                                 L"dist", L"target", L"__pycache__", L".venv", L"venv", L".mypy_cache", L".pytest_cache",
                                                 L".next", L".nuxt", L".gradle", L".idea", L"coverage", L".cache", L".turbo", L".wrangler" };
    return skip.count(Lower(name)) > 0;
}

std::wstring Instructions(const std::wstring& root, std::wstring* fileName) {
    for (const wchar_t* name : { L"WINCAST.md", L"AGENTS.md", L"CLAUDE.md" }) {
        const std::wstring path = root + L"\\" + name;
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        std::string bytes(16384, '\0');
        in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        bytes.resize(static_cast<size_t>(in.gcount()));
        if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF) bytes = bytes.substr(3);
        if (fileName) *fileName = name;
        return Util::ToWide(bytes);
    }
    return {};
}

} // namespace Wincast::Engine::Workspace
