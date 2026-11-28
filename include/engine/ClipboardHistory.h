#pragma once

#include "Types.h"
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::ClipboardHistory {

// Text and file lists you copy, searchable from Wincast ("clip", "clip invoice"), pasted back with Enter. Kept on this
// PC only, encrypted for your Windows account (%APPDATA%\Wincast\clipboard.dat). Skips what password managers mark as
// private (ExcludeClipboardContentFromMonitorProcessing / CanIncludeInClipboardHistory = 0), and pictures (memory).

struct Entry {
    std::wstring text;          // the text, or the file paths one per line
    bool files = false;
    bool pinned = false;
    long long timeMs = 0;       // Unix ms of the last copy
};

constexpr size_t kMaxEntries = 1000;   // the most Settings > Clipboard > Keep at most allows
constexpr size_t kMaxEntryChars = 100000;

// Starts or stops listening (WM_CLIPBOARDUPDATE goes to `hwnd`).
void Enable(HWND hwnd, bool on);
// Call on WM_CLIPBOARDUPDATE.
void OnClipboardChanged();
// Adds an entry the way a copy would (unit tests, and Wincast's own copies when wanted).
void Add(const std::wstring& text, bool files = false);

std::vector<Entry> All();
// "clip" / "clipboard" (+ words): matching entries as results (pinned first, then newest). False if not a clip query.
bool IsClipQuery(const std::wstring& query, std::wstring* words = nullptr);
std::vector<SearchResultItem> Search(const std::wstring& words, size_t max = 40);
// The entry behind a result id ("clip:<time>"); empty when gone.
std::wstring TextFor(const std::wstring& id, bool* files = nullptr);
void TogglePin(const std::wstring& id);
void Remove(const std::wstring& id);
int Clear();               // keeps pinned entries; returns how many were removed
void Save();               // writes now if something changed

void SetFileForTests(const std::wstring& path);
// Pure helpers (unit tested): the configured limits, and whether a copy from this app is recorded
size_t Limit();
bool Expired(const Entry& e, long long nowMs, int keepDays);
bool IgnoredApp(const std::wstring& exePath, const std::vector<std::wstring>& ignore);
std::wstring Preview(const std::wstring& text, size_t max = 90);   // one line, whitespace squeezed

} // namespace Wincast::Engine::ClipboardHistory
