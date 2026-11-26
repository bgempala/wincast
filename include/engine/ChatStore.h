#pragma once

#include "engine/OllamaClient.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Wincast::Engine::ChatStore {

// AI chats kept on this PC so they can be reopened and continued: one JSON file per chat in
// %APPDATA%\Wincast\chats, plus index.json with the list (title, dates) so listing never reads every chat.
// Runs on the caller's thread: files are small and written only when an answer finishes or a chat is closed.

struct Summary {
    std::wstring id;           // the file name without .json ("20261109-143205-7f3a")
    std::wstring title;        // the first question, on one line and shortened
    std::wstring preview;      // the questions asked, joined and shortened: searched together with the title
    long long createdMs = 0;   // UTC milliseconds since 1970
    long long updatedMs = 0;
    int messages = 0;          // questions and answers the chat view shows
};

struct Chat {
    Summary info;
    std::vector<ChatMessage> messages;
};

// ---- Pure helpers (unit tested) ----------------------------------------------------------------------------
bool WorthSaving(const std::vector<ChatMessage>& messages);       // holds a question the user typed
std::wstring MakeTitle(const std::vector<ChatMessage>& messages);  // the first question, one line, at most 60 characters
std::wstring MakePreview(const std::vector<ChatMessage>& messages);
int VisibleCount(const std::vector<ChatMessage>& messages);
// What goes to disk: no screenshots (a short note instead), no approval chips still waiting, no empty reply placeholder.
std::vector<ChatMessage> ForDisk(const std::vector<ChatMessage>& messages);
// Changes whenever something that would be saved changes (so reopening and closing a chat doesn't move it to the top).
uint64_t Fingerprint(const std::vector<ChatMessage>& messages);
std::string Serialize(const Chat& chat);
std::optional<Chat> Parse(std::string_view json, const std::wstring& id);
// Chats whose title or questions contain every word of `query` (any case), in the given (newest first) order.
// An empty query keeps the first `maxCount`.
std::vector<Summary> Match(const std::vector<Summary>& chats, const std::wstring& query, size_t maxCount);
bool IsValidId(const std::wstring& id);   // letters, digits and dashes only: ids become file names

// "Today 14:32", "Yesterday 09:10", "Mon 09:10" (this week), "3 Nov", "3 Nov 2025"
struct Clock { int year = 0, month = 0, day = 0, hour = 0, minute = 0; };
std::wstring FormatWhen(const Clock& when, const Clock& now);
std::wstring FormatWhen(long long utcMs);   // against the current local time

// ---- Storage --------------------------------------------------------------------------------------------------
// Saves the chat under `id` (a new id when empty or unknown) and returns the id it was saved under; empty on failure.
std::wstring Save(const std::wstring& id, const std::vector<ChatMessage>& messages);
std::optional<Chat> Load(const std::wstring& id);   // also forgets a chat whose file is gone
std::vector<Summary> List();                         // newest first; read once, then kept in memory
bool Remove(const std::wstring& id);
int RemoveAll();                                     // returns how many chats were deleted
int Count();
std::wstring Folder();
void SetFolderForTests(const std::wstring& dir);     // another folder (and forget the cached list)

} // namespace Wincast::Engine::ChatStore
