#pragma once

#include <string>

namespace Wincast::Engine::ShellIntegration {

// Adds "Summarize with Wincast" and "Ask Wincast about this file" to File Explorer's right-click menu
// for text-like files. It is plain per-user registry keys (no admin rights, no DLL loaded into Explorer),
// removable at any time. On Windows 11 the entries sit under "Show more options".

// The key the verbs live under; tests pass their own so the real menu is never touched.
constexpr const wchar_t* kDefaultRoot = L"Software\\Classes\\*\\shell";

bool Install(const std::wstring& exePath, std::wstring& error, const wchar_t* root = kDefaultRoot);
bool Uninstall(const wchar_t* root = kDefaultRoot);
// True when the verbs exist and point at `exePath`.
bool IsInstalled(const std::wstring& exePath, const wchar_t* root = kDefaultRoot);

// What Explorer runs: `"<exe>" --ai-file "%1" summarize`.
std::wstring CommandFor(const std::wstring& exePath, const std::wstring& mode);

} // namespace Wincast::Engine::ShellIntegration
