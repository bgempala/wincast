#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Wincast::Engine::Timers {

// Countdown timers and reminders set by the AI ("set a timer for 10 minutes", "remind me to call mom at 6pm").
// Kept in %APPDATA%\Wincast\timers.json so a reminder survives a restart; the launcher checks once a second
// while any exist and shows a Windows notification when one is due. All times are UTC milliseconds.

struct Item {
    uint64_t id = 0;
    std::wstring label;          // "Tea", "Call mom"
    long long dueMs = 0;         // when it fires (UTC ms since 1970)
    bool reminder = false;       // false: a countdown timer
};

long long NowMs();

// "10 minutes", "10 min", "1h 30m", "90 seconds", "1.5 hours", "half an hour", a bare number = minutes.
std::optional<long long> ParseDurationSeconds(const std::wstring& text);

// Local clock time as numbers, so parsing can be tested with a fixed "now".
struct LocalTime { int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0; };

// "6pm", "6:30 pm", "18:30", "noon", "midnight", "tomorrow 9am", "tomorrow at 9", "in 2 hours", "in 10 minutes".
// A time already past today means tomorrow. Returns the local date and time it refers to.
std::optional<LocalTime> ParseWhen(const std::wstring& text, const LocalTime& now);

LocalTime NowLocal();
long long LocalToUtcMs(const LocalTime& t);
std::wstring FormatLocal(long long utcMs);          // "18:00" today, "tomorrow 09:00", "Mon 3 Nov 09:00"
std::wstring FormatRemaining(long long ms);         // "9 min 58 s", "1 h 5 min"

uint64_t Add(const std::wstring& label, long long dueMs, bool reminder);
int Cancel(const std::wstring& labelOrAll);          // returns how many were removed ("all" removes everything)
std::vector<Item> List();                            // soonest first
std::vector<Item> PopDue(long long nowMs);           // removes and returns everything that is due
bool Any();

void Load();                                         // reads timers.json (call once at startup)

} // namespace Wincast::Engine::Timers
