#include "engine/FileOps.h"
#include "engine/Sandbox.h"
#include "Config.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace Wincast::Engine::FileOps {

using Json = Util::JsonValue;

namespace {

std::mutex g_rootsMutex;
std::vector<std::wstring> g_extraRoots;
std::mutex g_journalMutex;

std::wstring Lower(const std::wstring& s) { return Util::ToLowerW(s); }

std::wstring KnownFolder(const KNOWNFOLDERID& id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) out = p;
    CoTaskMemFree(p);
    return out;
}

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return n > 0 && n < std::size(buf) ? std::wstring(buf, n) : std::wstring();
}

std::wstring StripSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    return p;
}

std::wstring ParentOf(const std::wstring& p) {
    const size_t slash = p.find_last_of(L'\\');
    if (slash == std::wstring::npos) return {};
    if (slash == 2 && p.size() > 1 && p[1] == L':') return p.substr(0, 3);   // "C:\"
    return p.substr(0, slash);
}

std::wstring NameOf(const std::wstring& p) {
    const size_t slash = p.find_last_of(L'\\');
    return slash == std::wstring::npos ? p : p.substr(slash + 1);
}

std::wstring ExtOf(const std::wstring& p) {
    const std::wstring name = NameOf(p);
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos || dot == 0 ? std::wstring() : Lower(name.substr(dot));
}

bool IsUnder(const std::wstring& pathLower, const std::wstring& rootLower) {
    if (rootLower.empty()) return false;
    if (pathLower == rootLower) return true;
    const std::wstring root = rootLower.back() == L'\\' ? rootLower : rootLower + L'\\';
    return pathLower.size() > root.size() && pathLower.compare(0, root.size(), root) == 0;
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool IsDir(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// Symbolic links and junctions point somewhere else: never act through them. (OneDrive's cloud placeholders are
// reparse points too, but not "name surrogates", so they stay usable.)
bool IsLink(const std::wstring& p) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(p.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);
}

std::wstring VolumeOf(std::wstring p) {
    while (!p.empty() && !Exists(p)) p = ParentOf(p);
    wchar_t vol[MAX_PATH] = {};
    if (p.empty() || !GetVolumePathNameW(p.c_str(), vol, MAX_PATH)) return {};
    return Lower(vol);
}

long long FileTimeToUnix(const FILETIME& ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return static_cast<long long>(u.QuadPart / 10000000ull) - 11644473600ll;
}

std::wstring Plural(size_t n, const wchar_t* one, const wchar_t* many) {
    return std::to_wstring(n) + L" " + (n == 1 ? one : many);
}

const std::set<std::wstring>& RunnableExtensions() {
    static const std::set<std::wstring> s = {
        L".exe", L".com", L".bat", L".cmd", L".ps1", L".psm1", L".vbs", L".vbe", L".js", L".jse", L".wsf", L".wsh", L".msi", L".msp",
        L".lnk", L".url", L".scr", L".pif", L".reg", L".hta", L".cpl", L".msc", L".jar", L".py", L".pyw", L".sh", L".dll", L".sys",
        L".appref-ms", L".settingcontent-ms", L".library-ms", L".scf", L".inf",
    };
    return s;
}

} // namespace

// ---- Kinds ---------------------------------------------------------------------------------------------------------

Kind KindOf(const std::wstring& path, bool isFolder) {
    if (isFolder) return Kind::Folder;
    const std::wstring ext = ExtOf(path);
    if (MediaProbe::IsVideoExtension(ext)) return Kind::Video;
    if (MediaProbe::IsImageExtension(ext) || ext == L".svg" || ext == L".ico" || ext == L".psd") return Kind::Image;
    static const std::set<std::wstring> audio = { L".mp3", L".wav", L".flac", L".m4a", L".aac", L".ogg", L".opus", L".wma", L".aiff", L".aif", L".mid" };
    static const std::set<std::wstring> docs = { L".pdf", L".doc", L".docx", L".xls", L".xlsx", L".ppt", L".pptx", L".txt", L".md", L".rtf", L".odt",
                                                 L".ods", L".odp", L".csv", L".epub", L".pages", L".numbers", L".key" };
    static const std::set<std::wstring> archives = { L".zip", L".rar", L".7z", L".tar", L".gz", L".bz2", L".xz", L".iso", L".tgz" };
    static const std::set<std::wstring> programs = { L".exe", L".msi", L".msix", L".appx", L".msixbundle", L".appxbundle" };
    if (audio.count(ext)) return Kind::Audio;
    if (docs.count(ext)) return Kind::Document;
    if (archives.count(ext)) return Kind::Archive;
    if (programs.count(ext)) return Kind::Program;
    return Kind::Other;
}

Kind KindFromWord(const std::wstring& word) {
    std::wstring w = Lower(Util::TrimW(word));
    if (w.empty() || w == L"any" || w == L"all" || w == L"files" || w == L"everything") return Kind::Any;
    if (!w.empty() && w.back() == L's' && w != L"music") w.pop_back();
    static const std::map<std::wstring, Kind> words = {
        { L"video", Kind::Video }, { L"movie", Kind::Video }, { L"clip", Kind::Video }, { L"footage", Kind::Video },
        { L"image", Kind::Image }, { L"photo", Kind::Image }, { L"picture", Kind::Image }, { L"pic", Kind::Image }, { L"screenshot", Kind::Image },
        { L"audio", Kind::Audio }, { L"music", Kind::Audio }, { L"song", Kind::Audio }, { L"sound", Kind::Audio },
        { L"document", Kind::Document }, { L"doc", Kind::Document }, { L"pdf", Kind::Document },
        { L"archive", Kind::Archive }, { L"zip", Kind::Archive },
        { L"program", Kind::Program }, { L"installer", Kind::Program }, { L"app", Kind::Program },
        { L"folder", Kind::Folder }, { L"directorie", Kind::Folder }, { L"directory", Kind::Folder },
        { L"other", Kind::Other },
    };
    auto it = words.find(w);
    return it == words.end() ? Kind::Any : it->second;
}

const wchar_t* KindLabel(Kind kind) {
    switch (kind) {
        case Kind::Video: return L"Videos";
        case Kind::Image: return L"Images";
        case Kind::Audio: return L"Music";
        case Kind::Document: return L"Documents";
        case Kind::Archive: return L"Archives";
        case Kind::Program: return L"Programs";
        case Kind::Folder: return L"Folders";
        case Kind::Other: return L"Other";
        default: return L"Files";
    }
}

// ---- Guardrails ------------------------------------------------------------------------------------------------------

