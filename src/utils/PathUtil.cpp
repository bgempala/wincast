#include "utils/PathUtil.h"
#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <appmodel.h>

namespace Wincast::Util {

std::wstring GetExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring GetExeDir() {
    return std::filesystem::path(GetExePath()).parent_path().wstring();
}

std::wstring GetDataDir() {
    static const std::wstring dir = []() -> std::wstring {
        PWSTR appData = nullptr;
        std::wstring path;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) {
            path = appData;
            path += L"\\Wincast";
            std::error_code ec;
            std::filesystem::create_directories(path, ec);
        }
        CoTaskMemFree(appData);
        return path.empty() ? GetExeDir() : path;
    }();
    return dir;
}

std::wstring GetLocalDataDir() {
    static const std::wstring dir = []() -> std::wstring {
        PWSTR local = nullptr;
        std::wstring path;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
            path = local;
            path += L"\\Wincast";
            std::error_code ec;
            std::filesystem::create_directories(path, ec);
        }
        CoTaskMemFree(local);
        return path.empty() ? GetDataDir() : path;
    }();
    return dir;
}

bool IsPortable() {
    static const bool portable = []() {
        if (IsPackaged()) return false;
        std::error_code ec;
        return std::filesystem::exists(GetExeDir() + L"\\portable.txt", ec);
    }();
    return portable;
}

std::wstring PackageFamilyName() {
    static const std::wstring name = []() -> std::wstring {
        UINT32 len = 0;
        if (GetCurrentPackageFamilyName(&len, nullptr) != ERROR_INSUFFICIENT_BUFFER || len == 0) return {};
        std::wstring buf(len, L'\0');
        if (GetCurrentPackageFamilyName(&len, buf.data()) != ERROR_SUCCESS) return {};
        buf.resize(wcslen(buf.c_str()));
        return buf;
    }();
    return name;
}

bool IsPackaged() { return !PackageFamilyName().empty(); }

std::wstring ResolveUserFile(const std::wstring& fileName) {
    if (IsPortable()) return GetExeDir() + L"\\" + fileName;
    return GetDataDir() + L"\\" + fileName;
}

bool ShouldMigrate(bool besideExists, bool dataExists, unsigned long long besideTime, unsigned long long dataTime) {
    if (!besideExists) return false;
    return !dataExists || besideTime > dataTime;
}

std::vector<std::wstring> MigrateFilesBesideExe() {
    std::vector<std::wstring> moved;
    if (IsPortable() || IsPackaged()) return moved;
    const std::wstring exeDir = GetExeDir(), dataDir = GetDataDir();
    if (exeDir.empty() || dataDir.empty() || _wcsicmp(exeDir.c_str(), dataDir.c_str()) == 0) return moved;
    auto stamp = [](const std::wstring& path, bool& exists) -> unsigned long long {
        WIN32_FILE_ATTRIBUTE_DATA fa = {};
        exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && !(fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        return exists ? (static_cast<unsigned long long>(fa.ftLastWriteTime.dwHighDateTime) << 32) | fa.ftLastWriteTime.dwLowDateTime : 0;
    };
    for (const wchar_t* name : { L"config.json", L"currency_rates.json" }) {
        const std::wstring beside = exeDir + L"\\" + name, data = dataDir + L"\\" + name;
        bool besideExists = false, dataExists = false;
        const auto besideTime = stamp(beside, besideExists), dataTime = stamp(data, dataExists);
        if (!ShouldMigrate(besideExists, dataExists, besideTime, dataTime)) continue;
        if (dataExists) CopyFileW(data.c_str(), (data + L".before-move").c_str(), FALSE);
        if (!CopyFileW(beside.c_str(), data.c_str(), FALSE)) continue;
        MoveFileExW(beside.c_str(), (beside + L".moved").c_str(), MOVEFILE_REPLACE_EXISTING);  // may fail: read-only folder
        moved.push_back(name);
    }
    return moved;
}

} // namespace Wincast::Util

namespace Wincast::Util {

void TestLog(const std::wstring& line) {
    wchar_t path[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"WINCAST_TEST_LOG", path, ARRAYSIZE(path)) == 0) return;
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::wstring text = line + L"\r\n";
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), bytes, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);
}

} // namespace Wincast::Util
