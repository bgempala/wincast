#include "engine/FolderJump.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include <objbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <ocidl.h>
#include <exdisp.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <filesystem>

namespace Wincast::Engine::FolderJump {

namespace {

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { if (p) p->Release(); }
    T** operator&() { if (p) { p->Release(); p = nullptr; } return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

std::wstring ClassOf(HWND h) {
    wchar_t cls[128] = {};
    GetClassNameW(h, cls, ARRAYSIZE(cls));
    return cls;
}

struct Search {
    const wchar_t* className;
    HWND found = nullptr;
};

HWND FindDescendant(HWND parent, const wchar_t* className) {
    Search s{ className };
    EnumChildWindows(parent, [](HWND h, LPARAM lp) -> BOOL {
        auto* search = reinterpret_cast<Search*>(lp);
        if (_wcsicmp(ClassOf(h).c_str(), search->className) == 0) {
            search->found = h;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&s));
    return s.found;
}

// The text box that holds the file name ("File name:" combo in Open and Save dialogs).
HWND FileNameEdit(HWND dialog) {
    if (HWND combo = GetDlgItem(dialog, 0x47C)) { // cmb13
        if (HWND edit = FindDescendant(combo, L"Edit")) return edit;
    }
    if (HWND edit = GetDlgItem(dialog, 0x480)) return edit; // edt1 (older dialogs)
    return nullptr;
}

} // namespace

bool IsFileDialog(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || ClassOf(hwnd) != L"#32770") return false;
    // A file dialog shows a folder view and has a file-name box; message boxes and other dialogs have neither
    const bool hasFolderView = FindDescendant(hwnd, L"SHELLDLL_DefView") != nullptr || FindDescendant(hwnd, L"DUIViewWndClassName") != nullptr;
    return hasFolderView && FileNameEdit(hwnd) != nullptr;
}

std::wstring PathFromLocationUrl(const std::wstring& url) {
    if (url.size() < 8 || _wcsnicmp(url.c_str(), L"file:", 5) != 0) return {};
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = ARRAYSIZE(path);
    if (FAILED(PathCreateFromUrlW(url.c_str(), path, &size, 0))) return {};
    std::wstring result = path;
    if (result.size() < 2 || result[1] != L':') return {}; // network shares and the like are skipped
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::path(result), ec)) return {};
    return result;
}

std::wstring FolderOfWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return {};
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows))) || !windows) return {};
    long count = 0;
    windows->get_Count(&count);
    for (long i = 0; i < count; ++i) {
        VARIANT index;
        VariantInit(&index);
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> dispatch;
        if (FAILED(windows->Item(index, &dispatch)) || !dispatch) continue;
        ComPtr<IWebBrowserApp> browser;
        if (FAILED(dispatch->QueryInterface(IID_PPV_ARGS(&browser))) || !browser) continue;
        SHANDLE_PTR handle = 0;
        if (FAILED(browser->get_HWND(&handle)) || reinterpret_cast<HWND>(handle) != hwnd) continue;
        BSTR url = nullptr;
        std::wstring path;
        if (SUCCEEDED(browser->get_LocationURL(&url)) && url) {
            path = PathFromLocationUrl(std::wstring(url, SysStringLen(url)));
            SysFreeString(url);
        }
        if (!path.empty()) return path;
    }
    return {};
}

std::vector<std::wstring> CandidateFolders() {
    std::vector<std::wstring> folders;
    auto add = [&](const std::wstring& path) {
        if (path.empty()) return;
        std::wstring lower = Util::ToLowerW(path);
        for (const auto& f : folders) {
            if (Util::ToLowerW(f) == lower) return;
        }
        folders.push_back(path);
    };

    ComPtr<IShellWindows> windows;
    const HRESULT created = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows));
    if (SUCCEEDED(created) && windows) {
        long count = 0;
        windows->get_Count(&count);
        Util::TestLog(L"jump: Explorer reports " + std::to_wstring(count) + L" windows");
        for (long i = 0; i < count; ++i) {
            VARIANT index;
            VariantInit(&index);
            index.vt = VT_I4;
            index.lVal = i;
            ComPtr<IDispatch> dispatch;
            if (FAILED(windows->Item(index, &dispatch)) || !dispatch) continue;
            ComPtr<IWebBrowserApp> browser;
            if (FAILED(dispatch->QueryInterface(IID_PPV_ARGS(&browser))) || !browser) continue;
            BSTR url = nullptr;
            if (SUCCEEDED(browser->get_LocationURL(&url)) && url) {
                const std::wstring location(url, SysStringLen(url));
                const std::wstring path = PathFromLocationUrl(location);
                Util::TestLog(L"jump: window " + std::to_wstring(i) + L" url='" + location + L"' -> '" + path + L"'");
                add(path);
                SysFreeString(url);
            }
        }
    } else {
        Util::TestLog(L"jump: couldn't reach Explorer's window list, hr=" + std::to_wstring(static_cast<long>(created)));
    }

    for (const KNOWNFOLDERID* id : { &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads }) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &p)) && p) add(p);
        CoTaskMemFree(p);
    }
    return folders;
}

bool JumpDialogTo(HWND dialog, const std::wstring& folder) {
    if (!IsFileDialog(dialog) || folder.empty()) return false;
    HWND edit = FileNameEdit(dialog);
    if (!edit) return false;

    // Remember what was typed, so a half-written file name survives the jump
    wchar_t original[2048] = {};
    SendMessageTimeoutW(edit, WM_GETTEXT, ARRAYSIZE(original), reinterpret_cast<LPARAM>(original), SMTO_ABORTIFHUNG, 500, nullptr);

    DWORD_PTR ok = 0;
    if (!SendMessageTimeoutW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(folder.c_str()), SMTO_ABORTIFHUNG, 500, &ok)) return false;
    PostMessageW(edit, WM_KEYDOWN, VK_RETURN, 0x001C0001);
    PostMessageW(edit, WM_KEYUP, VK_RETURN, 0xC01C0001);
    Sleep(250); // the dialog navigates, then the box is free again

    SendMessageTimeoutW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(original), SMTO_ABORTIFHUNG, 500, &ok);
    return true;
}

} // namespace Wincast::Engine::FolderJump
