#include "utils/Log.h"

#include <windows.h>
#include <shlobj.h>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <mutex>

namespace Wincast::Log {
namespace {

std::mutex g_lock;
std::wstring g_dir;
std::wstring g_file;
std::deque<std::wstring> g_ring;
size_t g_rotateBytes = 1024 * 1024;
size_t g_ringLines = 400;

std::wstring ProfileDir() {
    static const std::wstring dir = []() -> std::wstring {
        PWSTR p = nullptr;
        std::wstring out;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &p)) && p) out = p;
        CoTaskMemFree(p);
        return out;
    }();
    return dir;
}

std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool IsTokenChar(wchar_t c) { return std::iswalnum(c) || c == L'-' || c == L'_'; }
bool IsEmailChar(wchar_t c) { return std::iswalnum(c) || c == L'.' || c == L'_' || c == L'-' || c == L'+' || c == L'%'; }

void ReplaceAllNoCase(std::wstring& text, const std::wstring& what, const std::wstring& with) {
    if (what.empty()) return;
    std::wstring lowerText = text, lowerWhat = what;
    for (auto& c : lowerText) c = static_cast<wchar_t>(std::towlower(c));
    for (auto& c : lowerWhat) c = static_cast<wchar_t>(std::towlower(c));
    size_t pos = 0;
    while ((pos = lowerText.find(lowerWhat, pos)) != std::wstring::npos) {
        text.replace(pos, what.size(), with);
        lowerText.replace(pos, what.size(), with);
        pos += with.size();
    }
}

void AppendToFile(const std::wstring& line) {
    if (g_file.empty()) return;
    std::error_code ec;
    auto size = std::filesystem::file_size(g_file, ec);
    if (!ec && size >= g_rotateBytes) {
        std::wstring old = g_dir + L"\\wincast.1.log";
        MoveFileExW(g_file.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE h = CreateFileW(g_file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string bytes = ToUtf8(line + L"\r\n");
    DWORD written = 0;
    WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(h);
}

} // namespace

std::wstring Redact(const std::wstring& input) {
    std::wstring text = input;

    // 1. The profile folder (C:\Users\<name>) and the user name on its own inside paths
    const std::wstring profile = ProfileDir();
    if (!profile.empty()) {
        ReplaceAllNoCase(text, profile, L"%USERPROFILE%");
        std::wstring alt = profile;
        for (auto& c : alt) if (c == L'\\') c = L'/';
        ReplaceAllNoCase(text, alt, L"%USERPROFILE%");
    }

    // 2. E-mail addresses
    for (size_t at = text.find(L'@'); at != std::wstring::npos; at = text.find(L'@', at + 1)) {
        size_t start = at;
        while (start > 0 && IsEmailChar(text[start - 1])) --start;
        size_t end = at + 1;
        bool dot = false;
        while (end < text.size() && IsEmailChar(text[end])) { if (text[end] == L'.') dot = true; ++end; }
        if (start < at && end > at + 1 && dot) {
            text.replace(start, end - start, L"<email>");
            at = start;
        }
    }

    // 3. Secret-looking tokens: known key prefixes, or 32+ characters of letters and digits in one run
    std::wstring out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (!IsTokenChar(text[i])) { out += text[i++]; continue; }
        size_t j = i;
        bool digit = false, alpha = false;
        while (j < text.size() && IsTokenChar(text[j])) {
            if (std::iswdigit(text[j])) digit = true; else if (std::iswalpha(text[j])) alpha = true;
            ++j;
        }
        std::wstring token = text.substr(i, j - i);
        std::wstring lower = token;
        for (auto& c : lower) c = static_cast<wchar_t>(std::towlower(c));
        bool knownPrefix = (lower.rfind(L"sk-", 0) == 0 || lower.rfind(L"ghp_", 0) == 0 || lower.rfind(L"github_pat_", 0) == 0 ||
                            lower.rfind(L"aiza", 0) == 0 || lower.rfind(L"xox", 0) == 0) && token.size() >= 16;
        bool longMixed = token.size() >= 32 && digit && alpha;
        out += (knownPrefix || longMixed) ? std::wstring(L"<secret>") : token;
        i = j;
    }
    return out;
}

std::wstring FormatLine(Level level, const char* category, const std::wstring& message,
                        int year, int month, int day, int hour, int minute, int second, int millis) {
    wchar_t stamp[40];
    swprintf_s(stamp, L"%04d-%02d-%02d %02d:%02d:%02d.%03d ", year, month, day, hour, minute, second, millis);
    const wchar_t* lv = level == Level::Error ? L"E " : level == Level::Warn ? L"W " : L"I ";
    std::wstring cat;
    for (const char* p = category ? category : "app"; *p; ++p) cat += static_cast<wchar_t>(static_cast<unsigned char>(*p));
    std::wstring msg = message;
    for (auto& c : msg) if (c == L'\r' || c == L'\n') c = L' ';
    return std::wstring(stamp) + lv + cat + L": " + msg;
}

void Init(const std::wstring& dir) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_dir = dir;
    g_file.clear();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    g_file = dir + L"\\wincast.log";
    for (const auto& line : g_ring) AppendToFile(line); // lines written before Init
}

void Write(Level level, const char* category, const std::wstring& message) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring line = FormatLine(level, category, Redact(message), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                                   st.wSecond, st.wMilliseconds);
    std::lock_guard<std::mutex> guard(g_lock);
    g_ring.push_back(line);
    while (g_ring.size() > g_ringLines) g_ring.pop_front();
    AppendToFile(line);
}

std::vector<std::wstring> Recent(size_t maxLines) {
    std::lock_guard<std::mutex> guard(g_lock);
    size_t n = (std::min)(maxLines, g_ring.size());
    return std::vector<std::wstring>(g_ring.end() - static_cast<std::ptrdiff_t>(n), g_ring.end());
}

std::wstring Directory() { std::lock_guard<std::mutex> guard(g_lock); return g_dir; }
std::wstring FilePath() { std::lock_guard<std::mutex> guard(g_lock); return g_file; }

void SetLimitsForTest(size_t rotateBytes, size_t ringLines) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_rotateBytes = rotateBytes;
    g_ringLines = ringLines;
}

void ResetForTest() {
    std::lock_guard<std::mutex> guard(g_lock);
    g_dir.clear();
    g_file.clear();
    g_ring.clear();
    g_rotateBytes = 1024 * 1024;
    g_ringLines = 400;
}

} // namespace Wincast::Log