std::vector<std::wstring> PersonalRoots() {
    std::vector<std::wstring> roots;
    auto add = [&](const std::wstring& p) {
        const std::wstring s = StripSlash(p);
        if (s.size() < 4) return;   // never a whole drive
        for (const auto& r : roots) if (Lower(r) == Lower(s)) return;
        roots.push_back(s);
    };
    for (const KNOWNFOLDERID* id : { &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures,
                                     &FOLDERID_Videos, &FOLDERID_Music }) {
        add(KnownFolder(*id));
    }
    for (const wchar_t* v : { L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial" }) add(Env(v));
    std::vector<std::wstring> extra = ConfigManager::Instance().GetConfig().aiFolders;   // Settings › AI
    {
        std::lock_guard lock(g_rootsMutex);
        extra.insert(extra.end(), g_extraRoots.begin(), g_extraRoots.end());
    }
    for (const auto& r : extra) {
        const std::wstring n = Normalize(r);
        // An extra folder still can't be a system or program folder or a repository
        if (n.size() >= 4 && IsDir(n)) add(n);
    }
    return roots;
}

void SetExtraRoots(std::vector<std::wstring> folders) {
    std::lock_guard lock(g_rootsMutex);
    g_extraRoots = std::move(folders);
}

std::wstring Normalize(const std::wstring& input) {
    std::wstring p = Util::TrimW(input);
    while (p.size() >= 2 && ((p.front() == L'"' && p.back() == L'"') || (p.front() == L'\'' && p.back() == L'\''))) p = Util::TrimW(p.substr(1, p.size() - 2));
    if (p.empty()) return {};
    for (auto& c : p) if (c == L'/') c = L'\\';
    if (p.rfind(L"\\\\", 0) == 0) return {};   // network shares and \\?\ device paths: not supported
    if (p == L"~" || p.rfind(L"~\\", 0) == 0) p = Env(L"USERPROFILE") + p.substr(1);
    if (p.find(L'%') != std::wstring::npos) {
        wchar_t buf[4096];
        const DWORD n = ExpandEnvironmentStringsW(p.c_str(), buf, static_cast<DWORD>(std::size(buf)));
        if (n > 0 && n <= std::size(buf)) p.assign(buf, n - 1);
    }
    const bool absolute = p.size() >= 3 && iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\';
    if (!absolute) {
        if (p.size() == 2 && iswalpha(p[0]) && p[1] == L':') {
            p += L'\\';
        } else {
            // "Downloads", "my videos\clips", "Desktop": a personal folder by name
            const size_t slash = p.find(L'\\');
            std::wstring head = Lower(slash == std::wstring::npos ? p : p.substr(0, slash));
            const std::wstring tail = slash == std::wstring::npos ? std::wstring() : p.substr(slash);
            if (head.rfind(L"my ", 0) == 0) head = head.substr(3);
            static const std::map<std::wstring, const KNOWNFOLDERID*> names = {
                { L"desktop", &FOLDERID_Desktop }, { L"documents", &FOLDERID_Documents }, { L"document", &FOLDERID_Documents },
                { L"downloads", &FOLDERID_Downloads }, { L"download", &FOLDERID_Downloads }, { L"pictures", &FOLDERID_Pictures },
                { L"photos", &FOLDERID_Pictures }, { L"videos", &FOLDERID_Videos }, { L"video", &FOLDERID_Videos },
                { L"music", &FOLDERID_Music },
            };
            auto it = names.find(head);
            if (it != names.end()) p = KnownFolder(*it->second) + tail;
            else if (head == L"home" || head == L"user folder" || head == L"profile") p = Env(L"USERPROFILE") + tail;
            else return {};
        }
    }
    wchar_t full[4096];
    const DWORD n = GetFullPathNameW(p.c_str(), static_cast<DWORD>(std::size(full)), full, nullptr);
    if (n == 0 || n >= std::size(full)) return {};
    std::wstring out = StripSlash(std::wstring(full, n));
    if (out.size() >= 2 && out[1] == L':') out[0] = static_cast<wchar_t>(towupper(out[0]));
    return out;
}

Check CanRead(const std::wstring& path) {
    const std::wstring p = Normalize(path);
    if (p.empty()) return { false, L"that isn't a file path on this PC" };
    const std::wstring l = Lower(p) + L"\\";
    static const wchar_t* folders[] = {
        L"\\.ssh\\", L"\\.gnupg\\", L"\\.aws\\", L"\\.azure\\", L"\\.kube\\", L"\\.docker\\", L"\\.config\\gh\\",
        L"\\microsoft\\credentials\\", L"\\microsoft\\protect\\", L"\\microsoft\\vault\\", L"\\microsoft\\crypto\\",
        L"\\user data\\", L"\\firefox\\profiles\\", L"\\windows\\system32\\config\\", L"\\.password-store\\",
        L"\\bitwarden\\", L"\\1password\\", L"\\keepass", L"\\wincast\\keys.dat\\",
    };
    for (const wchar_t* f : folders) {
        if (l.find(f) != std::wstring::npos) return { false, L"it's a key, password or browser data store" };
    }
    const std::wstring name = Lower(NameOf(p));
    static const std::set<std::wstring> names = { L".env", L".git-credentials", L".netrc", L"_netrc", L".npmrc", L".pypirc", L"id_rsa",
                                                  L"id_ed25519", L"id_ecdsa", L"id_dsa", L"credentials", L"credentials.json", L"secrets.json",
                                                  L"keys.dat", L"login data", L"cookies" };
    if (names.count(name) || name.rfind(L".env.", 0) == 0) return { false, L"it holds keys or passwords" };
    static const std::set<std::wstring> exts = { L".pem", L".key", L".pfx", L".p12", L".kdbx", L".kdb", L".ppk", L".keystore", L".jks", L".asc", L".gpg" };
    if (exts.count(ExtOf(p))) return { false, L"it holds keys or passwords" };
    return {};
}

bool IsInsideRepository(const std::wstring& path, std::wstring* repoRoot) {
    std::wstring dir = Normalize(path);
    if (dir.empty()) return false;
    if (!IsDir(dir)) dir = ParentOf(dir);
    for (int depth = 0; !dir.empty() && depth < 64; ++depth) {
        for (const wchar_t* marker : { L"\\.git", L"\\.hg", L"\\.svn" }) {
            const std::wstring probe = (dir.back() == L'\\' ? dir.substr(0, dir.size() - 1) : dir) + marker;
            if (Exists(probe)) {
                if (repoRoot) *repoRoot = dir;
                return true;
            }
        }
        const std::wstring parent = ParentOf(dir);
        if (parent == dir) break;
        dir = parent;
    }
    return false;
}

Check CanChange(const std::wstring& path, bool asDestination) {
    const std::wstring p = Normalize(path);
    if (p.empty()) return { false, L"that isn't a folder or file path on this PC" };
    const std::wstring l = Lower(p);
    if (p.size() <= 3) return { false, L"it's a whole drive" };

    // System and program folders, app data, Wincast itself
    std::vector<std::wstring> system = { Env(L"WINDIR"), Env(L"ProgramFiles"), Env(L"ProgramFiles(x86)"), Env(L"ProgramW6432"),
                                         Env(L"ProgramData"), Env(L"LOCALAPPDATA"), Env(L"APPDATA"), Util::GetExeDir() };
    const std::wstring profile = Env(L"USERPROFILE");
    if (!profile.empty()) system.push_back(profile + L"\\AppData");
    for (const auto& s : system) {
        if (!s.empty() && IsUnder(l, Lower(StripSlash(s)))) return { false, L"it's in a system, program or app-data folder" };
    }
    if (l.find(L"\\$recycle.bin") != std::wstring::npos || l.find(L"\\system volume information") != std::wstring::npos)
        return { false, L"it's a system folder" };

    std::wstring repo;
    if (IsInsideRepository(p, &repo)) return { false, L"it's inside a code repository (" + repo + L"), which the AI never changes" };

    // Must sit in a personal folder (or be one, when it is where things go)
    bool inside = false;
    for (const auto& root : PersonalRoots()) {
        const std::wstring r = Lower(root);
        if (l == r) {
            if (asDestination) { inside = true; break; }
            return { false, L"it's one of your main personal folders" };
        }
        if (IsUnder(l, r)) { inside = true; break; }
    }
    if (!inside) return { false, L"it's outside your personal folders (Desktop, Documents, Downloads, Pictures, Videos, Music, OneDrive and the folders added in Settings › AI)" };

    // No links on the way: a junction inside Documents could lead anywhere
    for (std::wstring cur = p; cur.size() > 3; cur = ParentOf(cur)) {
        if (Exists(cur) && IsLink(cur)) return { false, L"it goes through a link to another place" };
    }
    return {};
}

// ---- Looking ---------------------------------------------------------------------------------------------------------

namespace {

bool NeedsMedia(const Filter& f) { return !f.orientation.empty() || f.minSeconds >= 0 || f.maxSeconds >= 0; }

bool Matches(Entry& e, const Filter& f, bool readMedia) {
    if (f.kind == Kind::Folder) { if (!e.folder) return false; }
    else if (f.kind != Kind::Any && e.kind != f.kind) return false;
    if (!f.extensions.empty()) {
        if (e.folder) return false;
        const std::wstring ext = ExtOf(e.path);
        if (std::find(f.extensions.begin(), f.extensions.end(), ext) == f.extensions.end()) return false;
    }
    if (!f.nameContains.empty() && Lower(NameOf(e.path)).find(f.nameContains) == std::wstring::npos) return false;
    if (!e.folder) {
        const double mb = static_cast<double>(e.bytes) / (1024.0 * 1024.0);
        if (f.minMb >= 0 && mb < f.minMb) return false;
        if (f.maxMb >= 0 && mb > f.maxMb) return false;
    }
    const double ageDays = (static_cast<double>(std::time(nullptr)) - static_cast<double>(e.modified)) / 86400.0;
    if (f.olderThanDays >= 0 && ageDays < f.olderThanDays) return false;
    if (f.newerThanDays >= 0 && ageDays > f.newerThanDays) return false;
    const bool media = !e.folder && (e.kind == Kind::Video || e.kind == Kind::Image);
    if (NeedsMedia(f)) {
        if (!media) return false;
        if (!e.media.ok) e.media = MediaProbe::ProbeFile(e.path);
        if (!f.orientation.empty() && MediaProbe::Orientation(e.media) != f.orientation) return false;
        if ((f.minSeconds >= 0 || f.maxSeconds >= 0) && e.kind != Kind::Video) return false;
        if (f.minSeconds >= 0 && (e.media.seconds <= 0 || e.media.seconds < f.minSeconds)) return false;
        if (f.maxSeconds >= 0 && (e.media.seconds <= 0 || e.media.seconds > f.maxSeconds)) return false;
    } else if (readMedia && media && !e.media.ok) {
        e.media = MediaProbe::ProbeFile(e.path);
    }
    return true;
}

// Everything under `folder` (hidden, system and linked items skipped). Folders are returned as items only when
// `includeFolders`.
void Collect(const std::wstring& folder, const Filter& filter, bool includeFolders, bool readMedia, int depth,
             std::vector<Entry>& out, size_t& scanned, size_t limit) {
    if (scanned > 50000 || out.size() >= limit) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> subfolders;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        const bool link = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);
        if (link) continue;
        ++scanned;
        Entry e;
        e.path = folder + L"\\" + name;
        e.folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.bytes = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        e.modified = FileTimeToUnix(fd.ftLastWriteTime);
        e.kind = KindOf(e.path, e.folder);
        if (e.folder && filter.recursive && depth < 4) subfolders.push_back(e.path);
        if (e.folder && !includeFolders) continue;
        if (Matches(e, filter, readMedia)) out.push_back(std::move(e));
    } while (out.size() < limit && FindNextFileW(h, &fd));
    FindClose(h);
    for (const auto& sub : subfolders) Collect(sub, filter, includeFolders, readMedia, depth + 1, out, scanned, limit);
}

void SortEntries(std::vector<Entry>& v, const std::wstring& by) {
    std::stable_sort(v.begin(), v.end(), [&](const Entry& a, const Entry& b) {
        if (by == L"largest" || by == L"smallest") {
            if (a.folder != b.folder) return !a.folder;   // sizes are about files: folders after them
            if (a.bytes != b.bytes) return by == L"largest" ? a.bytes > b.bytes : a.bytes < b.bytes;
        } else if (by == L"newest" || by == L"oldest") {
            if (a.modified != b.modified) return by == L"newest" ? a.modified > b.modified : a.modified < b.modified;
        } else if (a.folder != b.folder) {
            return a.folder;
        }
        return _wcsicmp(a.path.c_str(), b.path.c_str()) < 0;
    });
}

} // namespace

