#include "engine/Timers.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace Wincast::Engine::Timers {

namespace {

std::mutex g_mutex;
std::vector<Item> g_items;
uint64_t g_nextId = 1;
bool g_loaded = false;

std::wstring FilePath() { return Util::GetDataDir() + L"\\timers.json"; }

void SaveLocked() {
    Util::JsonValue::ArrayType arr;
    for (const auto& it : g_items) {
        Util::JsonValue::ObjectType o;
        o["label"] = Util::ToUtf8(it.label);
        o["due_ms"] = static_cast<long long>(it.dueMs);
        o["reminder"] = it.reminder;
        arr.push_back(Util::JsonValue(o));
    }
    std::ofstream(std::filesystem::path(FilePath()), std::ios::binary | std::ios::trunc) << Util::JsonValue(arr).serialize(true);
}

// Splits "1h30m" / "1 hour 30 minutes" into number + unit pairs.
struct Token { double value = -1; std::wstring word; };
std::vector<Token> Tokenize(const std::wstring& lower) {
    std::vector<Token> out;
    size_t i = 0;
    while (i < lower.size()) {
        if (iswspace(lower[i]) || lower[i] == L',') { ++i; continue; }
        if (iswdigit(lower[i]) || (lower[i] == L'.' && i + 1 < lower.size() && iswdigit(lower[i + 1]))) {
            size_t j = i;
            while (j < lower.size() && (iswdigit(lower[j]) || lower[j] == L'.')) ++j;
            Token t;
            t.value = _wtof(lower.substr(i, j - i).c_str());
            out.push_back(t);
            i = j;
        } else if (iswalpha(lower[i])) {
            size_t j = i;
            while (j < lower.size() && iswalpha(lower[j])) ++j;
            Token t;
            t.word = lower.substr(i, j - i);
            out.push_back(t);
            i = j;
        } else {
            Token t;
            t.word = std::wstring(1, lower[i]);
            out.push_back(t);
            ++i;
        }
    }
    return out;
}

double UnitSeconds(const std::wstring& w) {
    if (w == L"s" || w == L"sec" || w == L"secs" || w == L"second" || w == L"seconds") return 1;
    if (w == L"m" || w == L"min" || w == L"mins" || w == L"minute" || w == L"minutes") return 60;
    if (w == L"h" || w == L"hr" || w == L"hrs" || w == L"hour" || w == L"hours") return 3600;
    return 0;
}

LocalTime AddSeconds(LocalTime t, long long seconds) {
    // Through FILETIME so month / year roll-overs are right
    SYSTEMTIME st = { static_cast<WORD>(t.year), static_cast<WORD>(t.month), 0, static_cast<WORD>(t.day),
                      static_cast<WORD>(t.hour), static_cast<WORD>(t.minute), static_cast<WORD>(t.second), 0 };
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart += static_cast<unsigned long long>(seconds) * 10000000ull;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    return { st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond };
}

} // namespace

long long NowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return static_cast<long long>((u.QuadPart - 116444736000000000ull) / 10000ull);
}

std::optional<long long> ParseDurationSeconds(const std::wstring& text) {
    std::wstring lower = Util::ToLowerW(Util::TrimW(text));
    if (lower.rfind(L"in ", 0) == 0) lower.erase(0, 3);
    if (lower.empty()) return std::nullopt;
    if (lower == L"half an hour" || lower == L"half hour") return 1800;
    if (lower == L"an hour" || lower == L"one hour") return 3600;
    if (lower == L"a minute" || lower == L"one minute") return 60;
    if (lower == L"quarter of an hour" || lower == L"a quarter hour") return 900;

    const auto tokens = Tokenize(lower);
    double total = 0;
    bool any = false;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const double value = tokens[i].value;
        if (value < 0) {
            const std::wstring& w = tokens[i].word;
            if (w == L"and" || w == L"for") continue;
            if ((w == L"an" || w == L"a") && i + 1 < tokens.size() && UnitSeconds(tokens[i + 1].word) > 0) { // "an hour and 10 minutes"
                total += UnitSeconds(tokens[i + 1].word);
                ++i;
                any = true;
                continue;
            }
            return std::nullopt;
        }
        double unit = 60; // a bare number means minutes
        if (i + 1 < tokens.size() && tokens[i + 1].value < 0 && tokens[i + 1].word != L"and") {
            unit = UnitSeconds(tokens[i + 1].word);
            if (unit == 0) return std::nullopt;
            ++i;
        }
        total += value * unit;
        any = true;
    }
    if (!any || total <= 0 || total > 7 * 24 * 3600.0) return std::nullopt;
    return static_cast<long long>(std::llround(total));
}

