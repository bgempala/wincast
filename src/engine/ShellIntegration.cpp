#include "engine/ShellIntegration.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <shlwapi.h>
#include <string>

namespace Wincast::Engine::ShellIntegration {

namespace {

constexpr const wchar_t* kSummarizeKey = L"WincastSummarize";
constexpr const wchar_t* kAskKey = L"WincastAsk";

// Only offered for files Wincast can read (see TextTools::IsReadableTextFile)
constexpr const wchar_t* kAppliesTo =
    L"System.FileExtension:=\".txt\" OR System.FileExtension:=\".md\" OR System.FileExtension:=\".csv\" OR "
    L"System.FileExtension:=\".json\" OR System.FileExtension:=\".xml\" OR System.FileExtension:=\".html\" OR "
    L"System.FileExtension:=\".log\" OR System.FileExtension:=\".srt\" OR System.FileExtension:=\".py\" OR "
    L"System.FileExtension:=\".js\" OR System.FileExtension:=\".cpp\" OR System.FileExtension:=\".cs\" OR "
    L"System.FileExtension:=\".yaml\" OR System.FileExtension:=\".yml\" OR System.FileExtension:=\".ini\"";

bool SetString(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool WriteVerb(const std::wstring& root, const wchar_t* verb, const std::wstring& title, const std::wstring& exePath, const std::wstring& mode) {
    const std::wstring path = root + L"\\" + verb;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    bool ok = SetString(key, nullptr, title);
    ok = SetString(key, L"Icon", L"\"" + exePath + L"\",0") && ok;
    ok = SetString(key, L"AppliesTo", kAppliesTo) && ok;
    RegCloseKey(key);

    HKEY cmd = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, (path + L"\\command").c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &cmd, nullptr) != ERROR_SUCCESS) return false;
    ok = SetString(cmd, nullptr, CommandFor(exePath, mode)) && ok;
    RegCloseKey(cmd);
    return ok;
}

std::wstring ReadString(const std::wstring& subKey) {
    wchar_t buf[2048] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, subKey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

} // namespace

std::wstring CommandFor(const std::wstring& exePath, const std::wstring& mode) {
    return L"\"" + exePath + L"\" --ai-file \"%1\" " + mode;
}

bool Install(const std::wstring& exePath, std::wstring& error, const wchar_t* root) {
    const std::wstring r = root;
    if (!WriteVerb(r, kSummarizeKey, L"Summarize with Wincast", exePath, L"summarize") ||
        !WriteVerb(r, kAskKey, L"Ask Wincast about this file", exePath, L"ask")) {
        error = L"Windows didn't allow changing the right-click menu.";
        Uninstall(root); // never leave half of it behind
        return false;
    }
    return true;
}

bool Uninstall(const wchar_t* root) {
    const std::wstring r = root;
    bool ok = true;
    for (const wchar_t* verb : { kSummarizeKey, kAskKey }) {
        LSTATUS s = RegDeleteTreeW(HKEY_CURRENT_USER, (r + L"\\" + verb).c_str());
        ok = ok && (s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND);
    }
    return ok;
}

bool IsInstalled(const std::wstring& exePath, const wchar_t* root) {
    const std::wstring r = root;
    return ReadString(r + L"\\" + kSummarizeKey + L"\\command") == CommandFor(exePath, L"summarize") &&
           ReadString(r + L"\\" + kAskKey + L"\\command") == CommandFor(exePath, L"ask");
}

} // namespace Wincast::Engine::ShellIntegration