Listing List(const std::wstring& folder, const Filter& filter, size_t maxEntries, bool readMedia) {
    Listing out;
    const std::wstring dir = Normalize(folder);
    if (dir.empty() || !IsDir(dir)) { out.error = L"There's no folder “" + folder + L"”."; return out; }
    std::vector<Entry> all;
    const bool includeFolders = filter.kind == Kind::Any || filter.kind == Kind::Folder;
    Collect(dir, filter, includeFolders && filter.extensions.empty() && !NeedsMedia(filter), false, 0, all, out.scanned, 20000);
    out.matched = all.size();
    out.scanLimitHit = all.size() >= 20000 || out.scanned > 50000;
    for (const auto& e : all) {
        ++out.kindCounts[e.kind];
        if (!e.folder) out.totalBytes += e.bytes;
    }
    SortEntries(all, filter.sortBy);
    if (all.size() > maxEntries) all.resize(maxEntries);
    if (readMedia) {
        for (auto& e : all) {
            if (!e.folder && (e.kind == Kind::Video || e.kind == Kind::Image) && !e.media.ok) e.media = MediaProbe::ProbeFile(e.path);
        }
    }
    out.entries = std::move(all);
    return out;
}

// ---- Plans -----------------------------------------------------------------------------------------------------------

size_t Plan::Items() const {
    size_t n = 0;
    for (const auto& op : ops) if (op.type != Op::Type::CreateFolder) ++n;
    return n;
}

bool Plan::MovesFolders() const {
    return std::any_of(ops.begin(), ops.end(), [](const Op& o) { return o.type == Op::Type::Move && o.folder; });
}

