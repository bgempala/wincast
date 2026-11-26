#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Wincast::Util {

std::string ToUtf8(std::wstring_view wide);
std::wstring ToWide(std::string_view utf8);

std::string ToLower(std::string_view s);
std::wstring ToLowerW(std::wstring_view s);

std::string Trim(std::string_view s);
std::wstring TrimW(std::wstring_view s);

bool StartsWith(std::string_view str, std::string_view prefix);
bool StartsWithW(std::wstring_view str, std::wstring_view prefix);

bool EndsWith(std::string_view str, std::string_view suffix);
bool EndsWithW(std::wstring_view str, std::wstring_view suffix);

bool ContainsIgnoreCase(std::wstring_view haystack, std::wstring_view needle);

std::vector<std::wstring> SplitW(std::wstring_view str, wchar_t delimiter);
std::vector<std::string> Split(std::string_view str, char delimiter);

std::string UrlEncode(std::string_view value);
std::wstring UrlEncodeW(std::wstring_view value);

std::wstring FormatNumberWithCommas(double value, int decimals = 2);

int FuzzyScore(std::wstring_view pattern, std::wstring_view target);

// Same scoring, but both arguments must already be lower-cased (no allocation).
int FuzzyScoreLower(std::wstring_view pattern, std::wstring_view target);

} // namespace Wincast::Util
