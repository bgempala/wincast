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

// The launcher's time questions: "time in tokyo", "tokyo time", "what time is it in london" (now there); "5pm london in
// tokyo", "17:30 new york to india" (a time there, elsewhere); "9am in tokyo" (here -> there); "3pm tokyo" (there -> here).
struct TimeQuery {
    bool now = true;           // false: a clock time was given
    int minutes = 0;           // that clock time, minutes after midnight
    std::wstring from, to;     // places as typed; empty = here
};
std::optional<TimeQuery> ParseQuery(const std::wstring& text);
// A clock time moved from one UTC offset to another: minutes after midnight there; dayShift -1, 0 or +1
int ShiftClock(int minutes, int fromOffset, int toOffset, int& dayShift);
// "17:00 (5:00 PM)"
std::wstring FormatClock(int minutes);

struct Answer {
    std::wstring title;        // "Tokyo  14:03 (2:03 PM)" / "17:00 London = 01:00 Tokyo (next day)"
    std::wstring subtitle;     // the date, the zones and how far ahead
    std::wstring copy;         // "14:03"
};
std::optional<Answer> AnswerQuery(const std::wstring& text);

} // namespace Wincast::Engine::WorldTime