namespace {

// Resolves where things go: a name inside `base`, or a full path / personal folder name.
std::wstring ResolveDestination(const std::wstring& base, const std::wstring& to) {
    std::wstring t = Util::TrimW(to);
    for (auto& c : t) if (c == L'/') c = L'\\';
    const bool absolute = (t.size() >= 2 && t[1] == L':') || t.rfind(L"~", 0) == 0 || t.find(L'%') != std::wstring::npos;
    if (absolute) return Normalize(t);
    // A bare personal folder name ("Downloads") means that folder, unless such a subfolder exists in `base`
    if (!base.empty()) {
        std::wstring rel;
        for (const auto& part : Util::SplitW(t, L'\\')) {
            const std::wstring clean = SafeFolderName(part);
            if (clean.empty() || clean == L"..") continue;
            rel += (rel.empty() ? L"" : L"\\") + clean;
        }
        if (rel.empty()) return {};
        const std::wstring inside = base + L"\\" + rel;
        if (IsDir(inside)) return inside;
        const std::wstring named = Normalize(t);
        if (!named.empty() && IsDir(named) && t.find(L'\\') == std::wstring::npos) return named;
        return inside;
    }
    return Normalize(t);
}

// Adds the folders that have to be made for `dir` to exist (outermost first).
void AddFolderOps(Plan& plan, const std::wstring& dir, std::set<std::wstring>& made) {
    std::vector<std::wstring> missing;
    for (std::wstring cur = dir; cur.size() > 3 && !IsDir(cur); cur = ParentOf(cur)) missing.push_back(cur);
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        if (made.insert(Lower(*it)).second) {
            Op op;
            op.type = Op::Type::CreateFolder;
            op.to = *it;
            op.folder = true;
            plan.ops.push_back(op);
        }
    }
}

struct Builder {
    Plan plan;
    std::set<std::wstring> made;
    std::map<std::wstring, size_t> perDestination;   // destination folder name -> items
    size_t skippedSame = 0, blocked = 0, otherDrive = 0;
    std::wstring firstBlock;

    bool AddMove(const Entry& e, const std::wstring& toDir) {
        const std::wstring from = e.path;
        const std::wstring fl = Lower(from), tl = Lower(toDir);
        if (Lower(ParentOf(from)) == tl) { ++skippedSame; return false; }     // already there
        if (e.folder && IsUnder(tl, fl)) { ++skippedSame; return false; }     // a folder into itself
        Check src = CanChange(from);
        if (!src.ok) { if (firstBlock.empty()) firstBlock = NameOf(from) + L": " + src.reason; ++blocked; return false; }
        if (VolumeOf(from) != VolumeOf(toDir)) { ++otherDrive; return false; }
        AddFolderOps(plan, toDir, made);
        Op op;
        op.type = Op::Type::Move;
        op.from = from;
        op.to = toDir + L"\\" + NameOf(from);
        op.folder = e.folder;
        op.bytes = e.bytes;
        plan.ops.push_back(op);
        ++perDestination[NameOf(toDir)];
        return true;
    }

    void Finish(const wchar_t* verb, const std::wstring& emptyMessage) {
        if (plan.Items() > kMaxItemsPerPlan) {
            plan.error = L"That would change " + std::to_wstring(plan.Items()) + L" items; one step may change at most " +
                         std::to_wstring(kMaxItemsPerPlan) + L". Narrow it down (a file type, a name, a date).";
            plan.ops.clear();
            return;
        }
        if (skippedSame) plan.notes.push_back(Plural(skippedSame, L"item was", L"items were") + L" already in place");
        if (otherDrive) plan.notes.push_back(Plural(otherDrive, L"item is", L"items are") + L" on another drive (moves stay on one drive)");
        if (blocked) plan.notes.push_back(Plural(blocked, L"item was", L"items were") + L" left alone: " + firstBlock);
        if (plan.Items() == 0) {
            if (plan.error.empty()) plan.error = blocked && !skippedSame ? L"Not allowed: " + firstBlock : emptyMessage;
            plan.ops.clear();
            return;
        }
        std::wstring s = std::wstring(verb) + L" " + Plural(plan.Items(), L"item", L"items");
        if (!perDestination.empty()) {
            s += perDestination.size() == 1 ? L" into " : L": ";
            size_t shown = 0;
            for (const auto& [name, count] : perDestination) {
                if (shown == 4) { s += L", …"; break; }
                s += (shown ? L", " : L"") + (perDestination.size() == 1 ? L"“" + name + L"”" : std::to_wstring(count) + L" → " + name);
                ++shown;
            }
        }
        plan.summary = s;
    }
};

Filter FilesOnly(Filter f) {
    if (f.kind == Kind::Folder) f.kind = Kind::Any;
    return f;
}

} // namespace

Plan PlanSort(const std::wstring& folder, const std::wstring& by, const Filter& filterIn) {
    Builder b;
    const std::wstring dir = Normalize(folder);
    if (dir.empty() || !IsDir(dir)) { b.plan.error = L"There's no folder “" + folder + L"”."; return b.plan; }
    if (Check dest = CanChange(dir, true); !dest.ok) { b.plan.error = L"Not allowed: " + dest.reason + L"."; return b.plan; }
    const std::wstring how = Lower(Util::TrimW(by));
    Filter filter = FilesOnly(filterIn);
    const bool byOrientation = how.find(L"orient") != std::wstring::npos || how == L"aspect" || how == L"shape";
    if (byOrientation && filter.kind != Kind::Video && filter.kind != Kind::Image) filter.kind = Kind::Any;
    std::vector<Entry> items;
    size_t scanned = 0;
    Collect(dir, filter, false, byOrientation, 0, items, scanned, kMaxItemsPerPlan * 4);
    size_t unknownSize = 0;
    for (const auto& e : items) {
        std::wstring group;
        if (byOrientation) {
            if (e.kind != Kind::Video && e.kind != Kind::Image) continue;
            const std::wstring o = MediaProbe::Orientation(e.media);
            if (o.empty()) { ++unknownSize; continue; }
            group = o == L"vertical" ? L"Vertical" : o == L"horizontal" ? L"Horizontal" : L"Square";
        } else if (how == L"type" || how == L"kind" || how == L"category") {
            group = KindLabel(e.kind);
        } else if (how.find(L"ext") != std::wstring::npos || how == L"format") {
            std::wstring ext = ExtOf(e.path);
            group = ext.empty() ? std::wstring(L"No extension") : Util::ToLowerW(ext.substr(1));
            for (auto& c : group) c = static_cast<wchar_t>(towupper(c));
        } else if (how == L"month" || how == L"year" || how == L"date") {
            const std::time_t t = static_cast<std::time_t>(e.modified);
            std::tm local{};
            localtime_s(&local, &t);
            wchar_t buf[16];
            if (how == L"year") swprintf_s(buf, L"%04d", local.tm_year + 1900);
            else swprintf_s(buf, L"%04d-%02d", local.tm_year + 1900, local.tm_mon + 1);
            group = buf;
        } else {
            b.plan.error = L"Can't sort by “" + by + L"”. Use orientation, type, extension, month or year.";
            return b.plan;
        }
        b.AddMove(e, dir + L"\\" + group);
    }
    if (unknownSize) b.plan.notes.push_back(Plural(unknownSize, L"file was", L"files were") + L" left in place: their picture size couldn't be read");
    b.Finish(L"Move", byOrientation ? L"No videos or pictures with a readable size were found there." : L"Nothing there to sort.");
    return b.plan;
}

