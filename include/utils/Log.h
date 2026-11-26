#pragma once

#include <string>
#include <vector>

// Wincast's own diagnostic log: %LOCALAPPDATA%\Wincast\logs\wincast.log (rotated at 1 MB, one old copy kept)
// plus an in-memory ring of the most recent lines for crash reports and "Send feedback".
//
// Privacy rule: callers log what happened (events, counts, error codes, setting names), never what the user typed,
// copied, read or asked: no queries, clipboard text, AI text, window titles or file names. Every line also goes
// through Redact() as a safety net, which hides profile paths, e-mail addresses and anything that looks like a key.
namespace Wincast::Log {

enum class Level { Info, Warn, Error };

// Starts writing to <dir>\wincast.log. Without Init (or with an empty dir) lines are kept in memory only.
void Init(const std::wstring& dir);

void Write(Level level, const char* category, const std::wstring& message);
inline void Info(const char* category, const std::wstring& message) { Write(Level::Info, category, message); }
inline void Warn(const char* category, const std::wstring& message) { Write(Level::Warn, category, message); }
inline void Error(const char* category, const std::wstring& message) { Write(Level::Error, category, message); }

// The newest lines (oldest first), at most maxLines.
std::vector<std::wstring> Recent(size_t maxLines = 200);

// Folder and file currently written to (empty when memory-only).
std::wstring Directory();
std::wstring FilePath();

// Hides personal details in a log line: the user profile path becomes %USERPROFILE%, e-mail addresses become
// <email>, long secret-looking tokens (sk-..., ghp_..., 32+ letters/digits) become <secret>.
std::wstring Redact(const std::wstring& text);

// One formatted line: "2026-11-24 14:03:07.512 W hotkey: text" (local time, no newline).
std::wstring FormatLine(Level level, const char* category, const std::wstring& message,
                        int year, int month, int day, int hour, int minute, int second, int millis);

// Test hooks: size at which the file rotates (default 1 MB) and the ring size (default 400 lines).
void SetLimitsForTest(size_t rotateBytes, size_t ringLines);
void ResetForTest();

} // namespace Wincast::Log
