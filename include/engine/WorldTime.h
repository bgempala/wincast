#pragma once

#include <optional>
#include <string>

namespace Wincast::Engine::WorldTime {

// The current time somewhere else, from Windows' own time zone data (daylight saving included): "Washington DC",
// "tokyo", "India", "PST", "UTC+2", "Eastern Standard Time". No network, nothing loaded beyond advapi32.

struct Zone {
    std::wstring place;        // as the user would say it: "Washington DC"
    std::wstring windowsId;    // "Eastern Standard Time" (registry key name); empty for a fixed offset
    int fixedOffsetMinutes = 0;
    std::wstring note;         // "the USA has several time zones; this is the capital's"
};
std::optional<Zone> Find(const std::wstring& place);

struct Reading {
    bool ok = false;
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, weekday = 0;   // weekday 0 = Sunday
    int offsetMinutes = 0;     // from UTC, now (daylight saving included)
    std::wstring zoneName;     // "Eastern Standard Time" / "Eastern Daylight Time"
};
Reading Now(const Zone& zone);
Reading LocalNow();

// "14:03 Saturday 21 Nov 2026 (Eastern Standard Time, UTC-5)"
std::wstring Format(const Reading& r);
std::wstring FormatOffset(int minutes);   // "UTC+5:30", "UTC-5", "UTC"

} // namespace Wincast::Engine::WorldTime
