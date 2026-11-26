#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <cctype>
#include <cmath>

namespace Wincast::Util {

std::string ToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(size, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), size);
    return result;
}

std::string ToLower(std::string_view s) {
    std::string res;
    res.reserve(s.size());
    for (char c : s) {
        res.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return res;
}

std::wstring ToLowerW(std::wstring_view s) {
    std::wstring res;
    res.reserve(s.size());
    for (wchar_t c : s) {
        res.push_back(static_cast<wchar_t>(towlower(c)));
    }
    return res;
}

std::string Trim(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        start++;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        end--;
    }
    return std::string(s.substr(start, end - start));
}

std::wstring TrimW(std::wstring_view s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) {
        start++;
    }
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) {
        end--;
    }
    return std::wstring(s.substr(start, end - start));
}

bool StartsWith(std::string_view str, std::string_view prefix) {
    return str.size() >= prefix.size() && str.compare(0, prefix.size(), prefix) == 0;
}

bool StartsWithW(std::wstring_view str, std::wstring_view prefix) {
    return str.size() >= prefix.size() && str.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(std::string_view str, std::string_view suffix) {
    return str.size() >= suffix.size() && str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool EndsWithW(std::wstring_view str, std::wstring_view suffix) {
    return str.size() >= suffix.size() && str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool ContainsIgnoreCase(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    std::wstring h = ToLowerW(haystack);
    std::wstring n = ToLowerW(needle);
    return h.find(n) != std::wstring::npos;
}

std::vector<std::wstring> SplitW(std::wstring_view str, wchar_t delimiter) {
    std::vector<std::wstring> tokens;
    size_t start = 0;
    size_t end = str.find(delimiter);
    while (end != std::wstring_view::npos) {
        tokens.emplace_back(str.substr(start, end - start));
        start = end + 1;
        end = str.find(delimiter, start);
    }
    tokens.emplace_back(str.substr(start));
    return tokens;
}

std::vector<std::string> Split(std::string_view str, char delimiter) {
    std::vector<std::string> tokens;
    size_t start = 0;
    size_t end = str.find(delimiter);
    while (end != std::string_view::npos) {
        tokens.emplace_back(str.substr(start, end - start));
        start = end + 1;
        end = str.find(delimiter, start);
    }
    tokens.emplace_back(str.substr(start));
    return tokens;
}

std::string UrlEncode(std::string_view value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;

    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else if (c == ' ') {
            escaped << '+';
        } else {
            escaped << '%' << std::setw(2) << std::uppercase << static_cast<int>(c);
        }
    }

    return escaped.str();
}

std::wstring UrlEncodeW(std::wstring_view value) {
    return ToWide(UrlEncode(ToUtf8(value)));
}

std::wstring FormatNumberWithCommas(double value, int decimals) {
    std::wostringstream ss;
    if (std::isnan(value)) return L"NaN";
    if (std::isinf(value)) return value > 0 ? L"Infinity" : L"-Infinity";

    bool negative = value < 0;
    if (negative) value = -value;

    double integerPart = 0;
    double fractPart = std::modf(value, &integerPart);

    long long intVal = static_cast<long long>(integerPart);
    std::wstring intStr = std::to_wstring(intVal);

    // Insert commas
    std::wstring formattedInt;
    int len = static_cast<int>(intStr.length());
    for (int i = 0; i < len; ++i) {
        if (i > 0 && (len - i) % 3 == 0) {
            formattedInt += L',';
        }
        formattedInt += intStr[i];
    }

    if (negative) {
        formattedInt = L"-" + formattedInt;
    }

    if (decimals <= 0) {
        return formattedInt;
    }

    ss << std::fixed << std::setprecision(decimals) << fractPart;
    std::wstring fractStr = ss.str();
    size_t dotPos = fractStr.find(L'.');
    if (dotPos != std::wstring::npos) {
        return formattedInt + fractStr.substr(dotPos);
    }

    return formattedInt;
}

int FuzzyScore(std::wstring_view pattern, std::wstring_view target) {
    if (pattern.empty()) return 100;
    if (target.empty()) return 0;
    return FuzzyScoreLower(ToLowerW(pattern), ToLowerW(target));
}

int FuzzyScoreLower(std::wstring_view p, std::wstring_view t) {
    if (p.empty()) return 100;
    if (t.empty()) return 0;

    if (p == t) return 1000;

    // Exact prefix match
    if (t.size() >= p.size() && t.compare(0, p.size(), p) == 0) {
        return 800 + static_cast<int>((1.0 - static_cast<double>(p.size()) / t.size()) * 50);
    }

    // Substring match
    size_t subPos = t.find(p);
    if (subPos != std::wstring_view::npos) {
        int bonus = (subPos == 0 || t[subPos - 1] == L' ' || t[subPos - 1] == L'-' || t[subPos - 1] == L'_') ? 150 : 50;
        return 650 + bonus - static_cast<int>(subPos * 5);
    }

    // Cheap rejection: every remaining strategy needs the pattern to be a subsequence of the target.
    {
        size_t pi = 0;
        for (wchar_t c : t) {
            if (pi < p.size() && c == p[pi]) ++pi;
        }
        if (pi < p.size()) return 0;
    }

    // Word acronym / initials match (e.g. "vsc" matches "Visual Studio Code")
    std::wstring initialsStr;
    bool isWordStart = true;
    for (wchar_t ch : t) {
        if (iswspace(ch) || ch == L'-' || ch == L'_') {
            isWordStart = true;
        } else if (isWordStart) {
            initialsStr.push_back(ch);
            isWordStart = false;
        }
    }
    if (initialsStr.find(p) != std::wstring::npos) {
        return 600;
    }

    // Subsequence match with consecutive bonus
    size_t pIdx = 0;
    int score = 0;
    int consecutive = 0;
    for (size_t i = 0; i < t.size() && pIdx < p.size(); ++i) {
        if (t[i] == p[pIdx]) {
            pIdx++;
            consecutive++;
            score += 10 + (consecutive * 15);
            if (i == 0 || t[i - 1] == L' ' || t[i - 1] == L'-' || t[i - 1] == L'_') {
                score += 30; // Word start bonus
            }
        } else {
            consecutive = 0;
        }
    }

    if (pIdx == p.size()) {
        return std::max(10, score);
    }

    return 0; // Not a match
}

} // namespace Wincast::Util