Plan PlanOrganize(const std::wstring& folder, const Filter& filter, const std::wstring& toFolder) {
    Builder b;
    const std::wstring dir = Normalize(folder);
    if (dir.empty() || !IsDir(dir)) { b.plan.error = L"There's no folder “" + folder + L"”."; return b.plan; }
    const std::wstring dest = ResolveDestination(dir, toFolder);
    if (dest.empty()) { b.plan.error = L"Where should they go? Put the folder name in \"to\"."; return b.plan; }
    if (Check c = CanChange(dest, true); !c.ok) { b.plan.error = L"Not allowed: " + dest + L" — " + c.reason + L"."; return b.plan; }
    std::vector<Entry> items;
    size_t scanned = 0;
    Collect(dir, filter, filter.kind == Kind::Folder, false, 0, items, scanned, kMaxItemsPerPlan * 4);
    for (const auto& e : items) {
        if (IsUnder(Lower(e.path), Lower(dest))) continue;   // already inside the destination
        b.AddMove(e, dest);
    }
    b.Finish(L"Move", L"Nothing in that folder matches.");
    return b.plan;
}

Plan PlanMove(const std::vector<std::wstring>& paths, const std::wstring& toFolder) {
    Builder b;
    if (paths.empty()) { b.plan.error = L"No files given."; return b.plan; }
    std::wstring base;
    if (const std::wstring first = Normalize(paths.front()); !first.empty()) base = ParentOf(first);
    const std::wstring dest = ResolveDestination(base, toFolder);
    if (dest.empty()) { b.plan.error = L"Where should they go? Put the folder in \"to\"."; return b.plan; }
    if (Check c = CanChange(dest, true); !c.ok) { b.plan.error = L"Not allowed: " + dest + L" — " + c.reason + L"."; return b.plan; }
    size_t missing = 0;
    for (const auto& raw : paths) {
        Entry e;
        e.path = Normalize(raw);
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (e.path.empty() || !GetFileAttributesExW(e.path.c_str(), GetFileExInfoStandard, &fad)) { ++missing; continue; }
        e.folder = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        b.AddMove(e, dest);
    }
    if (missing) b.plan.notes.push_back(Plural(missing, L"path doesn't", L"paths don't") + L" exist");
    b.Finish(L"Move", missing ? L"None of those files exist." : L"Nothing to move.");
    return b.plan;
}

Plan PlanCopy(const std::vector<std::wstring>& paths, const std::wstring& toFolder) {
    Plan plan;
    if (paths.empty()) { plan.error = L"No files given."; return plan; }
    std::wstring base;
    if (const std::wstring first = Normalize(paths.front()); !first.empty()) base = ParentOf(first);
    const std::wstring dest = ResolveDestination(base, toFolder);
    if (dest.empty()) { plan.error = L"Where should the copies go? Give a folder."; return plan; }
    if (Check c = CanChange(dest, true); !c.ok) { plan.error = L"Not allowed: " + dest + L" — " + c.reason + L"."; return plan; }
    std::set<std::wstring> made;
    uint64_t total = 0;
    size_t skipped = 0;
    std::wstring firstSkip;
    for (const auto& raw : paths) {
        const std::wstring from = Normalize(raw);
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (from.empty() || !GetFileAttributesExW(from.c_str(), GetFileExInfoStandard, &fad)) { ++skipped; if (firstSkip.empty()) firstSkip = raw + L": doesn't exist"; continue; }
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { ++skipped; if (firstSkip.empty()) firstSkip = NameOf(from) + L": folders can't be copied, only files"; continue; }
        if (Check r = CanRead(from); !r.ok) { ++skipped; if (firstSkip.empty()) firstSkip = NameOf(from) + L": " + r.reason; continue; }
        AddFolderOps(plan, dest, made);
        Op op;
        op.type = Op::Type::Copy;
        op.from = from;
        op.to = dest + L"\\" + NameOf(from);
        op.bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        total += op.bytes;
        plan.ops.push_back(op);
    }
    if (skipped) plan.notes.push_back(Plural(skipped, L"item was", L"items were") + L" skipped (" + firstSkip + L")");
    if (plan.Items() == 0) { plan.error = firstSkip.empty() ? L"Nothing to copy." : L"Nothing could be copied: " + firstSkip; plan.ops.clear(); return plan; }
    if (plan.Items() > kMaxItemsPerPlan) { plan.error = L"That's more than " + std::to_wstring(kMaxItemsPerPlan) + L" files to copy at once."; plan.ops.clear(); return plan; }
    if (total > kMaxCopyBytes) { plan.error = L"That's more than 10 GB to copy; copy it yourself in File Explorer."; plan.ops.clear(); return plan; }
    wchar_t mb[32];
    swprintf_s(mb, L"%.1f MB", static_cast<double>(total) / (1024.0 * 1024.0));
    plan.summary = L"Copy " + Plural(plan.Items(), L"file", L"files") + L" (" + mb + L") into “" + NameOf(dest) + L"”";
    return plan;
}

Plan PlanRename(const std::wstring& path, const std::wstring& newNameIn) {
    Plan plan;
    const std::wstring from = Normalize(path);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (from.empty() || !GetFileAttributesExW(from.c_str(), GetFileExInfoStandard, &fad)) { plan.error = L"There's no file or folder “" + path + L"”."; return plan; }
    if (Check c = CanChange(from); !c.ok) { plan.error = L"Not allowed: " + c.reason + L"."; return plan; }
    const bool folder = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    std::wstring name = Util::TrimW(newNameIn);
    if (name.find_first_of(L"\\/") != std::wstring::npos) name = NameOf(Normalize(name).empty() ? name : Normalize(name));
    name = SafeFolderName(name);
    if (name.empty()) { plan.error = L"That isn't a usable name."; return plan; }
    if (!folder && ExtOf(name).empty() && !ExtOf(from).empty()) name += NameOf(from).substr(NameOf(from).find_last_of(L'.'));   // "Holiday" keeps ".JPG"
    if (!folder && RunnableExtensions().count(ExtOf(name)) && !RunnableExtensions().count(ExtOf(from)))
        { plan.error = L"Renaming a file into a program or script type isn't allowed."; return plan; }
    if (name == NameOf(from)) { plan.error = L"It already has that name."; return plan; }
    Op op;
    op.type = Op::Type::Move;
    op.from = from;
    op.to = ParentOf(from) + L"\\" + name;
    op.folder = folder;
    plan.ops.push_back(op);
    plan.summary = L"Rename “" + NameOf(from) + L"” to “" + name + L"”";
    return plan;
}