std::optional<LocalTime> ParseWhen(const std::wstring& text, const LocalTime& now) {
    std::wstring lower = Util::ToLowerW(Util::TrimW(text));
    if (lower.empty()) return std::nullopt;

    // "in 2 hours", "in 10 minutes"
    if (lower.rfind(L"in ", 0) == 0) {
        auto secs = ParseDurationSeconds(lower);
        if (!secs) return std::nullopt;
        return AddSeconds(now, *secs);
    }

    bool tomorrow = false;
    auto strip = [&](const std::wstring& word) {
        size_t p = lower.find(word);
        if (p == std::wstring::npos) return false;
        lower.erase(p, word.size());
        return true;
    };
    if (strip(L"tomorrow")) tomorrow = true;
    strip(L"today");
    strip(L"tonight");
    strip(L"at ");
    strip(L"o'clock");
    lower = Util::TrimW(lower);

    int hour = -1, minute = 0;
    if (lower == L"noon" || lower == L"midday") hour = 12;
    else if (lower == L"midnight") { hour = 0; if (!tomorrow) tomorrow = true; }
    else if (lower == L"morning" && tomorrow) hour = 9;
    else {
        // H, H:MM, H.MM, optional am / pm (with or without a space)
        size_t i = 0;
        while (i < lower.size() && iswdigit(lower[i])) ++i;
        if (i == 0 || i > 2) return std::nullopt;
        hour = _wtoi(lower.substr(0, i).c_str());
        if (i < lower.size() && (lower[i] == L':' || lower[i] == L'.')) {
            size_t j = i + 1;
            while (j < lower.size() && iswdigit(lower[j])) ++j;
            if (j - i - 1 != 2) return std::nullopt;
            minute = _wtoi(lower.substr(i + 1, 2).c_str());
            i = j;
        }
        std::wstring rest = Util::TrimW(lower.substr(i));
        if (rest == L"pm" || rest == L"p.m." || rest == L"p") { if (hour < 12) hour += 12; }
        else if (rest == L"am" || rest == L"a.m." || rest == L"a") { if (hour == 12) hour = 0; }
        else if (!rest.empty()) return std::nullopt;
        if (hour > 23 || minute > 59) return std::nullopt;
    }
    if (hour < 0) return std::nullopt;

    LocalTime t = now;
    t.hour = hour;
    t.minute = minute;
    t.second = 0;
    const bool passed = (hour < now.hour) || (hour == now.hour && minute <= now.minute);
    if (tomorrow || passed) t = AddSeconds(t, 24 * 3600);
    return t;
}

LocalTime NowLocal() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return { st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond };
}

long long LocalToUtcMs(const LocalTime& t) {
    SYSTEMTIME local = { static_cast<WORD>(t.year), static_cast<WORD>(t.month), 0, static_cast<WORD>(t.day),
                         static_cast<WORD>(t.hour), static_cast<WORD>(t.minute), static_cast<WORD>(t.second), 0 };
    SYSTEMTIME utc;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) utc = local;
    FILETIME ft;
    SystemTimeToFileTime(&utc, &ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return static_cast<long long>((u.QuadPart - 116444736000000000ull) / 10000ull);
}

