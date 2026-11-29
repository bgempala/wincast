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

} // namespace Wincast::Engine::WorldTime