Plan PlanCreateFolder(const std::wstring& path) {
    Plan plan;
    const std::wstring dir = Normalize(path);
    if (dir.empty()) { plan.error = L"Give the full path of the new folder."; return plan; }
    if (IsDir(dir)) { plan.error = L"That folder already exists."; return plan; }
    if (Check c = CanChange(dir, true); !c.ok) { plan.error = L"Not allowed: " + c.reason + L"."; return plan; }
    std::set<std::wstring> made;
    AddFolderOps(plan, dir, made);
    plan.summary = L"Create the folder “" + NameOf(dir) + L"” in " + ParentOf(dir);
    return plan;
}

Plan PlanCreateTextFile(const std::wstring& path, const std::wstring& text) {
    Plan plan;
    const std::wstring file = Normalize(path);
    if (file.empty()) { plan.error = L"Give the full path of the new file."; return plan; }
    static const std::set<std::wstring> allowed = { L".txt", L".md", L".csv", L".tsv", L".json", L".log", L".xml", L".yaml", L".yml",
                                                    L".srt", L".vtt", L".html", L".htm", L".ini", L".rtf" };
    const std::wstring ext = ExtOf(file);
    if (!allowed.count(ext)) { plan.error = L"The AI can only create text files (.txt, .md, .csv, .json, .html, .srt…), not “" + (ext.empty() ? std::wstring(L"no extension") : ext) + L"”."; return plan; }
    if (Util::ToUtf8(text).size() > kMaxTextFileBytes) { plan.error = L"That text is over 1 MB."; return plan; }
    const std::wstring parent = ParentOf(file);
    if (Check c = CanChange(parent, true); !c.ok) { plan.error = L"Not allowed: " + c.reason + L"."; return plan; }
    std::set<std::wstring> made;
    AddFolderOps(plan, parent, made);
    Op op;
    op.type = Op::Type::CreateFile;
    op.to = file;
    op.bytes = Util::ToUtf8(text).size();
    plan.ops.push_back(op);
    plan.textContent = text;
    plan.summary = L"Create “" + NameOf(file) + L"” in " + NameOf(parent) + (Exists(file) ? L" (as a new copy: a file with that name exists)" : L"");
    return plan;
}

namespace {

// A plain file that has only this one name (a hard link could share its data with a file elsewhere).
bool IsPlainSingleFile(const std::wstring& path, uint64_t& bytes) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    const bool ok = GetFileInformationByHandle(h, &info) && info.nNumberOfLinks == 1 && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    CloseHandle(h);
    bytes = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return ok;
}

// Files the sandbox made carry a low-integrity label; in the user's folders they get the normal (medium) one, so a
// later sandboxed command can't change them.
void ResetToMediumLabel(const std::wstring& path) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"S:(ML;;NW;;;ME)", SDDL_REVISION_1, &sd, nullptr)) return;
    PACL sacl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    if (GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted) && present)
        SetNamedSecurityInfoW(const_cast<wchar_t*>(path.c_str()), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, sacl);
    LocalFree(sd);
}

} // namespace

Plan PlanImport(const std::vector<std::wstring>& pathsIn, const std::wstring& workFolder, const std::wstring& toFolder) {
    Plan plan;
    if (workFolder.empty() || !Sandbox::IsInsideWorkRoot(workFolder) || !IsDir(workFolder)) {
        plan.error = L"There's no work folder yet: run_command makes one.";
        return plan;
    }
    const std::wstring dest = ResolveDestination(std::wstring(), toFolder);
    if (dest.empty()) { plan.error = L"Where should the files go? Give a folder such as Videos or a full path."; return plan; }
    if (Check c = CanChange(dest, true); !c.ok) { plan.error = L"Not allowed: " + dest + L" — " + c.reason + L"."; return plan; }

    std::vector<std::wstring> paths;
    bool all = pathsIn.empty();
    for (const auto& p : pathsIn) all = all || Util::TrimW(p) == L"*" || Util::ToLowerW(Util::TrimW(p)) == L"all";
    if (all) {
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileExW((workFolder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) paths.push_back(workFolder + L"\\" + fd.cFileName);
            } while (FindNextFileW(find, &fd) && paths.size() <= kMaxItemsPerPlan);
            FindClose(find);
        }
    } else {
        for (const auto& raw : pathsIn) {
            std::wstring p = Util::TrimW(raw);
            for (auto& c : p) if (c == L'/') c = L'\\';
            if (p.empty()) continue;
            const bool absolute = p.size() >= 2 && p[1] == L':';
            paths.push_back(absolute ? p : workFolder + L"\\" + p);
        }
    }
    std::set<std::wstring> made;
    size_t skipped = 0;
    std::wstring firstSkip;
    auto skip = [&](const std::wstring& why) { ++skipped; if (firstSkip.empty()) firstSkip = why; };
    for (const auto& raw : paths) {
        wchar_t buf[MAX_PATH * 4];
        const DWORD n = GetFullPathNameW(raw.c_str(), ARRAYSIZE(buf), buf, nullptr);
        const std::wstring from = n && n < ARRAYSIZE(buf) ? std::wstring(buf, n) : std::wstring();
        uint64_t bytes = 0;
        if (from.empty() || !Sandbox::IsInsideWorkRoot(from) || Lower(from).rfind(Lower(workFolder) + L"\\", 0) != 0) { skip(NameOf(raw) + L": not in the work folder"); continue; }
        if (!IsPlainSingleFile(from, bytes)) { skip(NameOf(from) + L": not a plain file there"); continue; }
        if (RunnableExtensions().count(ExtOf(from))) { skip(NameOf(from) + L": programs and scripts aren't put in your folders"); continue; }
        if (bytes == 0) { skip(NameOf(from) + L": it's empty (0 bytes), probably left by a command that failed; make it again"); continue; }
        AddFolderOps(plan, dest, made);
        Op op;
        op.type = Op::Type::Import;
        op.from = from;
        op.to = dest + L"\\" + NameOf(from);
        op.bytes = bytes;
        plan.ops.push_back(op);
    }
    if (skipped) plan.notes.push_back(Plural(skipped, L"file was", L"files were") + L" skipped (" + firstSkip + L")");
    if (plan.Items() == 0) { plan.error = firstSkip.empty() ? L"The work folder has no files to save." : L"Nothing could be saved: " + firstSkip; plan.ops.clear(); return plan; }
    if (plan.Items() > kMaxItemsPerPlan) { plan.error = L"That's more than " + std::to_wstring(kMaxItemsPerPlan) + L" files at once."; plan.ops.clear(); return plan; }
    plan.summary = L"Save " + Plural(plan.Items(), L"file", L"files") + L" from the work folder into “" + NameOf(dest) + L"”";
    return plan;
}

// ---- Applying + journal -------------------------------------------------------------------------------------------------