std::wstring FormatLocal(long long utcMs) {
    ULARGE_INTEGER u;
    u.QuadPart = static_cast<unsigned long long>(utcMs) * 10000ull + 116444736000000000ull;
    FILETIME ft = { u.LowPart, u.HighPart };
    SYSTEMTIME utc, local;
    FileTimeToSystemTime(&ft, &utc);
    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    const LocalTime now = NowLocal();
    wchar_t clock[16];
    swprintf_s(clock, L"%02d:%02d", local.wHour, local.wMinute);
    if (local.wYear == now.year && local.wMonth == now.month && local.wDay == now.day) return clock;
    const LocalTime tomorrow = AddSeconds(now, 24 * 3600);
    if (local.wYear == tomorrow.year && local.wMonth == tomorrow.month && local.wDay == tomorrow.day) return std::wstring(L"tomorrow ") + clock;
    static const wchar_t* days[] = { L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat" };
    static const wchar_t* months[] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
    wchar_t buf[48];
    swprintf_s(buf, L"%s %d %s %s", days[local.wDayOfWeek % 7], local.wDay, months[(local.wMonth + 11) % 12], clock);
    return buf;
}

std::wstring FormatRemaining(long long ms) {
    long long s = std::max(0ll, (ms + 999) / 1000);
    if (s < 60) return std::to_wstring(s) + L" s";
    if (s < 3600) return std::to_wstring(s / 60) + L" min" + (s % 60 ? L" " + std::to_wstring(s % 60) + L" s" : L"");
    return std::to_wstring(s / 3600) + L" h" + ((s % 3600) / 60 ? L" " + std::to_wstring((s % 3600) / 60) + L" min" : L"");
}

void Load() {
    std::lock_guard lock(g_mutex);
    g_loaded = true;
    std::ifstream in(std::filesystem::path(FilePath()), std::ios::binary);
    if (!in) return;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = Util::JsonValue::parse(content);
    if (!parsed || !parsed->is_array()) return;
    g_items.clear();
    for (size_t i = 0; i < parsed->size(); ++i) {
        const auto& o = (*parsed)[i];
        Item it;
        it.id = g_nextId++;
        it.label = Util::ToWide(o["label"].as_string());
        it.dueMs = o["due_ms"].as_int64(0);
        it.reminder = o["reminder"].as_bool(false);
        if (it.dueMs > 0) g_items.push_back(std::move(it));
    }
}

uint64_t Add(const std::wstring& label, long long dueMs, bool reminder) {
    std::lock_guard lock(g_mutex);
    Item it;
    it.id = g_nextId++;
    it.label = Util::TrimW(label);
    it.dueMs = dueMs;
    it.reminder = reminder;
    g_items.push_back(it);
    SaveLocked();
    return it.id;
}

int Cancel(const std::wstring& labelOrAll) {
    std::lock_guard lock(g_mutex);
    const std::wstring want = Util::ToLowerW(Util::TrimW(labelOrAll));
    const size_t before = g_items.size();
    if (want.empty() || want == L"all" || want == L"everything") {
        g_items.clear();
    } else {
        g_items.erase(std::remove_if(g_items.begin(), g_items.end(), [&](const Item& it) {
            const std::wstring l = Util::ToLowerW(it.label);
            return l == want || (!l.empty() && (l.find(want) != std::wstring::npos || want.find(l) != std::wstring::npos)) ||
                   (want == L"timer" && !it.reminder) || (want == L"reminder" && it.reminder);
        }), g_items.end());
    }
    const int removed = static_cast<int>(before - g_items.size());
    if (removed) SaveLocked();
    return removed;
}

std::vector<Item> List() {
    std::lock_guard lock(g_mutex);
    auto out = g_items;
    std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.dueMs < b.dueMs; });
    return out;
}

std::vector<Item> PopDue(long long nowMs) {
    std::lock_guard lock(g_mutex);
    std::vector<Item> due;
    auto it = std::stable_partition(g_items.begin(), g_items.end(), [&](const Item& i) { return i.dueMs > nowMs; });
    due.assign(it, g_items.end());
    if (!due.empty()) {
        g_items.erase(it, g_items.end());
        SaveLocked();
    }
    return due;
}

bool Any() {
    std::lock_guard lock(g_mutex);
    return !g_items.empty();
}

} // namespace Wincast::Engine::Timers
