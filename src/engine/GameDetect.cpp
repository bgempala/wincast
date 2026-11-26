#include "engine/GameDetect.h"
#include "utils/StringUtil.h"
#include <shellapi.h>
#include <algorithm>
#include <mutex>
#include <set>

namespace Wincast::Engine::GameDetect {

namespace {

// Programs that are never games, even full screen (a film in a browser, Resolve's full-screen viewer)
const wchar_t* const kNeverGames[] = {
    L"explorer", L"chrome", L"msedge", L"firefox", L"brave", L"opera", L"vivaldi", L"arc", L"vlc", L"mpc-hc64", L"mpc-be64",
    L"wincast", L"resolve", L"applicationframehost", L"searchhost", L"startmenuexperiencehost", L"shellexperiencehost",
    L"textinputhost", L"lockapp", L"steam", L"steamwebhelper", L"epicgameslauncher", L"xboxpcapp", L"gamebar",
    L"powerpnt", L"winword", L"excel", L"code", L"devenv", L"obs64", L"spotify", L"netflix", L"potplayermini64",
};

bool InList(const std::vector<std::wstring>& list, const std::wstring& name) {
    for (const auto& item : list) {
        std::wstring n = Util::ToLowerW(Util::TrimW(item));
        if (n.size() > 4 && n.compare(n.size() - 4, 4, L".exe") == 0) n.resize(n.size() - 4);
        if (!n.empty() && n == name) return true;
    }
    return false;
}

std::mutex g_lock;
std::set<std::wstring> g_games;
ULONGLONG g_gamesReadAt = 0;

void RefreshGames() {
    std::lock_guard g(g_lock);
    const ULONGLONG now = GetTickCount64();
    if (g_gamesReadAt && now - g_gamesReadAt < 5 * 60 * 1000) return;
    g_gamesReadAt = now;
    g_games.clear();
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &root) != ERROR_SUCCESS) return;
    wchar_t sub[256];
    for (DWORD i = 0; i < 2000; ++i) {
        DWORD len = ARRAYSIZE(sub);
        if (RegEnumKeyExW(root, i, sub, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t path[MAX_PATH * 2] = {};
        DWORD bytes = sizeof(path) - sizeof(wchar_t);
        if (RegGetValueW(root, sub, L"MatchedExeFullPath", RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS && path[0]) {
            g_games.insert(Util::ToLowerW(path));
        }
    }
    RegCloseKey(root);
}

} // namespace

bool IsGame(const Signals& s, const Lists& lists) {
    if (s.exeName.empty()) return false;
    if (InList(lists.always, s.exeName)) return false;
    if (InList(lists.never, s.exeName)) return true;
    for (const wchar_t* n : kNeverGames) if (s.exeName == n) return false;
    if (s.exclusiveFullScreen || s.inGamesList) return true;
    for (const wchar_t* dir : { L"\\steamapps\\common\\", L"\\xboxgames\\", L"\\epic games\\", L"\\riot games\\", L"\\gog galaxy\\games\\" }) {
        if (s.exePath.find(dir) != std::wstring::npos) return true;
    }
    return false;
}

Signals Gather(HWND hwnd) {
    Signals s;
    if (!hwnd) return s;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD len = ARRAYSIZE(buf);
        if (QueryFullProcessImageNameW(proc, 0, buf, &len)) {
            s.exePath = Util::ToLowerW(buf);
            size_t slash = s.exePath.find_last_of(L'\\');
            s.exeName = slash == std::wstring::npos ? s.exePath : s.exePath.substr(slash + 1);
            if (s.exeName.size() > 4 && s.exeName.compare(s.exeName.size() - 4, 4, L".exe") == 0) s.exeName.resize(s.exeName.size() - 4);
        }
        CloseHandle(proc);
    }
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) s.exclusiveFullScreen = state == QUNS_RUNNING_D3D_FULL_SCREEN;
    if (!s.exePath.empty()) {
        RefreshGames();
        std::lock_guard g(g_lock);
        s.inGamesList = g_games.count(s.exePath) > 0;
    }
    return s;
}

std::wstring DisplayName(HWND hwnd, const Signals& s) {
    wchar_t title[128] = {};
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    std::wstring name = Util::TrimW(title);
    if (name.empty()) name = s.exeName;
    if (name.size() > 40) name = name.substr(0, 39) + L"…";
    return name;
}

} // namespace Wincast::Engine::GameDetect
