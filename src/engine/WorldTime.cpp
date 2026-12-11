#include "engine/WorldTime.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <timezoneapi.h>
#include <cwctype>
#include <map>
#include <utility>

namespace Wincast::Engine::WorldTime {

namespace {

std::wstring Upper(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towupper(c));
    return s;
}

struct Known { const wchar_t* place; const wchar_t* windowsId; const wchar_t* note; };

// Lower-case names -> (shown name, Windows time zone id). Countries with several zones map to their capital's.
const std::map<std::wstring, Known>& Places() {
    static const std::map<std::wstring, Known> places = [] {
        std::map<std::wstring, Known> m;
        auto add = [&](std::initializer_list<const wchar_t*> names, const wchar_t* shown, const wchar_t* id, const wchar_t* note = L"") {
            for (const wchar_t* n : names) m[n] = Known{ shown, id, note };
        };
        // North America
        add({ L"washington", L"washington dc", L"washington d.c.", L"dc", L"d.c.", L"new york", L"nyc", L"new york city", L"boston",
              L"miami", L"atlanta", L"philadelphia", L"toronto", L"montreal", L"ottawa", L"detroit", L"orlando", L"eastern", L"eastern time",
              L"et", L"est", L"edt" }, L"", L"Eastern Standard Time");
        add({ L"usa", L"us", L"united states", L"america", L"united states of america" }, L"Washington DC", L"Eastern Standard Time",
            L"the USA has several time zones; this is Washington DC's (Eastern)");
        add({ L"canada" }, L"Ottawa", L"Eastern Standard Time", L"Canada has several time zones; this is Ottawa's (Eastern)");
        add({ L"chicago", L"dallas", L"houston", L"austin", L"minneapolis", L"new orleans", L"winnipeg", L"central", L"central time",
              L"ct", L"cst", L"cdt" }, L"", L"Central Standard Time");
        add({ L"mexico city", L"mexico" }, L"Mexico City", L"Central Standard Time (Mexico)");
        add({ L"denver", L"salt lake city", L"calgary", L"edmonton", L"mountain", L"mountain time", L"mt", L"mst", L"mdt" }, L"",
            L"Mountain Standard Time");
        add({ L"phoenix", L"arizona" }, L"", L"US Mountain Standard Time");
        add({ L"los angeles", L"la", L"san francisco", L"sf", L"seattle", L"san diego", L"las vegas", L"portland", L"vancouver",
              L"silicon valley", L"california", L"pacific", L"pacific time", L"pt", L"pst", L"pdt" }, L"", L"Pacific Standard Time");
        add({ L"anchorage", L"alaska" }, L"", L"Alaskan Standard Time");
        add({ L"honolulu", L"hawaii" }, L"", L"Hawaiian Standard Time");
        // South America
        add({ L"sao paulo", L"são paulo", L"rio", L"rio de janeiro", L"brasilia", L"brazil" }, L"", L"E. South America Standard Time");
        add({ L"buenos aires", L"argentina" }, L"", L"Argentina Standard Time");
        add({ L"bogota", L"colombia", L"lima", L"peru" }, L"", L"SA Pacific Standard Time");
        add({ L"santiago", L"chile" }, L"", L"Pacific SA Standard Time");
        // Europe and Africa
        add({ L"london", L"uk", L"united kingdom", L"england", L"britain", L"edinburgh", L"dublin", L"ireland", L"lisbon", L"portugal",
              L"bst" }, L"", L"GMT Standard Time");
        add({ L"gmt", L"utc", L"z", L"zulu" }, L"UTC", L"UTC");
        add({ L"paris", L"france", L"berlin", L"germany", L"madrid", L"spain", L"rome", L"italy", L"amsterdam", L"netherlands",
              L"brussels", L"belgium", L"vienna", L"austria", L"zurich", L"switzerland", L"stockholm", L"sweden", L"oslo", L"norway",
              L"copenhagen", L"denmark", L"prague", L"warsaw", L"poland", L"budapest", L"munich", L"frankfurt", L"barcelona", L"milan",
              L"cet", L"cest", L"europe" }, L"", L"W. Europe Standard Time");
        add({ L"athens", L"greece", L"helsinki", L"finland", L"kyiv", L"kiev", L"ukraine", L"bucharest", L"romania", L"sofia",
              L"eet" }, L"", L"GTB Standard Time");
        add({ L"istanbul", L"turkey", L"türkiye" }, L"", L"Turkey Standard Time");
        add({ L"moscow", L"russia" }, L"Moscow", L"Russian Standard Time", L"Russia has several time zones; this is Moscow's");
        add({ L"cairo", L"egypt" }, L"", L"Egypt Standard Time");
        add({ L"johannesburg", L"south africa", L"cape town" }, L"", L"South Africa Standard Time");
        add({ L"lagos", L"nigeria" }, L"", L"W. Central Africa Standard Time");
        add({ L"nairobi", L"kenya" }, L"", L"E. Africa Standard Time");
        // Asia and Oceania
        add({ L"dubai", L"abu dhabi", L"uae", L"united arab emirates", L"oman", L"muscat", L"gst" }, L"", L"Arabian Standard Time");
        add({ L"riyadh", L"saudi arabia", L"saudi", L"doha", L"qatar", L"kuwait", L"bahrain" }, L"", L"Arab Standard Time");
        add({ L"tehran", L"iran" }, L"", L"Iran Standard Time");
        add({ L"karachi", L"pakistan", L"lahore", L"islamabad" }, L"", L"Pakistan Standard Time");
        add({ L"india", L"delhi", L"new delhi", L"mumbai", L"bombay", L"bangalore", L"bengaluru", L"hyderabad", L"chennai", L"kolkata",
              L"pune", L"ist" }, L"", L"India Standard Time");
        add({ L"kathmandu", L"nepal" }, L"", L"Nepal Standard Time");
        add({ L"dhaka", L"bangladesh" }, L"", L"Bangladesh Standard Time");
        add({ L"bangkok", L"thailand", L"hanoi", L"vietnam", L"ho chi minh city", L"jakarta", L"indonesia" }, L"", L"SE Asia Standard Time");
        add({ L"singapore", L"kuala lumpur", L"malaysia", L"sgt" }, L"", L"Singapore Standard Time");
        add({ L"beijing", L"shanghai", L"china", L"shenzhen", L"hong kong", L"hk", L"hkt", L"macau" }, L"", L"China Standard Time");
        add({ L"taipei", L"taiwan" }, L"", L"Taipei Standard Time");
        add({ L"manila", L"philippines", L"perth" }, L"", L"W. Australia Standard Time");
        add({ L"tokyo", L"japan", L"osaka", L"kyoto", L"jst" }, L"", L"Tokyo Standard Time");
        add({ L"seoul", L"south korea", L"korea", L"kst" }, L"", L"Korea Standard Time");
        add({ L"sydney", L"melbourne", L"canberra", L"aest", L"aedt" }, L"", L"AUS Eastern Standard Time");
        add({ L"australia" }, L"Sydney", L"AUS Eastern Standard Time", L"Australia has several time zones; this is Sydney's");
        add({ L"brisbane", L"queensland" }, L"", L"E. Australia Standard Time");
        add({ L"adelaide" }, L"", L"Cen. Australia Standard Time");
        add({ L"auckland", L"new zealand", L"wellington", L"nz" }, L"", L"New Zealand Standard Time");
        return m;
    }();
    return places;
}

std::wstring TitleCase(const std::wstring& s) {
    std::wstring out = s;
    bool start = true;
    for (auto& c : out) {
        if (start && iswalpha(c)) c = static_cast<wchar_t>(towupper(c));
        start = c == L' ' || c == L'-' || c == L'.';
    }
    return out;
}

bool FindDynamic(const std::wstring& id, DYNAMIC_TIME_ZONE_INFORMATION& out) {
    for (DWORD i = 0;; ++i) {
        DYNAMIC_TIME_ZONE_INFORMATION d = {};
        if (EnumDynamicTimeZoneInformation(i, &d) != ERROR_SUCCESS) return false;
        if (_wcsicmp(d.TimeZoneKeyName, id.c_str()) == 0) { out = d; return true; }
    }
}

Reading FromSystemTime(const SYSTEMTIME& t, int offsetMinutes, const std::wstring& name) {
    Reading r;
    r.ok = true;
    r.year = t.wYear; r.month = t.wMonth; r.day = t.wDay; r.hour = t.wHour; r.minute = t.wMinute; r.weekday = t.wDayOfWeek;
    r.offsetMinutes = offsetMinutes;
    r.zoneName = name;
    return r;
}

long long MinutesOf(const SYSTEMTIME& t) {
    FILETIME f;
    SystemTimeToFileTime(&t, &f);
    return static_cast<long long>((static_cast<unsigned long long>(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 600000000ULL);
}

} // namespace

std::optional<Zone> Find(const std::wstring& placeIn) {
    std::wstring p = Util::ToLowerW(Util::TrimW(placeIn));
    for (const wchar_t* lead : { L"the time in ", L"time in ", L"current time in ", L"in " })
        if (p.rfind(lead, 0) == 0) p = p.substr(wcslen(lead));
    while (!p.empty() && (p.back() == L'?' || p.back() == L'.' || p.back() == L' ')) p.pop_back();
    if (p.empty()) return std::nullopt;
    const auto& places = Places();
    auto make = [&](const std::wstring& key, const Known& k) {
        Zone z;
        z.place = *k.place ? k.place : (key.size() <= 3 ? Upper(key) : TitleCase(key));
        z.windowsId = k.windowsId;
        z.note = k.note;
        return z;
    };
    if (auto it = places.find(p); it != places.end()) return make(p, it->second);
    // "Washington, DC" / "Tokyo, Japan": the first part, then the last
    if (const size_t comma = p.find(L','); comma != std::wstring::npos) {
        if (auto it = places.find(Util::TrimW(p.substr(0, comma))); it != places.end()) return make(Util::TrimW(p.substr(0, comma)), it->second);
        if (auto it = places.find(Util::TrimW(p.substr(comma + 1))); it != places.end()) return make(Util::TrimW(p.substr(comma + 1)), it->second);
    }
    // "UTC+5:30", "GMT-3"
    if ((p.rfind(L"utc", 0) == 0 || p.rfind(L"gmt", 0) == 0) && p.size() > 3 && (p[3] == L'+' || p[3] == L'-')) {
        const int sign = p[3] == L'-' ? -1 : 1;
        int h = 0, m = 0;
        if (swscanf_s(p.c_str() + 4, L"%d:%d", &h, &m) >= 1 && h <= 14 && m < 60) {
            Zone z;
            z.place = Upper(p.substr(0, 3)) + FormatOffset(sign * (h * 60 + m)).substr(3);
            z.fixedOffsetMinutes = sign * (h * 60 + m);
            return z;
        }
    }
    // A Windows time zone name ("Eastern Standard Time")
    DYNAMIC_TIME_ZONE_INFORMATION d;
    if (FindDynamic(placeIn, d)) {
        Zone z;
        z.place = d.TimeZoneKeyName;
        z.windowsId = d.TimeZoneKeyName;
        return z;
    }
    return std::nullopt;
}

Reading Now(const Zone& zone) {
    SYSTEMTIME utc;
    GetSystemTime(&utc);
    if (zone.windowsId.empty()) {
        FILETIME f;
        SystemTimeToFileTime(&utc, &f);
        ULARGE_INTEGER u{ { f.dwLowDateTime, f.dwHighDateTime } };
        u.QuadPart += static_cast<long long>(zone.fixedOffsetMinutes) * 600000000LL;
        f.dwLowDateTime = u.LowPart;
        f.dwHighDateTime = u.HighPart;
        SYSTEMTIME t;
        FileTimeToSystemTime(&f, &t);
        return FromSystemTime(t, zone.fixedOffsetMinutes, FormatOffset(zone.fixedOffsetMinutes));
    }
    DYNAMIC_TIME_ZONE_INFORMATION d;
    if (!FindDynamic(zone.windowsId, d)) return {};
    SYSTEMTIME local;
    if (!SystemTimeToTzSpecificLocalTimeEx(&d, &utc, &local)) return {};
    const int offset = static_cast<int>(MinutesOf(local) - MinutesOf(utc));
    // Daylight or standard name: whichever bias matches the offset now
    const bool daylight = d.DaylightDate.wMonth != 0 && -(d.Bias + d.DaylightBias) == offset && d.DaylightBias != 0;
    return FromSystemTime(local, offset, daylight ? d.DaylightName : d.StandardName);
}

Reading LocalNow() {
    SYSTEMTIME utc, local;
    GetSystemTime(&utc);
    GetLocalTime(&local);
    DYNAMIC_TIME_ZONE_INFORMATION d = {};
    const DWORD which = GetDynamicTimeZoneInformation(&d);
    return FromSystemTime(local, static_cast<int>(MinutesOf(local) - MinutesOf(utc)), which == TIME_ZONE_ID_DAYLIGHT ? d.DaylightName : d.StandardName);
}

std::wstring FormatOffset(int minutes) {
    if (minutes == 0) return L"UTC";
    const int a = minutes < 0 ? -minutes : minutes;
    std::wstring s = std::wstring(L"UTC") + (minutes < 0 ? L"-" : L"+") + std::to_wstring(a / 60);
    if (a % 60) {
        wchar_t buf[8];
        swprintf_s(buf, L":%02d", a % 60);
        s += buf;
    }
    return s;
}

std::wstring Format(const Reading& r) {
    if (!r.ok) return L"(unknown)";
    static const wchar_t* days[] = { L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday" };
    static const wchar_t* months[] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
    wchar_t buf[160];
    const int h12 = r.hour % 12 == 0 ? 12 : r.hour % 12;
    swprintf_s(buf, L"%02d:%02d (%d:%02d %s) %s %d %s %d", r.hour, r.minute, h12, r.minute, r.hour < 12 ? L"AM" : L"PM",
               days[r.weekday % 7], r.day, months[(r.month + 11) % 12], r.year);
    std::wstring zone = r.zoneName == FormatOffset(r.offsetMinutes) ? r.zoneName : r.zoneName + L", " + FormatOffset(r.offsetMinutes);
    return std::wstring(buf) + L" (" + zone + L")";
}

namespace {

std::wstring StripEnd(std::wstring p) {
    while (!p.empty() && (p.back() == L'?' || p.back() == L'.' || p.back() == L' ')) p.pop_back();
    return p;
}

bool EndsWith(const std::wstring& s, const wchar_t* suffix) {
    const size_t n = wcslen(suffix);
    return s.size() > n && s.compare(s.size() - n, n, suffix) == 0;
}

// "5pm", "5 pm", "5:30pm", "17:30", "5 p.m.", "noon", "midnight" at the start of `s`: minutes after midnight. A bare
// number ("5 london") is not a time.
bool LeadingClock(const std::wstring& s, int& minutes, size_t& used) {
    for (auto [word, value] : { std::pair{ L"noon", 12 * 60 }, std::pair{ L"midday", 12 * 60 }, std::pair{ L"midnight", 0 } }) {
        const size_t n = wcslen(word);
        if (s.compare(0, n, word) == 0 && (s.size() == n || s[n] == L' ')) { minutes = value; used = n; return true; }
    }
    size_t i = 0;
    int h = 0, m = 0, hd = 0;
    while (i < s.size() && iswdigit(s[i]) && hd < 2) { h = h * 10 + (s[i] - L'0'); ++i; ++hd; }
    if (hd == 0 || (i < s.size() && iswdigit(s[i]))) return false;
    bool colon = false;
    if (i + 2 < s.size() && (s[i] == L':' || s[i] == L'.') && iswdigit(s[i + 1]) && iswdigit(s[i + 2]) &&
        (i + 3 == s.size() || !iswdigit(s[i + 3]))) {
        m = (s[i + 1] - L'0') * 10 + (s[i + 2] - L'0');
        i += 3;
        colon = true;
    }
    size_t j = i;
    while (j < s.size() && s[j] == L' ') ++j;
    int half = 0;   // 1 = am, 2 = pm
    for (auto [word, which] : { std::pair{ L"a.m.", 1 }, std::pair{ L"p.m.", 2 }, std::pair{ L"am", 1 }, std::pair{ L"pm", 2 } }) {
        const size_t n = wcslen(word);
        if (s.compare(j, n, word) == 0 && (j + n == s.size() || !iswalpha(s[j + n]))) { half = which; j += n; break; }
    }
    if (!half && !colon) return false;
    if (m > 59) return false;
    if (half) {
        if (h < 1 || h > 12) return false;
        h = h % 12 + (half == 2 ? 12 : 0);
        used = j;
    } else {
        if (h > 23) return false;
        used = i;
    }
    minutes = h * 60 + m;
    return true;
}

std::wstring HowFar(int diffMinutes) {
    if (diffMinutes == 0) return L"same time as you";
    const int a = diffMinutes < 0 ? -diffMinutes : diffMinutes;
    std::wstring s = std::to_wstring(a / 60) + L" h";
    if (a % 60) s += L" " + std::to_wstring(a % 60) + L" min";
    if (a < 60) s = std::to_wstring(a) + L" min";
    return s + (diffMinutes > 0 ? L" ahead of you" : L" behind you");
}

} // namespace

std::wstring FormatClock(int minutes) {
    const int h = minutes / 60, m = minutes % 60;
    const int h12 = h % 12 == 0 ? 12 : h % 12;
    wchar_t buf[32];
    swprintf_s(buf, L"%02d:%02d (%d:%02d %s)", h, m, h12, m, h < 12 ? L"AM" : L"PM");
    return buf;
}

int ShiftClock(int minutes, int fromOffset, int toOffset, int& dayShift) {
    int t = minutes - fromOffset + toOffset;
    dayShift = 0;
    while (t < 0) { t += 1440; --dayShift; }
    while (t >= 1440) { t -= 1440; ++dayShift; }
    return t;
}

std::optional<TimeQuery> ParseQuery(const std::wstring& text) {
    std::wstring p = StripEnd(Util::ToLowerW(Util::TrimW(text)));
    if (p.size() < 4 || p.size() > 80) return std::nullopt;
    TimeQuery q;
    // Now, somewhere: "time in tokyo", "what time is it in london"
    for (const wchar_t* lead : { L"what time is it in ", L"what's the time in ", L"whats the time in ", L"what is the time in ",
                                 L"current time in ", L"the time in ", L"time in ", L"time at ", L"now in " }) {
        if (p.rfind(lead, 0) != 0) continue;
        q.to = Util::TrimW(p.substr(wcslen(lead)));
        if (!Find(q.to)) return std::nullopt;
        return q;
    }
    // "tokyo time", "tokyo time now"
    for (const wchar_t* suffix : { L" time now", L" time" }) {
        if (!EndsWith(p, suffix)) continue;
        const std::wstring place = Util::TrimW(p.substr(0, p.size() - wcslen(suffix)));
        if (place.empty() || !Find(place)) return std::nullopt;
        q.to = place;
        return q;
    }
    // A clock time: "5pm london in tokyo", "9am in tokyo", "3pm tokyo"
    size_t used = 0;
    if (!LeadingClock(p, q.minutes, used)) return std::nullopt;
    q.now = false;
    std::wstring rest = Util::TrimW(p.substr(used));
    if (rest.empty()) return std::nullopt;
    for (const wchar_t* lead : { L"in ", L"to " }) {   // here -> there
        if (rest.rfind(lead, 0) != 0) continue;
        q.to = Util::TrimW(rest.substr(wcslen(lead)));
        if (!Find(q.to)) return std::nullopt;
        return q;
    }
    for (const wchar_t* join : { L" in ", L" to " }) {   // there -> elsewhere
        const size_t at = rest.rfind(join);
        if (at == std::wstring::npos) continue;
        std::wstring from = Util::TrimW(rest.substr(0, at));
        if (EndsWith(from, L" time")) from = Util::TrimW(from.substr(0, from.size() - 5));
        const std::wstring to = Util::TrimW(rest.substr(at + wcslen(join)));
        if (!Find(from) || !Find(to)) return std::nullopt;
        q.from = from;
        q.to = to;
        return q;
    }
    if (EndsWith(rest, L" time")) rest = Util::TrimW(rest.substr(0, rest.size() - 5));
    if (!Find(rest)) return std::nullopt;   // there -> here
    q.from = rest;
    return q;
}

std::optional<Answer> AnswerQuery(const std::wstring& text) {
    auto q = ParseQuery(text);
    if (!q) return std::nullopt;
    const Reading here = LocalNow();
    if (!here.ok) return std::nullopt;
    auto zoneOf = [](const std::wstring& place) { return Find(place); };
    Answer a;
    if (q->now) {
        auto zone = zoneOf(q->to);
        if (!zone) return std::nullopt;
        const Reading r = Now(*zone);
        if (!r.ok) return std::nullopt;
        static const wchar_t* days[] = { L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday" };
        static const wchar_t* months[] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
        const int minutes = r.hour * 60 + r.minute;
        a.title = zone->place + L"  " + FormatClock(minutes);
        a.subtitle = std::wstring(days[r.weekday % 7]) + L" " + std::to_wstring(r.day) + L" " + months[(r.month + 11) % 12] + L" · " +
                     r.zoneName + L", " + FormatOffset(r.offsetMinutes) + L" · " + HowFar(r.offsetMinutes - here.offsetMinutes) +
                     (zone->note.empty() ? L"" : L" · " + zone->note);
        a.copy = FormatClock(minutes).substr(0, 5);
        return a;
    }
    std::optional<Zone> from, to;
    if (!q->from.empty() && !(from = zoneOf(q->from))) return std::nullopt;
    if (!q->to.empty() && !(to = zoneOf(q->to))) return std::nullopt;
    const Reading fr = from ? Now(*from) : here;
    const Reading tr = to ? Now(*to) : here;
    if (!fr.ok || !tr.ok) return std::nullopt;
    int shift = 0;
    const int there = ShiftClock(q->minutes, fr.offsetMinutes, tr.offsetMinutes, shift);
    const std::wstring fromName = from ? from->place : L"your time";
    const std::wstring toName = to ? to->place : L"your time";
    auto twelve = [](int minutes) {   // "5:00 PM"
        const std::wstring c = FormatClock(minutes);
        return c.substr(7, c.size() - 8);
    };
    a.title = FormatClock(q->minutes).substr(0, 5) + L" " + fromName + L" = " + FormatClock(there).substr(0, 5) + L" " + toName +
              (shift > 0 ? L" (next day)" : shift < 0 ? L" (day before)" : L"");
    a.subtitle = twelve(q->minutes) + L" → " + twelve(there) + L" · " + fromName + L" " + FormatOffset(fr.offsetMinutes) + L", " +
                 toName + L" " + FormatOffset(tr.offsetMinutes);
    a.copy = FormatClock(there).substr(0, 5);
    return a;
}

} // namespace Wincast::Engine::WorldTime