namespace {

std::wstring g_journalDirOverride;

std::wstring JournalDir() {
    const std::wstring dir = g_journalDirOverride.empty() ? Util::GetDataDir() + L"\\undo" : g_journalDirOverride;
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

const char* TypeName(Op::Type t) {
    switch (t) {
        case Op::Type::CreateFolder: return "mkdir";
        case Op::Type::Copy: return "copy";
        case Op::Type::CreateFile: return "newfile";
        case Op::Type::Import: return "import";
        default: return "move";
    }
}

Op::Type TypeFrom(const std::string& s) {
    if (s == "mkdir") return Op::Type::CreateFolder;
    if (s == "copy") return Op::Type::Copy;
    if (s == "newfile") return Op::Type::CreateFile;
    if (s == "import") return Op::Type::Import;
    return Op::Type::Move;
}

void WriteJournal(const std::wstring& file, const std::wstring& label, const std::vector<Op>& done) {
    Json::ObjectType root;
    root["label"] = Util::ToUtf8(label);
    root["time"] = static_cast<long long>(std::time(nullptr));
    Json::ArrayType ops;
    for (const auto& op : done) {
        Json::ObjectType o;
        o["t"] = TypeName(op.type);
        if (!op.from.empty()) o["from"] = Util::ToUtf8(op.from);
        o["to"] = Util::ToUtf8(op.to);
        ops.push_back(Json(o));
    }
    root["ops"] = Json(ops);
    const std::string body = Json(root).serialize(true);
    const std::wstring tmp = file + L".tmp";
    {
        std::ofstream out(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
    }
    MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// Journal files, newest first (undone ones excluded).
std::vector<std::wstring> Journals() {
    std::vector<std::wstring> files;
    WIN32_FIND_DATAW fd;
    const std::wstring dir = JournalDir();
    HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return files;
    do {
        const std::wstring name = fd.cFileName;
        if (name.find(L".undone") == std::wstring::npos) files.push_back(dir + L"\\" + name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end(), std::greater<>());
    return files;
}

void PruneJournals() {
    std::vector<std::wstring> all;
    WIN32_FIND_DATAW fd;
    const std::wstring dir = JournalDir();
    HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { all.push_back(dir + L"\\" + fd.cFileName); } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(all.begin(), all.end(), std::greater<>());
    for (size_t i = 30; i < all.size(); ++i) DeleteFileW(all[i].c_str());   // our own journal files, not the user's
}

bool WriteNewTextFile(const std::wstring& path, const std::wstring& text) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const std::string bytes = Util::ToUtf8(text);
    DWORD written = 0;
    const bool ok = WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
    CloseHandle(f);
    return ok;
}

std::wstring LastError() {
    const DWORD e = GetLastError();
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0,
                   reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::wstring s = msg ? Util::TrimW(msg) : L"error " + std::to_wstring(e);
    if (msg) LocalFree(msg);
    return s;
}

} // namespace

void SetJournalFolderForTests(const std::wstring& folder) {
    std::lock_guard lock(g_journalMutex);
    g_journalDirOverride = folder;
}

Applied Apply(const Plan& plan, const std::wstring& label) {
    std::lock_guard lock(g_journalMutex);
    Applied result;
    if (!plan.error.empty()) { result.message = plan.error; return result; }
    if (plan.ops.empty()) { result.message = L"Nothing to do."; return result; }

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t stamp[64];
    swprintf_s(stamp, L"%04d%02d%02d-%02d%02d%02d-%03d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    const std::wstring journal = JournalDir() + L"\\" + stamp + L".json";
    std::vector<Op> done;
    size_t moved = 0, copied = 0, created = 0, folders = 0, saved = 0;

    for (const auto& op : plan.ops) {
        std::wstring error;
        Op record = op;
        switch (op.type) {
            case Op::Type::CreateFolder: {
                if (IsDir(op.to)) continue;
                if (Check c = CanChange(op.to, true); !c.ok) { error = c.reason; break; }
                if (!CreateDirectoryW(op.to.c_str(), nullptr)) { error = LastError(); break; }
                ++folders;
                break;
            }
            case Op::Type::Move: {
                if (Check c = CanChange(op.from); !c.ok) { error = c.reason; break; }
                if (Check c = CanChange(ParentOf(op.to), true); !c.ok) { error = c.reason; break; }
                record.to = UniqueName(op.to);
                // No MOVEFILE_REPLACE_EXISTING (never overwrite) and no MOVEFILE_COPY_ALLOWED (no copy-then-delete
                // across drives): a plain rename, all or nothing
                if (!MoveFileExW(op.from.c_str(), record.to.c_str(), MOVEFILE_WRITE_THROUGH)) { error = LastError(); break; }
                ++moved;
                break;
            }
            case Op::Type::Copy: {
                if (Check c = CanRead(op.from); !c.ok) { error = c.reason; break; }
                if (Check c = CanChange(ParentOf(op.to), true); !c.ok) { error = c.reason; break; }
                record.to = UniqueName(op.to);
                if (!CopyFileExW(op.from.c_str(), record.to.c_str(), nullptr, nullptr, nullptr, COPY_FILE_FAIL_IF_EXISTS)) { error = LastError(); break; }
                ++copied;
                break;
            }
            case Op::Type::CreateFile: {
                if (Check c = CanChange(ParentOf(op.to), true); !c.ok) { error = c.reason; break; }
                record.to = UniqueName(op.to);
                if (!WriteNewTextFile(record.to, plan.textContent)) { error = LastError(); break; }
                ++created;
                break;
            }
            case Op::Type::Import: {
                uint64_t bytes = 0;
                if (!Sandbox::IsInsideWorkRoot(op.from) || !IsPlainSingleFile(op.from, bytes)) { error = L"it is no longer a plain file in the work folder"; break; }
                if (RunnableExtensions().count(ExtOf(op.from))) { error = L"programs and scripts aren't put in your folders"; break; }
                if (Check c = CanChange(ParentOf(op.to), true); !c.ok) { error = c.reason; break; }
                record.to = UniqueName(op.to);
                // Copy-then-delete is fine here: the source is the sandbox's own file, never one of the user's
                if (!MoveFileExW(op.from.c_str(), record.to.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_COPY_ALLOWED)) { error = LastError(); break; }
                ResetToMediumLabel(record.to);
                ++saved;
                break;
            }
        }
        if (!error.empty()) {
            ++result.failed;
            if (result.firstError.empty()) result.firstError = NameOf(op.type == Op::Type::CreateFolder || op.type == Op::Type::CreateFile ? op.to : op.from) + L": " + error;
            continue;
        }
        done.push_back(record);
        if (op.type != Op::Type::CreateFolder) ++result.done;
        if (done.size() % 50 == 0) WriteJournal(journal, label, done);   // a crash half-way still leaves an undo record
    }
    if (!done.empty()) {
        WriteJournal(journal, label, done);
        PruneJournals();
    }
    result.ok = result.failed == 0 && !done.empty();

    std::wstring msg;
    if (moved) msg += (plan.ops.size() == 1 && plan.ops[0].type == Op::Type::Move && ParentOf(plan.ops[0].from) == ParentOf(plan.ops[0].to) ? L"Renamed " : L"Moved ") + Plural(moved, L"item", L"items");
    if (copied) msg += (msg.empty() ? L"Copied " : L", copied ") + Plural(copied, L"file", L"files");
    if (created) msg += (msg.empty() ? L"Created " : L", created ") + Plural(created, L"file", L"files");
    if (saved) msg += (msg.empty() ? L"Saved " : L", saved ") + Plural(saved, L"file", L"files") + L" from the work folder";
    if (folders) msg += (msg.empty() ? L"Made " : L", made ") + Plural(folders, L"folder", L"folders");
    if (msg.empty()) msg = L"Nothing was changed";
    if (result.failed) msg += L"; " + std::to_wstring(result.failed) + L" failed (" + result.firstError + L")";
    if (moved || saved) msg += L". Undo puts them back.";
    result.message = msg;
    return result;
}

std::wstring LastChangeLabel() {
    std::lock_guard lock(g_journalMutex);
    auto files = Journals();
    if (files.empty()) return {};
    std::ifstream in(std::filesystem::path(files.front()), std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = Json::parse(body);
    return parsed ? Util::ToWide((*parsed)["label"].as_string()) : std::wstring(L"the last change");
}

Applied UndoLast() {
    std::lock_guard lock(g_journalMutex);
    Applied result;
    auto files = Journals();
    if (files.empty()) { result.message = L"There's no AI file change to undo."; return result; }
    std::ifstream in(std::filesystem::path(files.front()), std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    auto parsed = Json::parse(body);
    if (!parsed || !(*parsed)["ops"].is_array()) { result.message = L"The undo record is damaged."; return result; }
    const std::wstring label = Util::ToWide((*parsed)["label"].as_string());
    const auto& ops = (*parsed)["ops"];
    size_t restored = 0, left = 0, removedFolders = 0;
    for (size_t k = ops.size(); k-- > 0;) {
        const Op::Type t = TypeFrom(ops[k]["t"].as_string());
        const std::wstring from = Util::ToWide(ops[k]["from"].as_string());
        const std::wstring to = Util::ToWide(ops[k]["to"].as_string());
        if (t == Op::Type::Move || t == Op::Type::Import) {
            if (!Exists(to)) { ++result.failed; if (result.firstError.empty()) result.firstError = NameOf(to) + L" is no longer there"; continue; }
            if (t == Op::Type::Import && !Sandbox::IsInsideWorkRoot(from)) { ++result.failed; continue; }   // only ever back into the sandbox
            std::wstring back = from;
            if (Exists(back)) back = UniqueName(back);
            const std::wstring parent = ParentOf(back);
            if (!IsDir(parent)) CreateDirectoryW(parent.c_str(), nullptr);
            const DWORD flags = MOVEFILE_WRITE_THROUGH | (t == Op::Type::Import ? MOVEFILE_COPY_ALLOWED : 0);
            if (MoveFileExW(to.c_str(), back.c_str(), flags)) ++restored;
            else { ++result.failed; if (result.firstError.empty()) result.firstError = NameOf(to) + L": " + LastError(); }
        } else if (t == Op::Type::CreateFolder) {
            if (RemoveDirectoryW(to.c_str())) ++removedFolders;   // only succeeds when it is empty again
        } else {
            ++left;   // copies and new files stay: Wincast never deletes files
        }
    }
    const std::wstring done = files.front().substr(0, files.front().size() - 5) + L".undone.json";
    MoveFileExW(files.front().c_str(), done.c_str(), MOVEFILE_REPLACE_EXISTING);
    result.done = restored;
    result.ok = result.failed == 0;
    std::wstring msg = L"Undid “" + label + L"”: ";
    msg += restored ? L"put " + Plural(restored, L"item", L"items") + L" back" : std::wstring(L"nothing to move back");
    if (removedFolders) msg += L", removed " + Plural(removedFolders, L"empty folder", L"empty folders");
    if (left) msg += L"; " + Plural(left, L"copy or new file was", L"copies or new files were") + L" kept (Wincast never deletes files)";
    if (result.failed) msg += L"; " + std::to_wstring(result.failed) + L" couldn't be restored (" + result.firstError + L")";
    result.message = msg + L".";
    return result;
}

// ---- Pure helpers ------------------------------------------------------------------------------------------------------

std::wstring UniqueName(const std::wstring& wanted) {
    if (!Exists(wanted)) return wanted;
    const std::wstring dir = ParentOf(wanted);
    const std::wstring name = NameOf(wanted);
    const size_t dot = name.find_last_of(L'.');
    const std::wstring stem = dot == std::wstring::npos || dot == 0 ? name : name.substr(0, dot);
    const std::wstring ext = dot == std::wstring::npos || dot == 0 ? std::wstring() : name.substr(dot);
    for (int i = 2; i < 10000; ++i) {
        const std::wstring candidate = dir + L"\\" + stem + L" (" + std::to_wstring(i) + L")" + ext;
        if (!Exists(candidate)) return candidate;
    }
    return dir + L"\\" + stem + L" (" + std::to_wstring(GetTickCount64()) + L")" + ext;
}

std::wstring SafeFolderName(const std::wstring& name) {
    std::wstring out;
    for (wchar_t c : name) {
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) continue;
        out += c;
    }
    out = Util::TrimW(out);
    while (!out.empty() && (out.back() == L'.' || out.back() == L' ')) out.pop_back();
    while (!out.empty() && out.front() == L'.') out.erase(out.begin());   // no "..", no hidden dot-names
    static const std::set<std::wstring> reserved = { L"con", L"prn", L"aux", L"nul", L"com1", L"com2", L"com3", L"com4", L"lpt1", L"lpt2", L"lpt3" };
    if (reserved.count(Lower(out))) return {};
    if (out.size() > 120) out.resize(120);
    return out;
}

std::vector<std::wstring> ParsePathList(const std::wstring& text) {
    std::vector<std::wstring> out;
    const std::wstring t = Util::TrimW(text);
    if (t.empty()) return out;
    if (t.front() == L'[') {
        if (auto parsed = Json::parse(Util::ToUtf8(t)); parsed && parsed->is_array()) {
            for (size_t i = 0; i < parsed->size(); ++i) {
                if ((*parsed)[i].is_string()) {
                    std::wstring p = Util::TrimW(Util::ToWide((*parsed)[i].as_string()));
                    if (!p.empty()) out.push_back(p);
                }
            }
            return out;
        }
    }
    std::wstring cur;
    auto flush = [&]() {
        std::wstring p = Util::TrimW(cur);
        while (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') p = Util::TrimW(p.substr(1, p.size() - 2));
        if (!p.empty()) out.push_back(p);
        cur.clear();
    };
    for (wchar_t c : t) {
        if (c == L'\n' || c == L'\r' || c == L';' || c == L'|') flush();
        else cur += c;
    }
    flush();
    return out;
}

} // namespace Wincast::Engine::FileOps
