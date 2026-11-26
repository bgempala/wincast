#pragma once

#include <string>
#include <vector>

namespace Wincast::Engine::SecretStore {

// API keys for the cloud AI providers, encrypted with Windows DPAPI for this Windows account
// (%APPDATA%\Wincast\keys.dat). Never written to config.json, never shown in full, never given to the AI.

// The key for a provider id ("openai", "anthropic", "gemini", "openrouter", "custom"). Falls back to the usual
// environment variable (OPENAI_API_KEY, ANTHROPIC_API_KEY, GEMINI_API_KEY / GOOGLE_API_KEY, OPENROUTER_API_KEY).
std::wstring GetKey(const std::wstring& provider);
bool HasStoredKey(const std::wstring& provider);
// Empty removes it.
bool SetKey(const std::wstring& provider, const std::wstring& key);
// "sk-…a1b2" style hint for Settings; "Not set" / "From OPENAI_API_KEY".
std::wstring Describe(const std::wstring& provider);
const wchar_t* EnvironmentVariable(const std::wstring& provider);

// DPAPI for other small private files (clipboard history). Empty on failure.
std::vector<unsigned char> Protect(const std::string& plain);
std::string Unprotect(const std::vector<unsigned char>& sealed);

void SetFileForTests(const std::wstring& path);

} // namespace Wincast::Engine::SecretStore
